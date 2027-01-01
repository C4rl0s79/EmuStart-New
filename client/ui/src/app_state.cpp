#include "es/ui/app_state.hpp"

#include "es/cli/app/device_folders.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/cli/infra/pads.hpp"
#include "es/common/diag.hpp"
#include "es/common/path.hpp"
#include "es/ui/android_bridge.hpp"
#include "es/ui/problem_log.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// po windows.h
#endif
#include "es/common/version.hpp"

#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDateTime>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLocale>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QWindow>
#ifdef _WIN32
#include <shobjidl.h>
#include <wrl/client.h>
#endif

#include <algorithm>
#include <functional>
#include <iterator>
#include <utility>

namespace es::ui {

namespace {

// `library.hidden`: klucze pozycji panelu (`src:…`, `sys:…`) po przecinku.
QSet<QString> hidden_systems(const QVariantMap& settings) {
    const QStringList keys =
        settings.value(QStringLiteral("hidden")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
    return {keys.begin(), keys.end()};
}

// `library.hide`: nazwy `GameFlag` ukrywanych rodzajów gier po przecinku.
std::uint32_t hidden_flags(const QVariantMap& settings) {
    std::uint32_t mask = 0;
    for (const QString& name : settings.value(QStringLiteral("hide")).toString().split(QLatin1Char(','))) {
        if (const auto f = api::parse<api::GameFlag>(name.toStdString())) {
            mask |= api::mask_bit(*f);
        }
    }
    return mask;
}

}  // namespace

AppState::AppState(QObject* parent) : QObject(parent) {
    // Pierwszy odbiorca sygnału, więc ekrany czytają już nową listę.
    connect(this, &AppState::systemsChanged, this, [this] { systems_.reset(); });
    pointer_time_.setSingleShot(true);
    pointer_time_.setInterval(3000);
    connect(&pointer_time_, &QTimer::timeout, this,
            [] { QGuiApplication::changeOverrideCursor(QCursor(Qt::BlankCursor)); });
    connect(&library_, &LibraryModel::filtersEdited, this,
            [this](const QString& json) { setSetting(QStringLiteral("library.filters"), json); });
    connect(&library_, &LibraryModel::grouped, this, [this] {
        rebuildDeckTabs();
        emit groupsChanged();
        const std::pair tiles{library_.groupCount(QStringLiteral("grp:series")),
                              library_.groupCount(QStringLiteral("grp:collections"))};
        if (tiles != group_tiles_) {
            rebuildSources();
        }
    });
}

bool AppState::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::MouseMove) {
        const QPointF at = static_cast<QMouseEvent*>(event)->globalPosition();
        if (at != std::exchange(pointer_at_, at)) {
            if (!pointer_time_.isActive()) {
                QGuiApplication::changeOverrideCursor(QCursor(Qt::ArrowCursor));
            }
            pointer_time_.start();
        }
    }
    return QObject::eventFilter(watched, event);
}

AppState::~AppState() {
    stopCore();
}

AppState* AppState::instance() {
    static auto* state = new AppState();  // żyje do końca procesu, właściciel: C++ (nie silnik QML)
    return state;
}

AppState* AppState::create(QQmlEngine* /*qml*/, QJSEngine* /*js*/) {
    AppState* s = instance();
    QQmlEngine::setObjectOwnership(s, QQmlEngine::CppOwnership);
    return s;
}

void AppState::setBoard(bool board) {
    if (board != board_) {
        board_ = board;
        navigation_.setTree(!tv_ || board_);
        emit boardChanged();
    }
}

void AppState::setTouch(bool touch) {
    touch_ = touch;
    emit tvChanged();
}

void AppState::pressKey(int key) {
    if (QWindow* w = QGuiApplication::focusWindow()) {
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent e(type, key, Qt::NoModifier);
            QGuiApplication::sendEvent(w, &e);
        }
    }
}

void AppState::setTv(bool tv) {
    if (tv == tv_) {
        return;
    }
    tv_ = tv;
    navigation_.setTree(!tv || board_);
    // TV: kursor ukryty, chyba że mysz się rusza; kliknięcie pada działa tylko na element z fokusem
    // (SPECIFICATION §11).
    if (QGuiApplication::instance() != nullptr) {
        if (tv_) {
            QGuiApplication::setOverrideCursor(QCursor(Qt::BlankCursor));
            pointer_at_ = QCursor::pos();
            qApp->installEventFilter(this);
        } else {
            qApp->removeEventFilter(this);
            pointer_time_.stop();
            QGuiApplication::restoreOverrideCursor();
        }
    }
    emit tvChanged();
}

void AppState::setNotice(const QString& notice) {
    if (notice != notice_) {
        notice_ = notice;
        emit noticeChanged();
    }
}

void AppState::updateMotion() {
    const bool playing = job_active_ && job_title_ == QStringLiteral("Gra uruchomiona");
    motion_.setActive(QGuiApplication::applicationState() == Qt::ApplicationActive && !playing,
                      deck_moving_ && !playing);
}

void AppState::setDeckMoving(bool on) {
    deck_moving_ = on;
    updateMotion();
}

void AppState::showDeckTab(const QString& key) {
    deck_key_ = key;
    deck_.showTab(key, deck_series_.value(key));
}

void AppState::moveInSeries(const QString& gameId, int by, bool deck) {
    const LibraryModel& from = deck && whole_ ? *whole_ : library_;
    const QString name = deck ? deck_key_.section(QLatin1Char(':'), 1)
                              : library_.seriesPlace(gameId).value(QStringLiteral("name")).toString();
    if (!name.isEmpty()) {
        const QStringList shown = deck ? deck_.shownIds() : library_.shownInSeries(gameId);
        setSetting(QStringLiteral("library.series_order"), from.movedInSeries(name, shown, gameId, by));
    }
}

bool AppState::autostart() const {
    return autostart_ && autostart_->on();
}

void AppState::setAutostart(bool on) {
    if (autostart_) {
        autostart_->set(on);
        emit autostartChanged();
    }
}

void AppState::setPhase(const QString& phase) {
    if (phase != phase_) {
        phase_ = phase;
        enroll_optional_ = (enroll_optional_ || adding_player_) && phase == QStringLiteral("enroll");
        emit phaseChanged();
    }
}

void AppState::setLibrary(std::vector<api::LibraryItem> items, const std::vector<api::LibraryItem>* whole) {
    if (whole == nullptr) {
        whole_.reset();
    } else {
        if (!whole_) {
            whole_ = std::make_unique<LibraryModel>();
            whole_->setHidden(hidden_systems(settings_));
            whole_->setHiddenFlags(hidden_flags(settings_));
            whole_->setGroups(groups_);
            connect(whole_.get(), &LibraryModel::grouped, this, &AppState::rebuildDeckTabs);
            whole_->setSeriesArt(series_art_);
            whole_->setSeriesOrder(settings_.value(QStringLiteral("seriesOrder")).toString());
        }
        whole_->setArt({}, logos_art_);
        whole_->setItems(*whole);
    }
    library_.setItems(std::move(items));
    rebuildSources();
    rebuildDeck();
    emit systemsChanged();
}

void AppState::setInstalled(const QStringList& ids) {
    installed_ = QSet<QString>(ids.begin(), ids.end());
    library_.setInstalled(installed_);
    rebuildDeck();
}

void AppState::setPlayed(const QVariantMap& played) {
    library_.setPlayed(played);
    deck_.setPlayed(played);
}

void AppState::rebuildDeck() {
    std::vector<api::LibraryItem> here;
    if (settings_.value(QStringLiteral("deck")).toString() == QStringLiteral("1")) {
        std::ranges::copy_if(library_.items(), std::back_inserter(here), [this](const api::LibraryItem& g) {
            return installed_.contains(QString::fromStdString(g.id));
        });
    }
    if (here != deck_.items()) {  // bez zmian: otwarty panel nie przewija się na początek
        deck_.setItems(std::move(here));
    }
    rebuildDeckTabs();
}

// Kolekcje, platformy, serie; w każdej grupie najpierw te z największą liczbą gier.
void AppState::rebuildDeckTabs() {
    QVariantList tabs;
    const auto add = [&tabs](std::vector<QVariantMap> group) {
        std::ranges::stable_sort(group, std::greater<>{}, [](const QVariantMap& t) {
            return t.value(QStringLiteral("games")).toInt();
        });
        std::ranges::copy(group, std::back_inserter(tabs));
    };
    const auto tab = [](const QString& key, const QString& label, int games, const QString& logo) {
        return QVariantMap{{QStringLiteral("key"), key},
                           {QStringLiteral("label"), label},
                           {QStringLiteral("games"), games},
                           {QStringLiteral("logo"), logo}};
    };
    std::vector<QVariantMap> group;
    for (const auto& [name, games] : deck_.collectionSizes()) {
        group.push_back(tab(QStringLiteral("col:") + name, name, games, {}));
    }
    add(std::move(group));
    group.clear();
    SourcesModel platforms;
    platforms.rebuild(deck_.items(), hidden_systems(settings_), hidden_flags(settings_));
    for (int i = 1; i < platforms.count(); ++i) {  // 0 = „Wszystkie”
        const QString key = platforms.keyAt(i);
        if (key.startsWith(QStringLiteral("fam:"))) {
            continue;  // te same gry są już w zakładkach platform
        }
        group.push_back(tab(key, platforms.labelAt(i), platforms.gamesAt(i), sources_.logo(key)));
    }
    add(std::move(group));
    // Skład serii z całej biblioteki: z samych zainstalowanych gier nie da się go odgadnąć.
    group.clear();
    deck_series_.clear();
    QSet<QString> here;
    for (const api::LibraryItem& g : deck_.items()) {
        here.insert(QString::fromStdString(g.id));
    }
    for (LibraryModel::SeriesTab& s : (whole_ ? *whole_ : library_).seriesWith(here)) {
        const QString key = QStringLiteral("ser:") + s.name;
        QVariantMap row = tab(key, s.name, static_cast<int>(s.games.size()), s.logo);
        row.insert(QStringLiteral("series"), true);
        row.insert(QStringLiteral("picture"), s.picture);
        group.push_back(std::move(row));
        deck_series_.insert(key, std::move(s.games));
    }
    add(std::move(group));
    if (tabs != deck_tabs_) {
        deck_tabs_ = std::move(tabs);
        emit deckTabsChanged();
    }
    if (deck_series_.contains(deck_key_)) {  // otwarta seria: mogły dojść albo zniknąć gry
        showDeckTab(deck_key_);
    }
}

void AppState::rebuildSources() {
    group_tiles_ = {library_.groupCount(QStringLiteral("grp:series")),
                    library_.groupCount(QStringLiteral("grp:collections"))};
    sources_.rebuild(library_.items(), hidden_systems(settings_), hidden_flags(settings_), group_tiles_.first,
                     group_tiles_.second);
}

void AppState::setGroups(std::shared_ptr<const LibraryGroups> groups) {
    groups_ = groups;
    deck_.setGroups(groups);
    if (whole_) {
        whole_->setGroups(groups);
    }
    library_.setGroups(std::move(groups));
    emit groupsChanged();  // ulubione i kolekcje od razu, serie z `grouped`
}

void AppState::setCollection(const QString& gameId, const QString& name, bool member) {
    post([c = core_, gameId, name, member] { c->setCollection(gameId, name, member); });
}

void AppState::setSeries(const QString& gameId, const QString& mode, const QString& name) {
    post([c = core_, gameId, mode, name] { c->setSeries(gameId, mode, name); });
}

QVariantList AppState::systems() const {
    if (systems_) {
        return *systems_;
    }
    const QSet<QString> hidden = hidden_systems(settings_);
    SourcesModel every;
    every.rebuild(library_.items());
    QVariantList out;
    for (int i = 1; i < every.count(); ++i) {  // 0 = „Wszystkie”
        const QString key = every.keyAt(i);
        if (key.startsWith(QStringLiteral("fam:"))) {
            continue;  // ukrywa się platformy, nie kategorie
        }
        out.append(QVariantMap{{QStringLiteral("key"), key},
                               {QStringLiteral("label"), every.labelAt(i)},
                               {QStringLiteral("games"), every.data(every.index(i), SourcesModel::CountRole)},
                               {QStringLiteral("shown"), !hidden.contains(key)}});
    }
    systems_ = out;
    return out;
}

template <class F>
void AppState::post(F&& f) {
    if (core_ != nullptr) {
        QMetaObject::invokeMethod(core_, std::forward<F>(f), Qt::QueuedConnection);
    }
}

void AppState::stopCore(QDeadlineTimer limit) {
    if (core_ != nullptr) {
        core_->requestStop();
        worker_.quit();
        if (worker_.wait(limit)) {
            core_ = nullptr;
        }
    }
}

void AppState::setPlayers(const QVariantList& players, const QString& message) {
    players_ = players;
    players_message_ = message;
    emit playersChanged();
}

void AppState::setPlayer(const QVariantMap& player) {
    player_ = player;
    emit playerChanged();
}

void AppState::choosePlayer(qint64 id, const QString& pin) {
    post([c = core_, id, pin] { c->choosePlayer(id, pin); });
}

void AppState::newPlayer() {
    adding_player_ = true;
    enroll_error_.clear();
    emit enrollErrorChanged();
    post([c = core_] { c->newPlayer(); });
}

void AppState::setPin(const QString& pin, const QString& old) {
    post([c = core_, pin, old] { c->setPin(pin, old); });
}

void AppState::removePlayer(qint64 id) {
    post([c = core_, id] { c->removePlayer(id); });
}

void AppState::changePlayer() {
    relaunch_ = true;
    QCoreApplication::exit();  // nie `quit`: ono pyta okna, a przy Decku główne tylko się chowa
}

void AppState::startCore(const std::filesystem::path& root, const QString& mode) {
    setPhase(QStringLiteral("loading"));
    core_ = new ClientCore();  // NOLINT(cppcoreguidelines-owning-memory): usuwany przez deleteLater wątku
    core_->moveToThread(&worker_);
    connect(&worker_, &QThread::finished, core_, &QObject::deleteLater);
    connect(core_, &ClientCore::phaseChanged, this, [this](const QString& phase, const QString& message) {
        setPhase(phase);
        setNotice(message);
        if (enrolling_) {
            enrolling_ = false;
            emit enrollingChanged();
        }
        if (phase == QStringLiteral("enroll") && !message.isEmpty()) {
            enroll_error_ = message;
            emit enrollErrorChanged();
        }
    });
    connect(core_, &ClientCore::artLoaded, this, [this](const LibraryArtPtr& art) {
        library_.setArt(art->hero, art->logo);
        logos_art_ = art->logo;
        if (whole_) {
            whole_->setArt({}, logos_art_);
        }
        rebuildDeckTabs();
        motion_.setChoices(art->own);
    });
    connect(core_, &ClientCore::groupsLoaded, this,
            [this](const LibraryGroupsPtr& groups) { setGroups(groups); });
    connect(core_, &ClientCore::seriesArtLoaded, this, [this](const QHash<QString, QString>& art) {
        library_.setSeriesArt(art);
        series_art_ = art;
        if (whole_) {
            whole_->setSeriesArt(art);
        }
        rebuildDeckTabs();
    });
    connect(core_, &ClientCore::logosLoaded, this, [this](const QHash<QString, QString>& logos) {
        sources_.setLogos(logos);
        library_.setPlatformLogos(logos);
        rebuildDeckTabs();
    });
    connect(core_, &ClientCore::releaseTitlesLoaded, this,
            [this](const QHash<QString, QString>& titles) { library_.setReleaseTitles(titles); });
    connect(
        core_, &ClientCore::libraryLoaded, this,
        [this](const LibraryItems& items, const LibraryItems& whole) { setLibrary(*items, whole.get()); });
    connect(core_, &ClientCore::installedLoaded, this, [this](const QStringList& ids) { setInstalled(ids); });
    connect(core_, &ClientCore::playedLoaded, this, &AppState::setPlayed);
    connect(core_, &ClientCore::enrollFailed, this, [this](const QString& message) {
        enroll_error_ = message;
        enrolling_ = false;
        enroll_waiting_ = false;
        emit enrollErrorChanged();
        emit enrollingChanged();
    });
    connect(core_, &ClientCore::enrollOpened, this, &AppState::openEnroll);
    connect(core_, &ClientCore::enrollWaiting, this, [this] {
        enroll_waiting_ = true;
        emit enrollingChanged();
    });
    connect(core_, &ClientCore::deviceEnrollReady, this,
            [this](const QString& uri, const QString& qrDataUri, int expiresInS) {
                device_enroll_ = {{QStringLiteral("busy"), false},
                                  {QStringLiteral("uri"), uri},
                                  {QStringLiteral("qr"), qrDataUri},
                                  {QStringLiteral("expiresIn"), expiresInS},
                                  {QStringLiteral("error"), QString()}};
                emit deviceEnrollChanged();
            });
    connect(core_, &ClientCore::deviceEnrollFailed, this, [this](const QString& message) {
        device_enroll_ = {{QStringLiteral("busy"), false}, {QStringLiteral("error"), message}};
        emit deviceEnrollChanged();
    });
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, &AppState::storageAnswered);
    connect(core_, &ClientCore::installMeasured, this, &AppState::setInstallCost);
    connect(core_, &ClientCore::gameLoaded, this, &AppState::takeGame);
    connect(core_, &ClientCore::gameFailed, this, &AppState::failGame);
    connect(core_, &ClientCore::gameMenuChanged, this, &AppState::setGameMenu);
    connect(core_, &ClientCore::saveConflict, this, &AppState::setSaveConflict);
    connect(core_, &ClientCore::savesLoaded, this, &AppState::setSaves);
    connect(core_, &ClientCore::emuSettingsLoaded, this, &AppState::setEmuSettings);
    connect(core_, &ClientCore::exportChanged, this, &AppState::setBatocera);
    connect(core_, &ClientCore::systemEmulatorsLoaded, this, &AppState::setSystemEmulators);
    connect(core_, &ClientCore::playEnded, this, &AppState::playEnded);
    connect(core_, &ClientCore::jobProgress, this, &AppState::setJobProgress);
    connect(core_, &ClientCore::queueLoaded, this, &AppState::setQueue);
    connect(core_, &ClientCore::jobFinished, this, &AppState::setJobFinished);
    connect(core_, &ClientCore::jobRunning, this,
            [this](bool running, const QString& game, const QString& title) {
                job_running_ = running;
                job_game_ = game;
                job_game_title_ = title;
                // Następne zadanie z kolejki rusza od razu: wynik poprzedniego musi zostać do przeczytania.
                if (running && (!message_clock_.isValid() || message_clock_.elapsed() >= 10'000)) {
                    job_message_.clear();
                }
                emit jobChanged();
            });
    connect(core_, &ClientCore::settingsLoaded, this, [this](const QVariantMap& m) {
        if (settings_sent_ > 0) {
            late_settings_ = m;  // starsze niż to, co gracz właśnie wybrał
        } else {
            setSettings(m);
        }
    });
    connect(core_, &ClientCore::achievementsLoaded, this, &AppState::setAchievements);
    connect(core_, &ClientCore::artSourcesLoaded, this, [this](const QVariantList& l) { setArtSources(l); });
    connect(core_, &ClientCore::vaultLoaded, this, &AppState::setVault);
    connect(core_, &ClientCore::updatesChecked, this, [this](const QString& summary) {
        updates_summary_ = summary;
        emit updatesSummaryChanged();
    });
    connect(core_, &ClientCore::started, this, &AppState::coreStarted);
    connect(core_, &ClientCore::foldersLoaded, this, &AppState::setFolders);
    connect(core_, &ClientCore::unfinishedLoaded, this, [this](const QStringList& ids) {
        library_.setUnfinished(QSet<QString>(ids.begin(), ids.end()));
    });
    connect(core_, &ClientCore::programUpdateFound, this, &AppState::setNewVersion);
    connect(core_, &ClientCore::restartRequested, this, [] {
        QCoreApplication::exit();  // nie `quit`: ono pyta okna, a przy Decku główne tylko się chowa
    });
    connect(core_, &ClientCore::adminKnown, this, &AppState::setAdmin);
    connect(core_, &ClientCore::descriptionFound, this, &AppState::descriptionFound);
    connect(core_, &ClientCore::releasesFound, this, &AppState::releasesFound);
    connect(core_, &ClientCore::pendingDevices, this,
            [this](const QVariantList& items) { setPendingDevices(items); });
    {
        std::error_code ec;
        std::filesystem::remove_all(root / "data" / "images" / "podglad", ec);  // poprzednie uruchomienie
        for (std::filesystem::directory_iterator it(root / "data" / "images" / "ruch", ec), end;
             !ec && it != end; it.increment(ec)) {
            std::error_code busy;
            if (it->path().extension() == ".tmp") {  // zapis przerwany zamknięciem programu
                std::filesystem::remove(it->path(), busy);
            }
        }
    }
    // Klucze serwisów należą do gracza: jego folder znany jest po wyborze.
    connect(core_, &ClientCore::playerOpened, this,
            [this, root](const QVariantMap& player, const QString& folder) {
                setPlayer(player);
                if (const std::filesystem::path account(folder.toStdWString()); account != account_dir_) {
                    navigation_.reset();
                    account_dir_ = account;
                    art_.setBackend([root, account] { return ArtBrowser::program(root, account); });
                }
            });
    connect(core_, &ClientCore::playersLoaded, this, &AppState::setPlayers);
    connect(core_, &ClientCore::relaunchRequested, this, &AppState::changePlayer);
    const auto motion = [this, root] {
        motion_.setBackend([root, account = account_dir_] {
            auto b = ArtBrowser::program(root, account);
            b.dir = root / "data" / "images" / "ruch";
            return b;
        });
    };
    connect(core_, &ClientCore::artMatchesLoaded, this, [this](const cli::app::ArtSync::Matches& m) {
        art_.setMatches(m);
        motion_.setMatches(m);
    });
    connect(&art_, &ArtBrowser::matched, this, [this](const cli::app::ArtSync::Matches& changed) {
        for (const auto& [key, match] : changed) {
            motion_.setMatch(QString::fromStdString(key.first), key.second, match);
        }
        post([c = core_, changed] { c->rememberArt(changed); });
    });
    connect(core_, &ClientCore::artSourcesLoaded, this, motion);  // nowy albo usunięty klucz
    connect(this, &AppState::phaseChanged, &motion_, &ArtMotion::retry);
    connect(this, &AppState::jobChanged, this, &AppState::updateMotion);
    if (common::diag::on()) {
        traceUi();
    }
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, &AppState::updateMotion);
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) {
            post([c = core_] { c->wake(); });
        } else if (state == Qt::ApplicationSuspended && handheld()) {
            post([c = core_] { c->sleep(); });
        }
    });
    autostart_.emplace(QCoreApplication::applicationFilePath().toStdWString());
    worker_.start();
    const QString r = QString::fromStdWString(root.wstring());
    post([c = core_, r, mode] { c->start(r, mode); });
}

// 7-18: zadania z paska, stan programu i zacięcia okna.
void AppState::traceUi() {
    namespace diag = common::diag;
    static constexpr int kTick = 50;
    connect(this, &AppState::phaseChanged, this, [this] { diag::line("stan: " + phase_.toStdString()); });
    connect(this, &AppState::jobChanged, this,
            [this, title = QString(), start = diag::Clock::now()]() mutable {
                const QString now = job_active_ ? job_title_ : QString();
                if (now == title) {
                    return;
                }
                if (!title.isEmpty()) {
                    diag::line("zadanie: koniec „" + title.toStdString() + "” po " +
                               std::to_string(diag::ms_since(start)) + " ms" +
                               (job_message_.isEmpty() ? "" : ": " + job_message_.toStdString()));
                }
                if (!now.isEmpty()) {
                    diag::line("zadanie: początek „" + now.toStdString() + "”");
                }
                title = now;
                start = diag::Clock::now();
            });
    auto* tick = new QTimer(this);
    tick->setTimerType(Qt::PreciseTimer);
    connect(tick, &QTimer::timeout, this, [this, last = diag::Clock::now()]() mutable {
        constexpr int kStall = 200;
        const auto gap = diag::ms_since(last) - kTick;
        if (gap >= kStall) {
            diag::line("okno: zacięcie " + std::to_string(gap) + " ms" +
                       (job_active_ ? ", zadanie „" + job_title_.toStdString() + "”" : ""));
        }
        last = diag::Clock::now();
    });
    tick->start(kTick);
}

void AppState::enroll(const QString& link, const QString& login, const QString& password,
                      const QString& deviceName) {
    enroll_error_.clear();
    enrolling_ = true;
    enroll_waiting_ = false;
    emit enrollErrorChanged();
    emit enrollingChanged();
    post([c = core_, link, login, password, deviceName] { c->enroll(link, login, password, deviceName); });
}

void AppState::startEnroll() {
    if (core_ == nullptr) {
        openEnroll();
        return;
    }
    post([c = core_] { c->startEnroll(); });  // rdzeń odmawia w trakcie zadania z grą
}

void AppState::openEnroll() {
    enroll_error_.clear();
    emit enrollErrorChanged();
    enroll_optional_ = true;
    setPhase(QStringLiteral("enroll"));
}

void AppState::stopEnroll() {
    post([c = core_] { c->stopEnroll(); });
}

void AppState::createDeviceEnroll() {
    device_enroll_ = {{QStringLiteral("busy"), true}};
    emit deviceEnrollChanged();
    post([c = core_] { c->createDeviceEnroll(); });
}

void AppState::clearDeviceEnroll() {
    device_enroll_.clear();
    emit deviceEnrollChanged();
}

QString AppState::linkKind(const QString& link) {
    const QString text = link.trimmed();
    if (text.isEmpty()) {
        return {};
    }
    const auto target = cli::app::parse_enroll_uri(text.toStdString());
    return !target ? QStringLiteral("bad") : target->code ? QStringLiteral("code") : QStringLiteral("login");
}

QString AppState::clipboardText() {
    const auto* c = QGuiApplication::clipboard();
    return c != nullptr ? c->text().trimmed().left(2048) : QString();
}

std::optional<QStringList> AppState::chosenDlcs(const QVariant& dlcs) {
    return dlcs.isValid() && !dlcs.isNull() ? std::optional(dlcs.toStringList()) : std::nullopt;
}

void AppState::measureInstall(const QString& package, const QStringList& languages, const QVariant& dlcs,
                              double extrasBytes) {
    post([c = core_, package, languages, chosen = chosenDlcs(dlcs), extrasBytes] {
        c->measureInstall(package, languages, chosen, extrasBytes);
    });
}

void AppState::setInstallCost(const QVariantMap& cost) {
    install_cost_ = cost;
    emit installCostChanged();
}

void AppState::cancelEnroll() {
    if (adding_player_) {
        changePlayer();  // niedokończonego gracza usuwa następny start
        return;
    }
    setNotice({});  // ekran łączenia pokazuje komunikat, a ten był o rejestracji
    setPhase(QStringLiteral("loading"));
    post([c = core_] { c->cancelEnroll(); });
}

void AppState::takeGame(const QVariantMap& game) {
    if (game.value(QStringLiteral("asked")).toString() != asked_game_) {
        return;
    }
    game_ = game;
    emit gameChanged();
}
void AppState::failGame(const QString& gameId, const QString& message) {
    addProblem(message);
    if (gameId != asked_game_) {
        return;
    }
    if (game_.contains(QStringLiteral("gameId"))) {  // nieudane odświeżenie: ostatnie dane zostają
        setJobFinished(false, message);
        return;
    }
    game_ = {{QStringLiteral("failed"), message}};
    emit gameChanged();
}
void AppState::openGame(const QString& gameId) {
    asked_game_ = gameId;
    game_ = {};
    emit gameChanged();
    post([c = core_, gameId] { c->openGame(gameId); });
}

void AppState::install(const QString& gameId, const QStringList& languages, bool withExtras,
                       const QStringList& extrasSkipped, const QVariant& dlcs) {
    if (!storage_allowed()) {
        after_storage_ = [this, gameId, languages, withExtras, extrasSkipped, dlcs] {
            install(gameId, languages, withExtras, extrasSkipped, dlcs);
        };
        storage_ask_ = true;
        emit storageAskChanged();
        return;
    }
    if (handheld() && !folders_ok_) {
        after_folders_ = [this, gameId, languages, withExtras, extrasSkipped, dlcs] {
            install(gameId, languages, withExtras, extrasSkipped, dlcs);
        };
        post([c = core_] { c->publishFolders(); });  // dalej w `setFolders`
        return;
    }
    post([c = core_, gameId, languages, withExtras, extrasSkipped, chosen = chosenDlcs(dlcs)] {
        c->install(gameId, languages, withExtras, extrasSkipped, chosen);
    });
}

void AppState::answerStorage(bool open) {
    storage_ask_ = false;
    emit storageAskChanged();
    if (!open) {
        after_storage_ = nullptr;
        return;
    }
    ask_storage();
}

// Ustawienia systemu zasłaniają program; powrót do niego = gracz już zdecydował.
void AppState::storageAnswered(Qt::ApplicationState state) {
    if (state != Qt::ApplicationActive || storage_ask_ || !after_storage_) {
        return;
    }
    const auto go = std::exchange(after_storage_, nullptr);
    if (storage_allowed()) {
        go();
    } else {
        setJobFinished(false, QStringLiteral("Bez zgody na dostęp do plików gra się nie zainstaluje."));
    }
}

void AppState::showDownload() {
    DownloadNotice now =
        job_background_ ? download_notice(queue_, 0, 0) : download_notice(queue_, job_done_, job_total_);
    if (now != download_) {
        download_ = std::move(now);
        show_download(download_.title, download_.percent);
    }
}

void AppState::setFolders(const QVariantMap& folders) {
    folders_ = folders;
    emit foldersChanged();
    if (!after_folders_ || folders_ask_) {
        return;
    }
    if (folders_.value(QStringLiteral("asked")).toBool()) {
        folders_ok_ = true;
        std::exchange(after_folders_, nullptr)();
    } else {
        folders_ask_ = true;
        emit foldersAskChanged();
    }
}

void AppState::answerFolders(bool install) {
    folders_ask_ = false;
    emit foldersAskChanged();
    if (install) {
        post([c = core_] { c->confirmFolders(); });  // zapisane foldery wracają przez `setFolders`
    } else {
        after_folders_ = nullptr;
    }
}

QVariantMap AppState::browseFolders(const QString& path) const {
    const QStringList names = storage_roots();
    std::vector<std::filesystem::path> roots;
    roots.reserve(static_cast<std::size_t>(names.size()));
    for (const QString& root : names) {
        roots.push_back(common::path_of(root.toStdString()));
    }
    const auto list = cli::app::list_folders(roots, common::path_of(path.toStdString()));
    QStringList folders;
    for (const std::string& f : list.folders) {
        folders.append(QString::fromStdString(f));
    }
    return {{QStringLiteral("path"), QString::fromStdString(list.path)},
            {QStringLiteral("parent"), QString::fromStdString(list.parent)},
            {QStringLiteral("folders"), folders},
            {QStringLiteral("roots"), names}};
}

void AppState::openFolders() {
    post([c = core_] { c->publishFolders(); });
}

void AppState::showFolder(const QString& key) const {
    std::filesystem::path dir(
        folders_.value(key).toMap().value(QStringLiteral("path")).toString().toStdWString());
    std::error_code ec;
    while (!std::filesystem::exists(dir, ec) && dir.has_relative_path()) {
        dir = dir.parent_path();  // powstanie przy pierwszej grze
    }
    if (!dir.empty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdWString(dir.wstring())));
    }
}

void AppState::connectNow() {
    post([c = core_] { c->connectNow(); });
}

void AppState::resetView() {
    library_.clearFilters();
    library_.setSearch({});
    setSetting(QStringLiteral("library.show"), QStringLiteral("all"));
}

void AppState::addProblem(const QString& text) {
    if (text.isEmpty() || text == QStringLiteral("Anulowano.")) {
        return;
    }
    problems_.prepend(QVariantMap{{QStringLiteral("at"), QDateTime::currentMSecsSinceEpoch()},
                                  {QStringLiteral("text"), text},
                                  {QStringLiteral("details"), problem_details(text)}});
    while (problems_.size() > 20) {
        problems_.removeLast();
    }
    emit problemsChanged();
}

QString AppState::problemsText() const {
    QString out = QStringLiteral("EmuStart %1, połączenie: %2\n").arg(programVersion(), phase_);
    for (const QVariant& v : problems_) {
        const QVariantMap p = v.toMap();
        out += QStringLiteral("\n%1  %2\n")
                   .arg(QDateTime::fromMSecsSinceEpoch(p.value(QStringLiteral("at")).toLongLong())
                            .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")),
                        p.value(QStringLiteral("text")).toString());
        if (const QString details = p.value(QStringLiteral("details")).toString(); !details.isEmpty()) {
            out += QStringLiteral("    %1\n").arg(details);
        }
    }
    return redacted(out);
}

void AppState::copyProblems() const {
    if (auto* c = QGuiApplication::clipboard(); c != nullptr) {
        c->setText(problemsText());
    }
}

void AppState::adopt(const QString& gameId) {
    post([c = core_, gameId] { c->adopt(gameId); });
}

void AppState::chooseFolder(const QString& key) {
#ifndef _WIN32
    (void)key;  // wybór folderu przez okno systemu Android dojdzie z pobieraniem gier
#else
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;  // COM wątku okna uruchamia Qt
    DWORD options = 0;
    if (FAILED(
            CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
        FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM)) ||
        FAILED(dialog->Show(GetActiveWindow()))) {
        return;  // także rezygnacja gracza
    }
    Microsoft::WRL::ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (SUCCEEDED(dialog->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
        const QString chosen = QString::fromWCharArray(path);
        CoTaskMemFree(path);
        setSetting(key, chosen);
    }
#endif
}

void AppState::installExtras(const QString& gameId, const QStringList& skipped) {
    post([c = core_, gameId, skipped] { c->installExtras(gameId, skipped); });
}

void AppState::chooseExtras(const QString& gameId, const QStringList& skipped) {
    post([c = core_, gameId, skipped] { c->chooseExtras(gameId, skipped); });
}

void AppState::chooseDlcs(const QString& gameId, const QStringList& dlcs) {
    post([c = core_, gameId, dlcs] { c->chooseDlcs(gameId, dlcs); });
}

void AppState::chooseTask(const QString& gameId, const QString& key) {
    post([c = core_, gameId, key] { c->chooseTask(gameId, key); });
}

QString AppState::languageName(const QString& tag) {
    if (tag == QStringLiteral("en")) {
        return QStringLiteral("English");
    }
    if (tag == QStringLiteral("es")) {
        return QStringLiteral("español");
    }
    const QString name = QLocale(tag).nativeLanguageName();
    return name.isEmpty() ? tag : name;
}

void AppState::chooseVersion(const QString& gameId, const QString& key) {
    post([c = core_, gameId, key] { c->chooseVersion(gameId, key); });
}

void AppState::chooseEmulator(const QString& gameId, const QString& key) {
    post([c = core_, gameId, key] { c->chooseEmulator(gameId, key); });
}

void AppState::setBatocera(const QVariantMap& state) {
    batocera_ = state;
    emit batoceraChanged();
}

void AppState::openEmulator(const QString& key) {
    post([c = core_, key] { c->openEmulator(key); });
}

void AppState::planExport() {
    if (!batocera_.contains(QStringLiteral("running"))) {
        setBatocera({});
    }
    post([c = core_, games = library_.favoriteGames()] { c->planExport(games); });
}

void AppState::startExport() {
    post([c = core_] { c->startExport(); });
}

void AppState::stopExport() {
    core_->stopExport();
}

void AppState::openSystemEmulators() {
    post([c = core_] { c->openSystemEmulators(); });
}

void AppState::chooseSystemEmulator(const QString& system, const QString& key) {
    post([c = core_, system, key] { c->chooseSystemEmulator(system, key); });
}

void AppState::setSystemEmulators(const QVariantMap& list) {
    system_emulators_ = list;
    emit systemEmulatorsChanged();
}

void AppState::hideSystem(const QString& key) {
    QStringList hidden = settings_[QStringLiteral("hidden")].toString().split(u',', Qt::SkipEmptyParts);
    if (!hidden.contains(key)) {
        setSetting(QStringLiteral("library.hidden"), (hidden << key).join(u','));
    }
}

void AppState::showSystems(const QStringList& shown) {
    QStringList hidden = settings_[QStringLiteral("hidden")].toString().split(u',', Qt::SkipEmptyParts);
    for (const QVariant& s : systems()) {
        const QString key = s.toMap()[QStringLiteral("key")].toString();
        hidden.removeAll(key);
        if (!shown.contains(key)) {
            hidden << key;
        }
    }
    setSetting(QStringLiteral("library.hidden"), hidden.join(u','));
}

void AppState::setGameMenu(const QString& menu) {
    if (game_menu_ != menu) {
        game_menu_ = menu;
        emit gameMenuChanged();
    }
}

void AppState::chooseGameMenu(const QString& key) {
    using Action = cli::app::GameMenuAction;
    if (core_ != nullptr) {
        core_->requestGameMenu(key == QStringLiteral("exit")        ? Action::exit
                               : key == QStringLiteral("save")      ? Action::save
                               : key == QStringLiteral("load")      ? Action::load
                               : key == QStringLiteral("save_exit") ? Action::save_exit
                                                                    : Action::back);
    }
}

void AppState::update(const QString& gameId) {
    post([c = core_, gameId] { c->update(gameId); });
}

void AppState::repair(const QString& gameId) {
    post([c = core_, gameId] { c->repair(gameId); });
}

void AppState::play(const QString& gameId, const QString& saves, const QString& state) {
    setSaveConflict({});
    post([c = core_, gameId, saves, state] { c->play(gameId, saves, state); });
}

void AppState::sendEnter() {
    if (QWindow* w = QGuiApplication::focusWindow()) {
        constexpr quint32 kScanEnter = 28;
        for (const auto type : {QEvent::KeyPress, QEvent::KeyRelease}) {
            QKeyEvent e(type, Qt::Key_Return, Qt::NoModifier, kScanEnter, 0, 0);
            QGuiApplication::sendEvent(w, &e);
        }
    }
}

void AppState::openEmuSettings() {
    setEmuSettings({});
    post([c = core_] { c->openEmuSettings(); });
}

void AppState::restoreEmuSettings(const QString& family, const QString& version) {
    post([c = core_, family, version] { c->restoreEmuSettings(family, version); });
}

void AppState::setEmuSettings(const QVariantMap& settings) {
    emu_settings_ = settings;
    emit emuSettingsChanged();
}

void AppState::openSaves(const QString& gameId) {
    setSaves({});
    post([c = core_, gameId] { c->openSaves(gameId); });
}

void AppState::changeSaves(const QString& gameId, const QString& what, const QString& name,
                           const QString& value) {
    setSaves({});
    post([c = core_, gameId, what, name, value] { c->changeSaves(gameId, what, name, value); });
}

void AppState::setSaves(const QVariantMap& saves) {
    saves_ = saves;
    emit savesChanged();
}

void AppState::setSaveConflict(const QVariantMap& conflict) {
    if (save_conflict_ != conflict) {
        save_conflict_ = conflict;
        emit saveConflictChanged();
    }
}

void AppState::remove(const QString& gameId, bool removeGame, const QStringList& extrasRemove) {
    post([c = core_, gameId, removeGame, extrasRemove] { c->remove(gameId, removeGame, extrasRemove); });
}

void AppState::cancelJob() {
    if (core_ != nullptr) {
        core_->requestCancel();  // flaga atomowa: zadanie trwa na wątku roboczym, kolejka by czekała
    }
}

void AppState::changeQueue(const QString& gameId, const QString& action) {
    post([c = core_, gameId, action] { c->changeQueue(gameId, action); });
}

void AppState::setQueue(const QVariantList& jobs) {
    queue_ = jobs;
    showDownload();
    emit queueChanged();
}

void AppState::setSettings(const QVariantMap& settings) {
    const QSet<QString> before = hidden_systems(settings_);
    const std::uint32_t flags_before = hidden_flags(settings_);
    const QString series = QStringLiteral("hiddenSeries");
    const bool series_changed = settings_.value(series).toString() != settings.value(series).toString();
    const auto differs = [&](const QString& name) { return settings_.value(name) != settings.value(name); };
    const bool deck_changed = differs(QStringLiteral("deck"));
    settings_ = settings;
    const QSet<QString> hidden = hidden_systems(settings_);
    const std::uint32_t flags = hidden_flags(settings_);
    library_.setSort(settings_.value(QStringLiteral("sort")).toString());
    library_.setFilters(settings_.value(QStringLiteral("filters")).toString());
    library_.setSeriesOrder(settings_.value(QStringLiteral("seriesOrder")).toString());
    library_.setShow(settings_.value(QStringLiteral("show")).toString());
    motion_.setOn(settings_.value(QStringLiteral("animations")).toString() != QStringLiteral("0"));
    if (hidden != before || flags != flags_before || series_changed) {
        library_.setHidden(hidden);
        library_.setHiddenFlags(flags);
        library_.setHiddenSeries(settings_.value(series).toString());
        rebuildSources();
        emit systemsChanged();
    }
    if (deck_changed && autostart_ &&
        settings_.value(QStringLiteral("deck")).toString() == QStringLiteral("1")) {
        autostart_->follow();
    }
    deck_.setSort(settings_.value(QStringLiteral("sort")).toString());
    for (LibraryModel* m : {&deck_, whole_.get()}) {
        if (m != nullptr) {
            m->setSeriesOrder(settings_.value(QStringLiteral("seriesOrder")).toString());
            m->setHidden(hidden);
            m->setHiddenFlags(flags);
        }
    }
    if (deck_changed || hidden != before || flags != flags_before || series_changed) {
        rebuildDeck();
    }
    emit settingsChanged();
    mergePads();
    // Telefon i tablet zawsze w widoku TV: ustawienie widoku jest wspólne z komputerem gracza.
    setTv(settings_.value(QStringLiteral("profile")).toString() == QStringLiteral("tv") || force_tv_ ||
          touch_);
}

void AppState::setPads(const QVariantList& connected) {
    connected_pads_ = connected;
    mergePads();
}

// Zapisana kolejność, a na jej końcu pady widziane pierwszy raz.
void AppState::mergePads() {
    const QString key = QStringLiteral("pads");
    QVariantList known =
        QJsonDocument::fromJson(settings_.value(key).toString().toUtf8()).array().toVariantList();
    bool added = false;
    for (const QVariant& pad : connected_pads_) {
        const auto same = [&pad](const QVariant& k) {
            return k.toMap().value(QStringLiteral("id")) == pad.toMap().value(QStringLiteral("id"));
        };
        if (std::ranges::none_of(known, same)) {
            known.append(pad);
            added = true;
        }
    }
    applyPads(known, added && settings_.contains(key));  // przed odczytem ustawień zapis skasowałby kolejność
}

void AppState::movePad(const QString& id, int index) {
    QVariantList known = pads_;
    for (qsizetype i = 0; i < known.size(); ++i) {
        if (known[i].toMap().value(QStringLiteral("id")).toString() == id) {
            known.move(i, std::clamp<qsizetype>(index, 0, known.size() - 1));
            applyPads(known, true);
            return;
        }
    }
}

void AppState::applyPads(QVariantList known, bool save) {
    std::vector<std::string> order;
    QJsonArray saved;
    int player = 0;
    for (QVariant& pad : known) {
        const QVariantMap m = pad.toMap();
        const QString id = m.value(QStringLiteral("id")).toString();
        const QString name = m.value(QStringLiteral("name")).toString();
        const bool here = std::ranges::any_of(connected_pads_, [&id](const QVariant& c) {
            return c.toMap().value(QStringLiteral("id")).toString() == id;
        });
        order.push_back(id.toStdString());
        saved.append(QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("name"), name}});
        pad = QVariantMap{{QStringLiteral("id"), id},
                          {QStringLiteral("name"), name},
                          {QStringLiteral("player"), here ? ++player : 0}};
    }
    cli::infra::set_pad_order(std::move(order));
    if (known != pads_) {
        pads_ = std::move(known);
        emit padsChanged();
    }
    if (save) {
        setSetting(QStringLiteral("pads.order"),
                   QString::fromUtf8(QJsonDocument(saved).toJson(QJsonDocument::Compact)));
    }
}

void AppState::setJobProgress(const QString& title, double done, double total, const QString& unit,
                              bool background) {
    if (background && job_running_) {
        return;  // pasek pokazuje zadanie gracza
    }
    job_background_ = background;
    // Praca w tle nie zasłania od razu komunikatu o wyniku gry albo instalacji.
    if (background && !job_message_.isEmpty() && message_clock_.isValid() &&
        message_clock_.elapsed() < 10'000) {
        return;
    }
    if (!job_active_ || title != job_title_) {
        eta_.reset();  // nowe zadanie albo etap: tempo liczone od nowa
        eta_clock_.start();
    }
    const auto eta = eta_.update(static_cast<double>(eta_clock_.elapsed()) / 1000.0, done, total);
    job_eta_ = eta ? *eta : -1;
    job_active_ = true;
    job_title_ = title;
    job_done_ = done;
    job_total_ = total;
    job_unit_ = unit;
    showDownload();
    if (!job_running_ || !message_clock_.isValid() || message_clock_.elapsed() >= 10'000) {
        job_message_.clear();  // w trakcie zadania: wynik krótkiego polecenia widać przez chwilę nad postępem
    }
    emit jobChanged();
}

void AppState::setJobFinished(bool ok, const QString& message) {
    if (!ok) {
        addProblem(message);
    }
    if (job_running_) {  // krótkie polecenie albo praca w tle; zadanie gracza trwa dalej
        if (!message.isEmpty()) {
            message_clock_.start();
            job_message_ = ok ? message : QStringLiteral("Błąd: ") + message;
            emit jobChanged();
        }
        return;
    }
    job_active_ = false;
    if (job_background_ && message.isEmpty()) {
        job_background_ = false;
        emit jobChanged();
        return;
    }
    job_background_ = false;
    message_clock_.start();
    job_message_ = ok ? message : QStringLiteral("Błąd: ") + message;  // po sukcesie: komunikat dla gracza
    emit jobChanged();
}

void AppState::setPendingDevices(const QVariantList& items) {
    pending_devices_ = items;
    emit pendingDevicesChanged();
}

void AppState::setSetting(const QString& key, const QString& value) {
    if (key == QStringLiteral("profile")) {
        force_tv_ = false;  // wybór gracza jest ważniejszy niż `--tv`
    }
    if (key == QStringLiteral("deck.enabled") && value == QStringLiteral("0")) {
        setAutostart(false);  // bez Decka program otwierałby przy starcie systemu całe okno
    }
    {  // na ekranie od razu; odrzuconą wartość cofnie `settingsLoaded`
        static const QMap<QString, QString> kNames{
            {QStringLiteral("profile"), QStringLiteral("profile")},
            {QStringLiteral("updates.check_interval"), QStringLiteral("interval")},
            {QStringLiteral("updates.apply_policy"), QStringLiteral("policy")},
            {QStringLiteral("tv.logo_size"), QStringLiteral("logoSize")},
            {QStringLiteral("look.animations"), QStringLiteral("animations")},
            {QStringLiteral("look.series_desktop"), QStringLiteral("seriesDesktop")},
            {QStringLiteral("look.series_tv"), QStringLiteral("seriesTv")},
            {QStringLiteral("look.art_size"), QStringLiteral("artSize")},
            {QStringLiteral("look.scroll_speed"), QStringLiteral("scrollSpeed")},
            {QStringLiteral("look.touch_view"), QStringLiteral("touchView")},
            {QStringLiteral("deck.enabled"), QStringLiteral("deck")},
            {QStringLiteral("deck.layout"), QStringLiteral("deckLayout")},
            {QStringLiteral("deck.told"), QStringLiteral("deckTold")},
            {QStringLiteral("library.show"), QStringLiteral("show")},
            {QStringLiteral("library.hidden"), QStringLiteral("hidden")},
            {QStringLiteral("library.hide"), QStringLiteral("hide")},
            {QStringLiteral("library.hidden_series"), QStringLiteral("hiddenSeries")},
            {QStringLiteral("library.series_saved"), QStringLiteral("seriesSaved")},
            {QStringLiteral("library.series_order"), QStringLiteral("seriesOrder")},
            {QStringLiteral("library.sort"), QStringLiteral("sort")},
            {QStringLiteral("library.filters"), QStringLiteral("filters")},
            {QStringLiteral("account.languages"), QStringLiteral("languages")},
            {QStringLiteral("pads.order"), QStringLiteral("pads")},
            {QStringLiteral("achievements.hardcore"), QStringLiteral("hardcore")},
            {QStringLiteral("xenia.full_version"), QStringLiteral("xeniaFull")},
            {QStringLiteral("account.regions"), QStringLiteral("regions")}};
        if (core_ == nullptr || kNames.contains(key)) {
            QVariantMap m = settings_;
            m.insert(kNames.value(key, key), value);
            setSettings(m);
        }
    }
    if (core_ == nullptr) {  // testy QML: bez rdzenia
        return;
    }
    ++settings_sent_;
    post([this, c = core_, key, value] {
        c->setSetting(key, value);
        QMetaObject::invokeMethod(
            this,
            [this] {
                if (--settings_sent_ == 0 && late_settings_) {
                    setSettings(*std::exchange(late_settings_, std::nullopt));
                }
            },
            Qt::QueuedConnection);
    });
}

void AppState::setArtSources(const QVariantList& sources) {
    art_sources_ = sources;
    emit artSourcesChanged();
}

void AppState::setVault(const QVariantMap& state) {
    vault_ = state;
    emit vaultChanged();
}

void AppState::syncVault() {
    post([c = core_] { c->syncVault(); });
}

void AppState::startVault() {
    post([c = core_] { c->startVault(); });
}

void AppState::joinVault(const QString& code) {
    post([c = core_, code] { c->joinVault(code); });
}

void AppState::chooseVaultKey(const QString& name, bool mine) {
    post([c = core_, name, mine] { c->chooseVaultKey(name, mine); });
}

void AppState::renewVaultCode() {
    post([c = core_] { c->renewVaultCode(); });
}

namespace {
void copySecretText(const QString& text) {
    auto* c = QGuiApplication::clipboard();
    if (c == nullptr || text.isEmpty()) {
        return;
    }
    auto* data = new QMimeData;  // NOLINT(cppcoreguidelines-owning-memory): przejmuje go schowek
    data->setText(text);
    // Historia schowka Windows i jej kopia w chmurze pomijają ten wpis.
    data->setData(QStringLiteral("application/x-qt-windows-mime;value="
                                 "\"ExcludeClipboardContentFromMonitorProcessing\""),
                  QByteArray(4, '\0'));
    c->setMimeData(data);
}
}  // namespace

void AppState::copyVaultCode() const {
    copySecretText(vault_.value(QStringLiteral("code")).toString());
}

void AppState::copyDeviceEnrollUri() const {
    copySecretText(device_enroll_.value(QStringLiteral("uri")).toString());
}

void AppState::hideVaultCode() {
    post([c = core_] { c->hideVaultCode(); });
}

void AppState::leaveVault() {
    post([c = core_] { c->leaveVault(); });
}

void AppState::deleteVault(const QString& password) {
    post([c = core_, password] { c->deleteVault(password); });
}

void AppState::setAchievements(const QVariantMap& state) {
    achievements_ = state;
    emit achievementsChanged();
}

void AppState::raLogin(const QString& user, const QString& password) {
    achievements_.insert(QStringLiteral("checking"), true);
    achievements_.insert(QStringLiteral("message"), QString());
    emit achievementsChanged();
    post([c = core_, user, password] { c->raLogin(user, password); });
}

void AppState::raUse(const QString& family) {
    post([c = core_, family] { c->raUse(family); });
}

void AppState::raLogout() {
    post([c = core_] { c->raLogout(); });
}

void AppState::setArtKey(const QString& provider, const QString& key) {
    for (QVariant& v : art_sources_) {
        QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == provider) {
            m.insert(QStringLiteral("checking"), true);
            m.insert(QStringLiteral("message"), QString());
            v = m;
        }
    }
    emit artSourcesChanged();
    post([c = core_, provider, key] { c->setArtKey(provider, key); });
}

void AppState::chooseArt(const QString& gameId, const QString& kind, bool animated, const QString& ref) {
    const auto from = art_.providerOf(ref);
    if (!from && !ref.isEmpty()) {
        return;
    }
    if (from && gameId == art_.gameId()) {
        art_.remember(*from);
    }
    const QString provider = from ? QString::fromStdString(std::string(api::to_string(*from))) : QString();
    post([c = core_, gameId, kind, animated, provider, ref] {
        c->chooseArt(gameId, kind, animated, provider, ref);
    });
}

void AppState::removeArtKey(const QString& provider) {
    post([c = core_, provider] { c->removeArtKey(provider); });
}

void AppState::findSeries() {
    post([c = core_] { c->findSeries(); });
}

void AppState::checkUpdatesNow() {
    updates_summary_ = QStringLiteral("Sprawdzam…");
    emit updatesSummaryChanged();
    post([c = core_] { c->checkUpdatesNow(); });
}

QString AppState::programVersion() const {
    return QString::fromUtf8(common::kVersion.data(), static_cast<qsizetype>(common::kVersion.size()));
}

void AppState::setNewVersion(const QString& version, double bytes) {
    if (version != new_version_) {
        new_version_ = version;
        new_version_bytes_ = bytes;
        emit newVersionChanged();
    }
}

void AppState::installProgram() {
    emit installProgramRequested();
    const QStringList args = force_tv_ ? QStringList{QStringLiteral("--tv")} : QStringList{};
    post([c = core_, args] { c->installProgram(args); });
}

void AppState::setAdmin(bool admin) {
    if (admin_ != admin) {
        admin_ = admin;
        emit adminChanged();
    }
}

void AppState::findDescription(const QString& gameId, const QString& query) {
    post([c = core_, gameId, query] { c->findDescription(gameId, query); });
}

void AppState::setDescription(const QString& gameId, const QString& title, qint64 id) {
    post([c = core_, gameId, title, id] { c->setDescription(gameId, title, id); });
}

void AppState::findReleases(const QString& gameId, const QString& query) {
    post([c = core_, gameId, query] { c->findReleases(gameId, query); });
}

void AppState::setRelease(const QString& releaseId, const QString& mode, const QString& target) {
    post([c = core_, releaseId, mode, target] { c->setRelease(releaseId, mode, target); });
}

void AppState::decideDevice(qint64 requestId, bool allow) {
    QVariantList rest;
    for (const QVariant& v : std::as_const(pending_devices_)) {
        if (v.toMap().value(QStringLiteral("id")).toLongLong() != requestId) {
            rest.push_back(v);
        }
    }
    setPendingDevices(rest);
    post([c = core_, requestId, allow] { c->decideDevice(requestId, allow); });
}

QString AppState::defaultDeviceName() const {
    const QString model = device_model();
    return model.isEmpty() ? QSysInfo::machineHostName() : model;
}

bool AppState::onHandheld() noexcept {
    return handheld();
}

void AppState::scanCode() {
    scan_code([self = QPointer(this)](const QString& text, bool failed) {
        QMetaObject::invokeMethod(
            qApp,
            [self, code = text.trimmed().left(2048), failed] {
                if (self) {
                    emit self->codeScanned(code, failed);
                }
            },
            Qt::QueuedConnection);
    });
}

}  // namespace es::ui
