#include "es/ui/client_core.hpp"

#include "es/cli/app/account_prefs.hpp"
#include "es/cli/app/account_settings.hpp"
#include "es/cli/app/achievements.hpp"
#include "es/cli/app/collections.hpp"
#include "es/cli/app/device_folders.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/cli/infra/device_file.hpp"
#include "es/common/diag.hpp"
#include "es/common/path.hpp"
#include "es/crypto/base64.hpp"
#include "es/crypto/ct.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/crypto/random.hpp"
#include "es/storage/system_cipher.hpp"
#include "es/ui/android_bridge.hpp"
#include "es/ui/library_model.hpp"
#include "es/ui/problem_log.hpp"
#include "es/update/self_update.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QLocale>
#include <QSet>
#include <QUrl>
#include <qrcodegen.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>

namespace es::ui {

namespace {

namespace app = cli::app;
namespace fs = std::filesystem;
namespace infra = cli::infra;

QString qs(const std::string& s) {
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

std::string utf8(const QString& s) {
    return s.toUtf8().toStdString();
}

// Komunikaty dla gracza: co się stało i co dalej (brand-guidelines §5), bez szczegółów technicznych na
// pierwszym planie.
QString short_text(const app::ClientError& e) {
    switch (e.code) {
        case app::ClientErrc::network:
            return QStringLiteral("Serwer nie odpowiada. Sprawdź połączenie i spróbuj ponownie.");
        case app::ClientErrc::pin_mismatch:
            return QStringLiteral("Klucz serwera nie zgadza się z linkiem do połączenia. Nie łączę się.");
        case app::ClientErrc::rejected:
            return QStringLiteral("Serwer odrzucił dane logowania albo urządzenie.");
        case app::ClientErrc::forbidden:
            return QStringLiteral("Serwer nie pozwala na to z tej sieci.");
        case app::ClientErrc::rate_limited:
            return QStringLiteral("Za dużo prób. Spróbuj za chwilę.");
        case app::ClientErrc::no_space:
            return e.message.empty() ? QStringLiteral("Za mało miejsca na dysku.") : qs(e.message);
        case app::ClientErrc::storage:
            return QStringLiteral(
                "Program nie może zapisać albo odczytać swoich danych. Uruchom EmuStart ponownie. Jeśli to "
                "nie "
                "pomoże, skopiuj szczegóły w Ustawieniach, w dziale „Pomoc”.");
        case app::ClientErrc::cancelled:
            return QStringLiteral("Anulowano.");
        case app::ClientErrc::denied:
            return QStringLiteral("Administrator serwera odrzucił ten komputer. Zapytaj go o powód.");
        case app::ClientErrc::expired:
            return QStringLiteral(
                "Nikt nie zatwierdził tego komputera na czas. Połącz się jeszcze raz albo weź nowy link ze "
                "strony serwera.");
        case app::ClientErrc::token_lost:
            // R3-06: serwer wydaje klucz urządzenia tylko raz, więc ponowienie go nie zwróci.
            return QStringLiteral(
                "Administrator zatwierdził to urządzenie, ale klucz urządzenia nie dotarł (przerwane "
                "połączenie). "
                "Ze względów bezpieczeństwa serwer wydaje go tylko raz. Poproś administratora, żeby w panelu "
                "usunął to urządzenie, a potem zarejestruj je ponownie.");
        default:
            return qs(e.message);
    }
}

QString describe(const app::ClientError& e) {
    const QString text = short_text(e);
    if (!e.message.empty() && e.code != app::ClientErrc::cancelled) {
        remember_problem(text, QStringLiteral("kod %1: %2").arg(static_cast<int>(e.code)).arg(qs(e.message)));
    }
    return text;
}

QVariantMap cost_map(const app::InstallCost& c) {
    return {{QStringLiteral("download"), static_cast<double>(c.download)},
            {QStringLiteral("disk"), static_cast<double>(c.disk)},
            {QStringLiteral("free"), c.place.free ? static_cast<double>(*c.place.free) : -1.0},
            {QStringLiteral("drive"), qs(c.place.drive)}};
}

QStringList strings_of(const std::vector<std::string>& list) {
    QStringList out;
    for (const std::string& s : list) {
        out.append(qs(s));
    }
    return out;
}

constexpr auto kReconnectMax = std::chrono::minutes(5);
// Kopia preferencji konta w ustawieniach: wartości po przecinku, do pokazania bez połączenia.
constexpr const char* kLanguagesKey = "account.languages";
constexpr const char* kRegionsKey = "account.regions";
constexpr const char* kCheckAccount = "account.check";  // "1" = po połączeniu od nowa sprawdź, czyje to konto

std::vector<std::string> strings(const QStringList& list) {
    std::vector<std::string> out;
    for (const QString& s : list) {
        out.push_back(s.toStdString());
    }
    return out;
}

std::string joined(const std::vector<std::string>& items) {
    std::string out;
    for (const std::string& i : items) {
        out += (out.empty() ? "" : ",") + i;
    }
    return out;
}
const QString kAccountTry = QStringLiteral("retroachievements");  // w `key_try_` obok dostawców grafik
const QString kRevoked = QStringLiteral("Urządzenie zostało unieważnione. Zarejestruj je ponownie.");

}  // namespace

ClientCore::ClientCore(QObject* parent, std::chrono::milliseconds reconnect,
                       std::optional<std::filesystem::path> steam, app::Elevate elevate)
    : QObject(parent),
      elevate_(std::move(elevate)),
      steam_folder_(std::move(steam)),
      reconnect_base_(reconnect),
      reconnect_(reconnect) {
    qRegisterMetaType<LibraryItems>();
    qRegisterMetaType<LibraryArtPtr>();
    qRegisterMetaType<LibraryGroupsPtr>();
    job_side_ = new QObject;  // NOLINT(cppcoreguidelines-owning-memory): usuwa go koniec wątku
    job_side_->moveToThread(&job_thread_);
    connect(&job_thread_, &QThread::finished, job_side_, &QObject::deleteLater);
    job_thread_.start();
    for (Lane* lane : {&player_net_, &back_net_}) {
        lane->side = new QObject;  // NOLINT(cppcoreguidelines-owning-memory): usuwa go koniec wątku
        lane->side->moveToThread(&lane->thread);
        connect(&lane->thread, &QThread::finished, lane->side, &QObject::deleteLater);
        lane->thread.start();
    }
}

ClientCore::~ClientCore() {
    stopping_ = true;
    if (link_) {
        link_->closed = true;
    }
    stopSeries();
    stopArt();
    // Praca w wątkach używa pól tego obiektu.
    for (QThread* t : {&job_thread_, &player_net_.thread, &back_net_.thread}) {
        t->quit();
    }
    for (QThread* t : {&job_thread_, &player_net_.thread, &back_net_.thread}) {
        t->wait();
    }
}

void ClientCore::away(Lane& lane, std::function<void()> work, std::function<void()> done) {
    QMetaObject::invokeMethod(
        lane.side,
        [this, work = std::move(work), done = std::move(done)]() mutable {
            if (stopping_) {
                return;
            }
            work();
            QMetaObject::invokeMethod(this, std::move(done), Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

template <class Work, class Done>
void ClientCore::ask(Lane& lane, Work work, Done done) {
    if (!link_) {
        return;
    }
    const auto result = std::make_shared<std::optional<std::invoke_result_t<Work&, Link&>>>();
    away(
        lane,
        [link = link_, work = std::move(work), result]() mutable {
            if (!link->closed) {
                result->emplace(work(*link));
            }
        },
        [this, link = link_, done = std::move(done), result]() mutable {
            if (link == link_ && *result) {
                done(std::move(**result));
            }
        });
}

void ClientCore::settled(std::function<void()> f) {
    away(
        back_net_, [] {},
        [this, f = std::move(f)] { away(player_net_, [] {}, [this, f] { exclusive(f); }); });
}

void ClientCore::closeLink() {
    if (link_) {
        link_->closed = true;
    }
    link_.reset();
    link_open_ = false;
    // Wyniki kroków w toku już nie wrócą.
    media_running_ = media_busy_ = series_art_busy_ = saves_pull_busy_ = false;
    media_queue_.clear();
    runtime_running_ = false;
    chosen_.clear();
    series_art_total_ = 0;
    art_busy_ = art_due_ = false;
    art_pauses_.clear();
    connected_ = pump_busy_ = poll_busy_ = false;
    stale_pump_ = stale_media_ = false;
    steam_store_busy_ = false;
    prefs_next_.reset();
    vault_busy_ = false;
    vault_next_.clear();
    vault_status_.reset();
    vault_conflicts_.clear();
    vault_choices_.clear();
    vault_code_ = storage::SecretValue("");
    account_id_ = 0;
    publishVault();
}

void ClientCore::stopArt() {
    if (art_) {
        art_->stop();
        art_.reset();
    }
}

namespace {

constexpr std::string_view kPin = "player.pin";

struct Pin {
    std::optional<storage::SecretValue> value;
    bool unknown = false;  // plik zajęty albo błąd dysku: to nie znaczy, że PIN-u nie ma
    [[nodiscard]] bool asks() const { return value || unknown; }
};

std::string pin_guard(std::int64_t id) {
    return "pin.guard:" + std::to_string(id);
}  // złe próby gracza

Pin pin_of(const fs::path& folder) {
    const auto keys = storage::SecretStore::open(folder / "keys.bin");
    return keys ? Pin{keys->get(kPin)}
                : Pin{std::nullopt, keys.error().code == storage::SecretErrc::io_error};
}

}  // namespace

void ClientCore::start(const QString& root, const QString& mode) {
    root_ = std::filesystem::path(root.toStdWString());
    auto opened = infra::ClientRoot::open(root_);
    if (!opened) {
        emit phaseChanged(
            QStringLiteral("failed"),
            QStringLiteral("Katalog programu nie nadaje się na dane klienta: ") + qs(opened.error().message));
        return;
    }
    client_root_ = std::make_unique<infra::ClientRoot>(std::move(*opened));
    auto db = infra::open_client_db(client_root_->data() / "client.sqlite");
    if (!db) {
        emit phaseChanged(QStringLiteral("failed"),
                          QStringLiteral("Nie da się otworzyć bazy klienta: ") + qs(db.error().message));
        return;
    }
    db_ = std::make_unique<db::Database>(std::move(*db));
    accounts_ = std::make_unique<infra::AccountStore>(*db_, client_root_->data());
    (void)accounts_->prune();
    const auto players = accounts_->list();
    const auto last = accounts_->active();
    if (!players || !last) {
        emit phaseChanged(QStringLiteral("failed"),
                          QStringLiteral("Nie da się odczytać listy graczy: ") +
                              qs((players ? last.error() : players.error()).message));
        return;
    }
    if (mode == QStringLiteral("players") || pin_of(accounts_->folder(*last)).asks() ||
        (players->size() > 1 && mode != QStringLiteral("hidden"))) {
        updates_ = std::make_unique<infra::UpdateStore>(*db_);
        publishSettings();  // widok (pulpit albo telewizor) ostatniego gracza
        publishPlayers();
        emit started();
        return;
    }
    openAccount();
}

void ClientCore::publishPlayers(const QString& message) {
    const auto players = accounts_->list();
    const auto last = accounts_->active();
    QVariantList out;
    if (players && last) {
        for (const infra::Account& a : *players) {
            out.append(QVariantMap{{QStringLiteral("id"), static_cast<qint64>(a.id)},
                                   {QStringLiteral("name"), qs(a.name)},
                                   {QStringLiteral("pin"), pin_of(accounts_->folder(a.id)).asks()},
                                   {QStringLiteral("last"), a.id == *last}});
        }
    }
    emit playersLoaded(out, message);
    if (!cache_) {  // gracz już otwarty (odmowa usunięcia PIN-u): ekran zostaje
        emit phaseChanged(QStringLiteral("accounts"), {});
    }
}

QString ClientCore::checkPin(qint64 id, const QString& pin) {
    const Pin wanted = pin_of(accounts_->folder(id));
    if (wanted.unknown) {
        return QStringLiteral("Nie da się teraz odczytać PIN-u. Spróbuj za chwilę.");
    }
    if (!wanted.value) {
        return {};
    }
    const std::string key = pin_guard(id);
    const auto stored = updates_->setting(key);
    if (!stored) {
        return QStringLiteral("Nie da się teraz sprawdzić PIN-u: ") + qs(stored.error().message);
    }
    int tries = 0;
    std::int64_t last = 0;
    std::istringstream(stored->value_or("")) >> tries >> last;
    const std::int64_t now = QDateTime::currentMSecsSinceEpoch();
    const auto save = [&](int n) {
        return updates_->set_setting(key, std::to_string(n) + " " + std::to_string(now));
    };
    if (last > now) {  // zegar cofnięty: czekanie liczy się od teraz, nie do dawnej daty
        last = now;
        if (const auto r = save(tries); !r) {
            return QStringLiteral("Nie da się teraz sprawdzić PIN-u: ") + qs(r.error().message);
        }
    }
    const std::int64_t wait =
        tries < 3 ? 0 : std::min<std::int64_t>(300'000, std::int64_t{2000} << std::min(tries - 3, 8));
    if (const std::int64_t left = last + wait - now; left > 0) {
        return QStringLiteral("Za dużo złych PIN-ów. Spróbuj za %1 s.").arg((left + 999) / 1000);
    }
    const bool good = crypto::ct_equal(wanted.value->reveal(), utf8(pin));
    // 6d-4: celowe, nie upraszczać.
    const bool repeated = good && pin_ready_ == id;
    pin_ready_ = good && !repeated ? id : 0;
    if (const auto r = save(repeated ? 0 : std::min(tries + 1, 1000)); !r) {
        pin_ready_ = 0;
        return QStringLiteral("Nie da się teraz sprawdzić PIN-u: ") + qs(r.error().message);
    }
    return repeated ? QString() : QStringLiteral("Zły PIN.");
}

void ClientCore::choosePlayer(qint64 id, const QString& pin) {
    if (cache_ || !accounts_) {
        return;  // gracz już wybrany
    }
    if (const QString refused = checkPin(id, pin); !refused.isEmpty()) {
        publishPlayers(refused);
        return;
    }
    if (const auto r = accounts_->activate(id); !r) {
        publishPlayers(QStringLiteral("Nie da się wczytać danych gracza: ") + qs(r.error().message));
        return;
    }
    openAccount();
}

void ClientCore::newPlayer() {
    if (cache_ || !accounts_) {
        return;
    }
    // Jedyny gracz bez połączenia z serwerem sam jest nowym graczem.
    const auto players = accounts_->list();
    std::error_code ec;
    const bool fresh = players && players->size() == 1 &&
                       !fs::exists(accounts_->folder(players->front().id) / "device.bin", ec);
    if (!fresh) {
        if (const auto r = accounts_->create(); !r) {
            publishPlayers(QStringLiteral("Nie da się dodać gracza: ") + qs(r.error().message));
            return;
        }
    }
    openAccount();
}

void ClientCore::publishPlayer() {
    const auto players = accounts_->list();
    const auto id = accounts_->active();
    if (!players || !id) {
        return;
    }
    const auto it = std::ranges::find(*players, *id, &infra::Account::id);
    emit playerOpened({{QStringLiteral("name"), it == players->end() ? QString() : qs(it->name)},
                       {QStringLiteral("pin"), keys_ && keys_->contains(kPin)},
                       {QStringLiteral("others"), static_cast<int>(players->size()) - 1}},
                      QString::fromStdWString(client_root_->account_dir().wstring()));
}

void ClientCore::setPin(const QString& pin, const QString& old) {
    if (!keys_) {
        return;
    }
    const auto id = accounts_->active();
    const QString refused = id ? checkPin(*id, old) : qs(id.error().message);
    if (!refused.isEmpty()) {
        publishPlayers(refused);
        return;
    }
    const std::string value = utf8(pin);
    const auto saved = value.empty() ? keys_->erase(kPin) : keys_->set(kPin, storage::SecretValue(value));
    if (!saved) {
        emit jobFinished(false, QStringLiteral("Nie da się zapisać PIN-u: ") + qs(saved.error().message));
    } else {
        std::ignore = updates_->set_setting(pin_guard(*id), "0 0");  // nowy PIN: licznik od zera
    }
    publishPlayer();
}

void ClientCore::removePlayer(qint64 id) {
    if (!accounts_) {
        return;
    }
    const auto now = accounts_->active();
    if (!now) {
        return;
    }
    if (const auto r = accounts_->remove_later(id == 0 ? *now : id); !r) {
        emit jobFinished(false, QStringLiteral("Nie da się usunąć gracza: ") + qs(r.error().message));
        return;
    }
    emit relaunchRequested();
}

void ClientCore::openAccount() {
    const auto id = accounts_->active();
    if (!id) {
        emit phaseChanged(QStringLiteral("failed"),
                          QStringLiteral("Nie da się odczytać danych gracza: ") + qs(id.error().message));
        return;
    }
    client_root_->account = accounts_->folder(*id);
    cache_ = std::make_unique<infra::LibraryCache>(*db_);
    updates_ = std::make_unique<infra::UpdateStore>(*db_);
    const auto pending = updates_->setting(kCheckAccount);
    verifying_account_ = !pending || (*pending && **pending == "1");
    const auto keys_file = client_root_->account_dir() / "keys.bin";
    auto keys = storage::SecretStore::open(keys_file);
    if (!keys && keys.error().code == storage::SecretErrc::corrupt) {
        // Folder programu z innego komputera: kluczy nie da się odczytać, więc gracz wpisze je ponownie.
        // Poprzednie kopie zostają: folder może wrócić na komputer, który je odczyta.
        std::error_code ec;
        for (int n = 1; n < 100; ++n) {
            const auto old = client_root_->account_dir() / ("keys.bin.old" + std::to_string(n));
            if (!std::filesystem::exists(old, ec)) {
                std::filesystem::rename(keys_file, old, ec);
                break;
            }
        }
        keys = storage::SecretStore::open(keys_file);
    }
    if (keys) {
        keys_.emplace(std::move(*keys));
        app::drop_unused_keys(*keys_);  // nieudane usunięcie ponowi następny start
        keys_claimed_ = !verifying_account_ || !app::keys_owner(*keys_);
    }
    publishPlayer();
    publishSettings();
    publishArtSources();
    publishVault();
    if (!verifying_account_) {
        if (const auto matches = app::ArtSync::matches(*db_)) {
            emit artMatchesLoaded(*matches);
        }
        publishAchievements();
        publishGroups();
    }
    series_art_ = std::make_unique<app::SeriesArt>(client_root_->data() / "images",
                                                   client_root_->data() / "series-art.json");
    publishSeriesArt();
    publishLibrary();
    emit started();
    if (const auto failed = update::failed_update(update::client_at(root_))) {
        emit jobFinished(false,
                         QStringLiteral("Nowa wersja programu (%1) nie uruchomiła się. Wróciła poprzednia, "
                                        "a gry i ustawienia zostały bez zmian.")
                             .arg(qs(failed->version)));
        update::forget_failed_update(update::client_at(root_));
    }
    art_timer_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    art_timer_->setSingleShot(true);
    connect(art_timer_, &QTimer::timeout, this, &ClientCore::artSlice);
    steam_timer_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    steam_timer_->setSingleShot(true);
    connect(steam_timer_, &QTimer::timeout, this, [this] {
        if (!link_ || !online_) {
            return;
        }
        series_due_ = art_due_ = true;
        if (!art_busy_ && (!art_timer_->isActive() || (art_ && art_step_.wait.count() > 0))) {
            art_over_ = !art_;  // same serie, bez nowej rundy grafik
            art_timer_->start(0);
        }
    });
    pump_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    pump_->setInterval(250);
    connect(pump_, &QTimer::timeout, this, &ClientCore::pumpEvents);
    // Harmonogram aktualizacji (§6.3 pkt 1): co godzinę sprawdzenie terminu. Timery raz na proces: sesja
    // (`openSession`) tylko je uruchamia, unieważnienie (`revoked`) zatrzymuje — ponowna rejestracja ich nie
    // dubluje.
    hourly_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    hourly_->setInterval(std::chrono::hours(1));
    connect(hourly_, &QTimer::timeout, this, [this] {
        if (playing_) {
            return;
        }
        if (!online_) {
            catch_up_ = true;  // pytanie wyłączonego serwera blokuje wątek
            return;
        }
        checkProgram(false);
        runScheduler(false);
        startRuntime();
        syncArt();
        syncSeriesArt();
        syncVault();
    });
    pending_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    pending_->setInterval(std::chrono::seconds(30));
    connect(pending_, &QTimer::timeout, this, &ClientCore::pollPending);
    saves_pull_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    saves_pull_->setInterval(std::chrono::seconds(15));
    connect(saves_pull_, &QTimer::timeout, this, &ClientCore::pullSaves);
    chosen_timer_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    chosen_timer_->setInterval(std::chrono::seconds(5));
    connect(chosen_timer_, &QTimer::timeout, this, &ClientCore::askChosen);
    steam_store_next_ =
        new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    steam_store_next_->setSingleShot(true);
    connect(steam_store_next_, &QTimer::timeout, this, [this] { askSteamStore(); });
    steam_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    steam_->setInterval(std::chrono::seconds(30));
    connect(steam_, &QTimer::timeout, this, &ClientCore::scanSteam);
    steam_->start();
    scanSteam();
    openSession();
}

// Dwa komplety (8-33): dla krótkich poleceń i dla zadań. Każdy na swoim połączeniu z bazą.
ClientCore::Services ClientCore::makeServices(db::Database& db) {
    Services s;
    s.installer = std::make_unique<app::PackageInstaller>(*session_, db, *client_root_);
    s.launcher = std::make_unique<app::Launcher>(*session_, *s.installer, db);
    s.launcher->set_game_menu({.open =
                                   [this](const app::GameMenu::Offer& o) {
                                       game_menu_ = app::GameMenuAction::none;
                                       emit gameMenuChanged(
                                           QStringLiteral("menu") +
                                           (o.save ? QStringLiteral(" save") : QString()) +
                                           (o.load ? QStringLiteral(" load") : QString()) +
                                           (o.save_exit ? QStringLiteral(" save_exit") : QString()) +
                                           (o.failed ? QStringLiteral(" failed") : QString()));
                                   },
                               .close = [this] { emit gameMenuChanged(QString()); },
                               .action = [this] { return game_menu_.exchange(app::GameMenuAction::none); }});
    s.launcher->set_stopping([this] { return stopping_.load(); });
    s.launcher->set_gog_saves([] {
        QFile file(QStringLiteral(":/emustart/gog_saves.json"));
        return file.open(QIODevice::ReadOnly) ? file.readAll().toStdString() : std::string();
    });
    s.launcher->set_achievements([this] { return job_account_; });
    s.finalizer =
        std::make_unique<app::GogFinalizer>(db, *client_root_, registry_, elevate_, app::system_folders);
    // 5c-23: w czasie instalacji/naprawy gry GOG redist i HKLM idą do sesji `es-elevate` (jedno UAC); bez
    // sesji jak dawniej — okno UAC na krok.
    s.finalizer->set_redist_runner(
        [this](const fs::path& exe, const std::wstring& args, std::string_view id) {
            if (auto up = elevated_.lock(); up && up->state() != app::ElevatedSession::State::failed) {
                return up->run_redist(id);
            }
            return app::run_redist_checked(exe, args, id);
        });
    s.finalizer->set_reg_importer(
        [this](const std::vector<app::RegValue>& values, bool remove,
               const std::vector<app::RegValue>& keys) -> std::optional<app::ClientResult<app::ElevatedRun>> {
            if (auto up = elevated_.lock(); up && up->state() != app::ElevatedSession::State::failed) {
                return up->import_reg(values, remove, keys);
            }
            return std::nullopt;
        });
    s.finalizer->set_op_runner([this](const app::AdminOp& op) -> app::ClientResult<app::ElevatedRun> {
        if (!op.admin) {
            return app::run_admin_op(op, app::run_hidden);
        }
        if (auto up = elevated_.lock(); up && up->state() != app::ElevatedSession::State::failed) {
            return up->run_admin(op);
        }
        return app::run_admin_op(op, app::run_elevated_in);
    });
    s.finalizer->set_sdb_runner([this](const fs::path& file, const std::string& guid,
                                       bool remove) -> std::optional<app::ClientResult<app::ElevatedRun>> {
        if (auto up = elevated_.lock(); up && up->state() != app::ElevatedSession::State::failed) {
            return up->run_sdb(file, guid, remove);
        }
        return std::nullopt;
    });
    s.provisioner = std::make_unique<app::RuntimeProvisioner>(*session_, *s.installer, db);
    s.actions = std::make_unique<app::GameActions>(*session_, *s.installer, *s.launcher, *s.finalizer,
                                                   *s.provisioner);
    s.installer->set_before_update([l = s.launcher.get(), a = s.actions.get()](const std::string& package,
                                                                               const app::InstallOptions& o) {
        auto kept = package.starts_with("gog:") ? l->keep_gog_saves(package) : app::ClientResult<void>{};
        return kept ? a->before_update(package, o) : kept;
    });
    s.installer->set_after_update(
        [a = s.actions.get()](const std::string& package) { a->after_update(package); });
    s.actions->set_elevation([this]() -> std::shared_ptr<void> {
        // Pasek mówi, po co jest okno Windows, zanim zasłoni ekran; potem wraca nazwa zadania.
        emit jobProgress(QStringLiteral("Windows pyta o zgodę na biblioteki i ustawienia gry"), 0, 0,
                         QStringLiteral("bytes"));
        std::shared_ptr<app::ElevatedSession> up =
            app::ElevatedSession::open(client_root_->root / "es-elevate.exe");
        emit jobProgress(job_title_, 0, 0, QStringLiteral("bytes"));
        elevated_ = up;
        // Dziennik stanu sesji: przy błędzie każdy krok wraca do własnego okna UAC.
        using State = app::ElevatedSession::State;
        std::ofstream(client_root_->data() / "logs" / "es-elevate.log", std::ios::app)
            << QDateTime::currentDateTime().toString(Qt::ISODate).toStdString() << ' '
            << (up->state() == State::active     ? "aktywna"
                : up->state() == State::declined ? "odmowa"
                                                 : "błąd: ")
            << up->failure() << '\n';
        return up;
    });
    return s;
}

void ClientCore::openSession() {
    auto id = infra::load_device(client_root_->device_file());
    if (!id && id.error().code == infra::DeviceFileErrc::io_error) {
        emit phaseChanged(
            QStringLiteral("failed"),
            QStringLiteral("System nie udostępnił teraz zapisanego logowania. Zamknij program i "
                           "uruchom go ponownie."));
        return;
    }
    if (!id) {
        emit phaseChanged(
            QStringLiteral("enroll"),
            id.error().code == infra::DeviceFileErrc::missing
                ? QString()
                : QStringLiteral("Plik urządzenia jest z innego komputera albo uszkodzony. Zarejestruj "
                                 "urządzenie ponownie."));
        return;
    }
    if (const auto scoped = cache_->server(id->server_id, mixedServers(id->server_id)); !scoped) {
        emit phaseChanged(QStringLiteral("failed"), qs(scoped.error().message));
        return;
    }
    const auto open = [this] { return infra::open_client_db(client_root_->data() / "client.sqlite"); };
    auto player_db = open();
    auto back_db = open();
    auto job_db = open();
    if (!player_db || !back_db || !job_db) {
        const auto& e = !player_db ? player_db.error() : !back_db ? back_db.error() : job_db.error();
        emit phaseChanged(QStringLiteral("failed"),
                          QStringLiteral("Nie da się otworzyć bazy klienta: ") + qs(e.message));
        return;
    }
    art_timer_->stop();
    stopSeries();
    stopArt();
    closeLink();
    prefs_.reset();
    session_ = std::make_shared<app::Session>(std::move(*id));
    session_->hold(verifying_account_);
    const auto link = std::make_shared<Link>(session_, std::move(*player_db), std::move(*back_db),
                                             client_root_->data(), client_root_->account_dir());
    link->player = makeServices(link->player_db);
    link->back = makeServices(link->back_db);
    link_ = link;
    Services now = makeServices(*db_);
    installer_ = std::move(now.installer);
    launcher_ = std::move(now.launcher);
    scheduler_.reset();
    job_ = {};
    job_db_ = std::make_unique<db::Database>(std::move(*job_db));
    job_ = makeServices(*job_db_);
    job_updates_ = std::make_unique<infra::UpdateStore>(*job_db_);
    launcher_->recover();
    applyLanguages();
    media_resynced_ = media_changed_ = art_changed_ = false;
    scheduler_ = std::make_unique<app::UpdateScheduler>(*job_.installer, *job_updates_);
    program_check_ = {};
    app::InstallOptions finishing;
    finishing.pause = [this] { return stopping_.load(); };
    finishing.progress = [this, last = std::uint64_t{101}](std::uint64_t done, std::uint64_t total) mutable {
        if (const std::uint64_t percent = total == 0 ? 100 : done * 100 / total; percent != last) {
            last = percent;
            emit phaseChanged(QStringLiteral("loading"),
                              QStringLiteral("KOŃCZĘ PRZERWANĄ AKTUALIZACJĘ… %1%").arg(percent));
        }
    };
    if (auto recovered = installer_->recover(finishing); !recovered) {
        emit jobFinished(false, describe(recovered.error()));
    } else if (auto bindings = job_.provisioner->recover_bindings(); !bindings) {
        emit jobFinished(false, describe(bindings.error()));
    }
    online_ = false;
    if (verifying_account_) {
        showLocalSoon();
        verifyAccount(true);
        return;
    }
    startLibrarySync();
}

void ClientCore::showLocalSoon() {
    // Serwer, który milczy, nie zasłania gier z tego komputera.
    QTimer::singleShot(std::chrono::seconds(3), this, [this, wait = std::weak_ptr(link_)] {
        const auto rev = cache_->rev();
        const auto local = cache_->all(true);
        if (wait.lock() == link_ && link_ && !link_open_ && ((rev && *rev) || (local && !local->empty()))) {
            emit phaseChanged(QStringLiteral("offline"), QStringLiteral("Łączę się z serwerem…"));
            publishInstalled();
            publishLibrary(true);
        }
    });
}

void ClientCore::verifyAccount(bool first) {
    ask(
        back_net_,
        [](Link& l) -> app::ClientResult<void> {
            if (auto token = l.session->access_token(); !token) {
                return std::unexpected(token.error());
            }
            return {};
        },
        [this, first](const app::ClientResult<void>& valid) {
            if (!valid && valid.error().code == app::ClientErrc::network) {
                // Serwer chwilowo milczy: rejestracja jest ważna, więc próba wraca sama, a gry z tego
                // komputera działają.
                emit phaseChanged(QStringLiteral("offline"), describe(valid.error()));
                if (first) {  // ponowienia nie odświeżają listy, którą gracz właśnie przewija
                    publishInstalled();
                    publishLibrary(true);
                }
                QTimer::singleShot(reconnect_base_, this, [this, wait = std::weak_ptr(link_)] {
                    if (link_ && wait.lock() == link_) {
                        verifyAccount(false);
                    }
                });
                return;
            }
            if (playing_) {
                // Gra zaczęta przed odpowiedzią serwera kończy się na dotychczasowym koncie.
                QTimer::singleShot(reconnect_base_, this, [this, wait = std::weak_ptr(link_)] {
                    if (link_ && wait.lock() == link_) {
                        verifyAccount(false);
                    }
                });
                return;
            }
            session_->hold(false);
            if (!valid || session_->login().empty()) {
                endSession(QStringLiteral("Nie udało się potwierdzić gracza. Połącz się ponownie."));
            } else if (confirmAccount()) {
                publishGroups();
                publishAchievements();
                if (const auto matches = app::ArtSync::matches(*db_)) {
                    emit artMatchesLoaded(*matches);
                }
                startLibrarySync();
            }
        });
}

// Czy któryś z pozostałych graczy na tym komputerze ma inny serwer (albo nie da się tego odczytać).
bool ClientCore::mixedServers(const std::string& server) {
    const auto active = accounts_->active();
    const auto players = accounts_->list();
    if (!active || !players) {
        return true;
    }
    return std::ranges::any_of(*players, [&](const infra::Account& player) {
        if (player.id == *active) {
            return false;
        }
        const auto device = infra::load_device(accounts_->folder(player.id) / "device.bin");
        return device ? device->server_id != server : device.error().code != infra::DeviceFileErrc::missing;
    });
}

app::ClientResult<void> ClientCore::Link::copyChoices(db::Database& db, const std::filesystem::path& folder) {
    const auto copy = infra::copy_choices(db, folder);
    if (!copy) {
        return std::unexpected(app::ClientError{app::ClientErrc::storage, copy.error().message});
    }
    if (*copy) {
        remember_problem(
            QStringLiteral("Serwer przysłał wszystkie dane od nowa"),
            QStringLiteral("Twoje wcześniejsze wybory są w pliku: ") + qs(common::utf8_of(**copy)));
    }
    return {};
}

void ClientCore::startLibrarySync() {
    ask(
        back_net_,
        [folder = client_root_->account_dir()](Link& l) {
            auto synced = l.sync.sync();
            db::DbResult<void> restored;
            if (synced && !l.session->login().empty()) {
                restored = infra::restore_art(l.back_db, folder, l.session->identity().server_id,
                                              std::to_string(l.session->user_id()));
            }
            return std::pair{std::move(synced), std::move(restored)};
        },
        [this](const auto& result) {
            if (!result.second) {
                remember_problem(QStringLiteral("Odtwarzanie grafik"), qs(result.second.error().message));
            }
            opened(result.first);
        });
    showLocalSoon();
}

// Po połączeniu od nowa nazwę konta zna dopiero serwer (link z kodem jej nie ma). Niewysłane czasy gry
// i ustawienia zostają tylko wtedy, gdy to nadal to samo konto.
bool ClientCore::confirmAccount() {
    const std::string login = session_->login();
    if (login.empty()) {
        return true;
    }
    account_id_ = session_->user_id();
    const app::VaultOwner owner{session_->identity().server_id, account_id_};
    if (verifying_account_) {
        const auto keys_of = keys_ ? app::keys_owner(*keys_) : std::nullopt;
        bool other = keys_of && account_id_ != 0 && *keys_of != owner;
        if (!keys_of || account_id_ == 0) {  // dane sprzed 8-65 znają tylko nazwę
            const auto before = db_->query_text(
                "SELECT a.name FROM accounts a JOIN settings s ON s.key = 'accounts.active' AND a.id = "
                "CAST(s.value AS INTEGER) UNION ALL SELECT name FROM accounts LIMIT 1");
            other = !before || !*before || qs(**before).compare(qs(login), Qt::CaseInsensitive) != 0;
        }
        if (other) {
            if (const auto r = app::forget_account(*db_); !r) {
                endSession(describe(r.error()));
                return false;
            }
            if (auto cleared = cache_->forget(); !cleared) {
                endSession(qs(cleared.error().message));
                return false;
            }
            publishSettings();
        }
    }
    bool claimed = true;
    if (keys_ && account_id_ != 0) {
        if (pending_vault_transfer_) {
            static_cast<void>(app::save_pending_transfer(*keys_, owner, *pending_vault_transfer_));
        }
        const auto moved = app::claim_keys(*keys_, owner);
        claimed = keys_claimed_ = moved.has_value();
        if (!claimed) {
            account_id_ = 0;  // klucze zostają tutaj: nie wiadomo, czyje są
            publishVault(QStringLiteral("Nie da się zapisać kluczy na dysku tego komputera."), true);
        } else if (*moved) {
            ++key_try_[kAccountTry];
            publishArtSources();
            publishAchievements();
            stopSeries();
            restartArt();
        }
    }
    if (verifying_account_) {
        // Nieprzejęte klucze: po ponownym uruchomieniu sprawdzenie od nowa.
        if (auto ready = updates_->set_setting(kCheckAccount, claimed ? "0" : "1"); !ready) {
            endSession(qs(ready.error().message));
            return false;
        }
        verifying_account_ = false;
    }
    if (accounts_->rename(login)) {
        publishPlayer();
    }
    return true;
}

void ClientCore::opened(const app::ClientResult<std::int64_t>& synced) {
    link_open_ = true;
    if (!confirmAccount()) {
        return;
    }
    if (!synced) {
        emit phaseChanged(QStringLiteral("offline"),
                          synced.error().code == app::ClientErrc::pin_mismatch
                              ? QStringLiteral("To inny serwer niż ten, z którym połączono ten komputer. "
                                               "Jeśli serwer został zmieniony, otwórz Ustawienia i wybierz "
                                               "POŁĄCZ Z SERWEREM OD NOWA.")
                              : describe(synced.error()));
    } else {
        emit phaseChanged(QStringLiteral("ready"), {});
        if (std::exchange(just_enrolled_, false)) {
            emit jobFinished(
                true, QStringLiteral("Połączono. Przygotowuję gry i grafiki w tle. Możesz już przeglądać "
                                     "bibliotekę i instalować gry."));
        }
    }
    online_ = synced.has_value();
    // Po połączeniu zmienia się zakres widocznych gier, nawet przy tej samej rewizji.
    publishInstalled();
    publishLibrary(true);
    reconnect_ = reconnect_base_;
    pump_->start();
    saves_pull_->start();
    hourly_->start();
    admin_ = true;  // nowe urządzenie może należeć do administratora
    emit adminKnown(false);
    pending_->start();
    catch_up_ = !synced;
    if (synced) {
        catchUp();
    }
}

void ClientCore::syncPreferences() {
    ask(
        player_net_,
        [wanted = strings(QLocale::system().uiLanguages())](Link& l) {
            return app::sync_preferences(*l.session, wanted);
        },
        [this](app::ClientResult<api::AccountPreferences> prefs) {
            if (!prefs || prefs_next_) {
                return;  // zostają języki z ostatniego połączenia albo właśnie wybrane
            }
            prefs_ = std::move(*prefs);
            (void)updates_->set_setting(kLanguagesKey, joined(prefs_->rom_languages));
            (void)updates_->set_setting(kRegionsKey, joined(prefs_->rom_regions));
            applyLanguages();
            publishSettings();
        });
}

void ClientCore::applyLanguages() {
    const auto saved = updates_->setting(kLanguagesKey);
    const QStringList list = saved && *saved ? qs(**saved).split(QLatin1Char(','), Qt::SkipEmptyParts)
                                             : QLocale::system().uiLanguages();
    const auto languages = strings(list);
    languages_ = saved && *saved ? languages : app::player_languages(languages);
}

// Języki i kolejność regionów są na koncie, więc zmiana wymaga serwera.
void ClientCore::setPreference(const std::string& key, const QString& value) {
    const auto list = strings(value.split(QLatin1Char(','), Qt::SkipEmptyParts));
    if (!prefs_ || list.empty()) {
        publishSettings();  // ekran pokazał już nową wartość
        return;
    }
    if (!link_) {
        publishSettings();
        return;
    }
    api::AccountPreferences next = prefs_next_.value_or(*prefs_);
    (key == kLanguagesKey ? next.rom_languages : next.rom_regions) = list;
    prefs_next_ = next;
    ask(
        player_net_, [next](Link& l) { return app::save_preferences(*l.session, next); },
        [this, next](const app::ClientResult<void>& r) {
            if (r) {
                prefs_ = next;
                (void)updates_->set_setting(kLanguagesKey, joined(next.rom_languages));
                (void)updates_->set_setting(kRegionsKey, joined(next.rom_regions));
                applyLanguages();
            } else {
                emit jobFinished(false, describe(r.error()));
            }
            if (prefs_next_ == next) {  // inaczej idzie już następna zmiana
                prefs_next_.reset();
                publishSettings();
            }
        });
}

void ClientCore::publishSettings() {
    QVariantMap m;
    const auto get = [this](const char* key, const char* fallback) {
        auto v = updates_->setting(key);
        return v && *v ? qs(**v) : QString::fromLatin1(fallback);
    };
    m.insert(QStringLiteral("profile"), get("profile", "desktop"));
    m.insert(QStringLiteral("interval"), get("updates.check_interval", "daily"));
    m.insert(QStringLiteral("policy"), get("updates.apply_policy", "ask"));
    m.insert(QStringLiteral("logoSize"), get("tv.logo_size", "medium"));
    m.insert(QStringLiteral("animations"), get("look.animations", "1"));
    m.insert(QStringLiteral("seriesDesktop"), get("look.series_desktop", "picture"));
    m.insert(QStringLiteral("seriesTv"), get("look.series_tv", "picture"));
    m.insert(QStringLiteral("scrollSpeed"), get("look.scroll_speed", "normal"));
    m.insert(QStringLiteral("touchView"), get("look.touch_view", "board"));
    m.insert(QStringLiteral("deck"), get("deck.enabled", "0"));
    m.insert(QStringLiteral("deckTold"), get("deck.told", "0"));
    m.insert(QStringLiteral("deckLayout"), get("deck.layout", ""));
    m.insert(QStringLiteral("artSize"), get("look.art_size", "1"));
    m.insert(QStringLiteral("show"), get("library.show", "all"));
    m.insert(QStringLiteral("hidden"), get("library.hidden", ""));
    m.insert(QStringLiteral("hide"), get("library.hide", "beta,demo,prototype,program,pirate,bad_dump"));
    m.insert(QStringLiteral("hiddenSeries"), get("library.hidden_series", ""));
    m.insert(QStringLiteral("seriesSaved"), get("library.series_saved", ""));
    m.insert(QStringLiteral("seriesOrder"), get("library.series_order", ""));
    m.insert(QStringLiteral("sort"), get("library.sort", "title"));
    m.insert(QStringLiteral("filters"), get("library.filters", ""));
    // Wybór w drodze na serwer: inaczej ekran wróciłby do starego, a następna zmiana by go zgubiła.
    m.insert(QStringLiteral("languages"),
             prefs_next_ ? qs(joined(prefs_next_->rom_languages)) : get(kLanguagesKey, ""));
    m.insert(QStringLiteral("pads"), get("pads.order", ""));
    m.insert(QStringLiteral("hardcore"), get("achievements.hardcore", "0"));
    m.insert(QStringLiteral("xeniaFull"), get("xenia.full_version", "0"));
    m.insert(QStringLiteral("regions"),
             prefs_next_ ? qs(joined(prefs_next_->rom_regions)) : get(kRegionsKey, "USA,World,Europe,Japan"));
    m.insert(QStringLiteral("gamesDir"), get(app::kGamesDirKey, ""));
    m.insert(QStringLiteral("romsDir"), get(app::kRomsDirKey, ""));
    emit settingsLoaded(m);
}

void ClientCore::publishArtSources(const QString& provider, const QString& message, bool failed) {
    QVariantList out;
    for (const app::ArtSource& s : app::art_sources()) {
        const QString id = qs(std::string(api::to_string(s.provider)));
        const bool here = id == provider;
        out.append(
            QVariantMap{{QStringLiteral("id"), id},
                        {QStringLiteral("label"), qs(std::string(s.label))},
                        {QStringLiteral("about"), qs(std::string(s.about))},
                        {QStringLiteral("keyPage"), qs(std::string(s.key_page))},
                        {QStringLiteral("keyLabel"), qs(std::string(s.key_label))},
                        {QStringLiteral("ready"), keys_ && keys_->contains(app::art_key_name(s.provider))},
                        {QStringLiteral("message"), here ? message : QString()},
                        {QStringLiteral("failed"), here && failed}});
    }
    emit artSourcesLoaded(out);
}

// Po połączeniu od nowa w sejfie mogą jeszcze leżeć klucze poprzedniego konta. Pusty = można je zmieniać.
QString ClientCore::keysBlocked() const {
    return keys_claimed_ ? QString()
           : online_     ? QStringLiteral(
                               "Nie da się zapisać kluczy na dysku tego komputera. Zwolnij miejsce i "
                               "uruchom program ponownie.")
                         : QStringLiteral("Najpierw połącz się z serwerem.");
}

bool ClientCore::keysMine(const QString& provider) {
    const QString why = keysBlocked();
    if (!why.isEmpty()) {
        publishArtSources(provider, why, true);
    }
    return why.isEmpty();
}

void ClientCore::setArtKey(const QString& provider, const QString& key) {
    const auto id = api::parse<api::ArtProvider>(utf8(provider));
    if (!id || !keys_) {
        publishArtSources(provider, QStringLiteral("Nie da się otworzyć pliku kluczy na tym komputerze."),
                          true);
        return;
    }
    if (!keysMine(provider)) {
        return;
    }
    const int turn = ++key_try_[provider];
    const auto r = std::make_shared<app::KeyCheck>(app::KeyCheck::unavailable);
    const auto work = [id = *id, value = storage::SecretValue(utf8(key.trimmed())), r] {
        net::PublicHttpsOptions o;
        o.allowed_hosts = app::art_key_hosts();
        o.timeout = std::chrono::seconds(10);
        o.total_timeout = std::chrono::seconds(30);
        o.max_response_bytes = std::size_t{1} << 20U;
        o.max_redirects = 0;  // klucz nie idzie za przekierowaniem
        net::PublicHttpsClient http(std::move(o));
        *r = app::check_key(id, value.reveal(), [&](const net::PublicRequest& q) { return http.send(q); });
    };
    away(player_net_, work,
         [this, provider, turn, id = *id, value = storage::SecretValue(utf8(key.trimmed())), r] {
             if (key_try_.value(provider) != turn || !keys_ || !keysMine(provider)) {
                 return;  // klucz zmieniony albo usunięty w czasie sprawdzania
             }
             if (*r == app::KeyCheck::saved && !keys_->set(app::art_key_name(id), value)) {
                 *r = app::KeyCheck::not_saved;
             }
             keyChecked(provider, *r);
         });
}

void ClientCore::keyChecked(const QString& provider, app::KeyCheck r) {
    QString message;
    switch (r) {
        case app::KeyCheck::saved:
            message = vault_status_ == app::VaultStatus::off
                          ? QStringLiteral(
                                "Klucz działa i jest zapisany. Niżej możesz włączyć przenoszenie "
                                "kluczy na inne komputery.")
                          : QStringLiteral("Klucz działa i jest zapisany.");
            break;
        case app::KeyCheck::malformed:
            message = QStringLiteral("To nie wygląda na klucz API. Skopiuj go w całości ze strony serwisu.");
            break;
        case app::KeyCheck::rejected:
            message = QStringLiteral("Serwis odrzucił ten klucz. Sprawdź, czy jest skopiowany w całości.");
            break;
        case app::KeyCheck::unavailable:
            message = QStringLiteral(
                "Nie udało się połączyć z serwisem. Klucz nie został zapisany, spróbuj później.");
            break;
        case app::KeyCheck::not_saved:
            message = QStringLiteral("Klucz działa, ale nie da się go zapisać na dysku.");
            break;
    }
    publishArtSources(provider, message, r != app::KeyCheck::saved);
    if (r == app::KeyCheck::saved) {
        stopSeries();
        restartArt();
        syncVault();
    }
}

namespace {

constexpr const char* kNoServer = "Bez połączenia z serwerem nie da się tego zrobić.";

}  // namespace

void ClientCore::publishVault(const QString& message, bool failed) {
    using S = app::VaultStatus;
    QString state = QStringLiteral("unknown");
    if (vault_status_) {
        switch (*vault_status_) {
            case S::off:
                state = QStringLiteral("off");
                break;
            case S::locked:
            case S::bad_code:
                state = QStringLiteral("locked");
                break;
            case S::missing:
                state = QStringLiteral("missing");
                break;
            case S::conflict:
                state = QStringLiteral("conflict");
                break;
            case S::suspicious:
                state = QStringLiteral("suspicious");
                break;
            case S::on:
            case S::bad_password:
            case S::too_big:
                state = QStringLiteral("on");
                break;
        }
    } else if (keys_ && app::has_vault(*keys_)) {
        state = QStringLiteral("waiting");
    }
    QVariantList conflicts;
    for (const app::ArtSource& s : app::art_sources()) {
        const std::string name = app::art_key_name(s.provider);
        if (std::ranges::find(vault_conflicts_, name) != vault_conflicts_.end()) {
            conflicts.append(QVariantMap{{QStringLiteral("name"), qs(name)},
                                         {QStringLiteral("label"), qs(std::string(s.label))}});
        }
    }
    emit vaultLoaded({{QStringLiteral("state"), state},
                      {QStringLiteral("busy"), vault_busy_},
                      {QStringLiteral("code"), qs(std::string(vault_code_.reveal()))},
                      {QStringLiteral("conflicts"), conflicts},
                      {QStringLiteral("message"), message},
                      {QStringLiteral("failed"), failed}});
}

void ClientCore::vaultNext() {
    vault_busy_ = false;
    if (!vault_next_.empty()) {
        const auto next = std::move(vault_next_.front());
        vault_next_.pop_front();
        next();
    }
}

bool ClientCore::vaultDo(std::function<VaultResult(Link&, const app::VaultState&)> work,
                         std::function<void(const VaultResult&)> done) {
    if (!keys_ || !link_ || !online_ || account_id_ == 0) {
        publishVault(QString::fromUtf8(kNoServer), true);
        return false;
    }
    if (vault_busy_) {
        vault_next_.emplace_back(
            [this, work = std::move(work), done = std::move(done)] { vaultDo(work, done); });
        return true;
    }
    vault_busy_ = true;
    const auto before = std::make_shared<const app::VaultState>(
        app::load_vault(*keys_, {link_->session->identity().server_id, account_id_}));
    ask(
        player_net_, [before, work = std::move(work)](Link& l) { return work(l, *before); },
        [this, before, done = std::move(done)](const VaultResult& r) {
            const auto changed = r && keys_ ? app::apply_vault(*keys_, *before, *r) : false;
            if (r) {
                using S = app::VaultStatus;
                if (r->status != S::bad_code && r->status != S::bad_password && r->status != S::too_big) {
                    vault_status_ = r->status;
                }
                vault_conflicts_ = r->conflicts;
                if (r->status != S::conflict) {
                    vault_choices_.clear();
                }
            }
            if (changed.value_or(false)) {
                publishArtSources();
                stopSeries();
                restartArt();
            }
            vault_busy_ = false;
            done(r);
            if (!changed) {  // po `done`: nowy kod działa już na serwerze, więc musi być widoczny
                publishVault(QStringLiteral("Nie da się zapisać kluczy na dysku tego komputera."), true);
            }
            vaultNext();
        });
    return true;
}

void ClientCore::syncVault() {
    if (!keys_ || !link_ || !online_ || account_id_ == 0) {
        return;  // zrobi to `catchUp`
    }
    const app::VaultOwner owner{link_->session->identity().server_id, account_id_};
    if (!pending_vault_transfer_) {
        pending_vault_transfer_ = app::load_pending_transfer(*keys_, owner);
    }
    const auto transfer = pending_vault_transfer_;
    vaultDo(
        [choices = vault_choices_, transfer](Link& l, const app::VaultState& s) {
            if (transfer && !s.key) {
                return app::join_vault_with_transfer(*l.session, s, transfer->pairing_key, transfer->box);
            }
            return app::sync_vault(*l.session, s, choices);
        },
        [this, transfer](const VaultResult& r) {
            if (!r) {
                publishVault(describe(r.error()), true);
            } else if (r->status == app::VaultStatus::too_big) {
                publishVault(QStringLiteral("Klucze są za długie, żeby je przenosić."), true);
            } else {
                if (transfer &&
                    (r->status == app::VaultStatus::on || r->status == app::VaultStatus::conflict ||
                     r->status == app::VaultStatus::suspicious)) {
                    pending_vault_transfer_.reset();
                    if (keys_) {
                        static_cast<void>(app::clear_pending_transfer(*keys_));
                    }
                }
                if (r->status == app::VaultStatus::locked) {
                    vault_code_ = storage::SecretValue("");  // inny komputer włączył to wcześniej
                }
                publishVault();
            }
        });
}

void ClientCore::startVault() {
    if (!keys_ || !link_ || !online_ || account_id_ == 0) {
        publishVault(QString::fromUtf8(kNoServer), true);
        return;
    }
    if (vault_busy_) {
        vault_next_.emplace_back([this] { startVault(); });
        return;
    }
    if (vault_status_ != app::VaultStatus::off && vault_status_ != app::VaultStatus::missing) {
        return;  // włączone poprzednim naciśnięciem albo na serwerze jest już paczka
    }
    const auto code = app::make_recovery_code();
    if (!code) {
        publishVault(QStringLiteral("Nie da się przygotować kodu odzyskiwania."), true);
        return;
    }
    vault_busy_ = true;
    publishVault();
    ask(
        player_net_,
        [code = *code, before = app::load_vault(*keys_, {link_->session->identity().server_id, account_id_})](
            Link&) { return app::start_vault(before, code.reveal()); },
        [this, code = *code](const app::VaultResult<app::VaultState>& made) {
            vault_busy_ = false;
            if (!made || !keys_ || !app::save_vault(*keys_, *made)) {
                publishVault(QStringLiteral("Nie da się przygotować kluczy do przeniesienia."), true);
                vaultNext();
                return;
            }
            vault_code_ = code;
            vault_status_.reset();
            syncVault();
        });
}

void ClientCore::joinVault(const QString& code) {
    if (vaultDo(
            [code = storage::SecretValue(utf8(code))](Link& l, const app::VaultState& s) {
                return app::join_vault(*l.session, s, code.reveal());
            },
            [this](const VaultResult& r) {
                if (!r) {
                    publishVault(describe(r.error()), true);
                } else if (r->status == app::VaultStatus::bad_code) {
                    publishVault(QStringLiteral("Ten kod nie pasuje. Sprawdź, czy jest wpisany w całości."),
                                 true);
                } else {
                    publishVault(r->status == app::VaultStatus::on ? QStringLiteral("Klucze są przywrócone.")
                                                                   : QString());
                }
            })) {
        publishVault();
    }
}

void ClientCore::chooseVaultKey(const QString& name, bool mine) {
    vault_choices_[utf8(name)] = mine;
    syncVault();
}

void ClientCore::renewVaultCode() {
    const auto code = app::make_recovery_code();
    if (!code) {
        publishVault(QStringLiteral("Nie da się przygotować kodu odzyskiwania."), true);
        return;
    }
    if (vaultDo(
            [code = *code](Link& l, const app::VaultState& s) {
                return app::renew_vault_code(*l.session, s, code.reveal());
            },
            [this, code = *code](const VaultResult& r) {
                if (r && r->status == app::VaultStatus::on) {
                    vault_code_ = code;
                    publishVault();
                } else if (r) {
                    publishVault();  // nic nie zmieniono: najpierw wybór klucza albo kod innej paczki
                } else {
                    // Odpowiedź mogła zginąć już po zmianie, więc nie wiadomo, który kod działa.
                    vault_code_ = code;
                    publishVault(QStringLiteral(
                                     "Serwer nie potwierdził nowego kodu. Zapisz go i zachowaj poprzedni, a "
                                     "po połączeniu ustaw kod jeszcze raz."),
                                 true);
                }
            })) {
        publishVault();
    }
}

void ClientCore::hideVaultCode() {
    vault_code_ = storage::SecretValue("");
    publishVault();
}

void ClientCore::leaveVault() {
    if (vault_busy_) {
        vault_next_.emplace_back([this] { leaveVault(); });
        return;
    }
    if (!keys_ || !app::forget_vault(*keys_)) {
        publishVault(QStringLiteral("Nie da się zapisać zmiany na dysku tego komputera."), true);
        return;
    }
    vault_code_ = storage::SecretValue("");
    vault_conflicts_.clear();
    vault_choices_.clear();
    vault_status_.reset();
    publishVault();
    syncVault();  // co jest na serwerze
}

void ClientCore::deleteVault(const QString& password) {
    if (vaultDo(
            [password = utf8(password)](Link& l, const app::VaultState&) -> VaultResult {
                const auto r = app::delete_vault(*l.session, password);
                if (!r) {
                    return std::unexpected(r.error());
                }
                app::VaultSync out;
                out.status = *r;
                return out;
            },
            [this](const VaultResult& r) {
                if (!r) {
                    publishVault(describe(r.error()), true);
                } else if (r->status == app::VaultStatus::bad_password) {
                    publishVault(QStringLiteral("Złe hasło konta."), true);
                } else {
                    vault_code_ = storage::SecretValue("");
                    if (keys_ && app::has_vault(*keys_)) {
                        vault_status_ = app::VaultStatus::missing;  // lista usuniętych kluczy zostaje
                    }
                    publishVault(QStringLiteral("Klucze usunięte z serwera. Na komputerach zostały."));
                }
            })) {
        publishVault();
    }
}

void ClientCore::publishAchievements(const QString& message, bool failed) {
    const auto account = keys_ && keys_claimed_ ? app::ra_account(*keys_) : std::nullopt;
    QVariantList found;
    if (!account) {
        for (const app::RaFound& f : app::ra_found(client_root_->root / "emulators")) {
            const QString label = f.family == "duckstation" ? QStringLiteral("DuckStation")
                                  : f.family == "pcsx2"     ? QStringLiteral("PCSX2")
                                  : f.family == "dolphin"   ? QStringLiteral("Dolphin")
                                                            : QStringLiteral("RetroArch");
            found.append(QVariantMap{{QStringLiteral("family"), qs(f.family)},
                                     {QStringLiteral("label"), label},
                                     {QStringLiteral("user"), qs(f.account.user)}});
        }
    }
    emit achievementsLoaded({{QStringLiteral("user"), account ? qs(account->user) : QString()},
                             {QStringLiteral("found"), found},
                             {QStringLiteral("message"), message},
                             {QStringLiteral("failed"), failed}});
}

void ClientCore::raLogin(const QString& user, const QString& password) {
    if (!keys_) {
        publishAchievements(QStringLiteral("Nie da się otworzyć pliku kluczy na tym komputerze."), true);
        return;
    }
    if (const QString why = keysBlocked(); !why.isEmpty()) {
        publishAchievements(why, true);
        return;
    }
    const int turn = ++key_try_[kAccountTry];
    using Found = std::expected<app::RaAccount, app::KeyCheck>;
    const auto found = std::make_shared<Found>(std::unexpected(app::KeyCheck::unavailable));
    const auto work = [name = utf8(user), secret = storage::SecretValue(utf8(password)), found] {
        net::PublicHttpsOptions o;
        o.allowed_hosts = {std::string(app::kRaHost)};
        o.timeout = std::chrono::seconds(10);
        o.total_timeout = std::chrono::seconds(30);
        o.max_response_bytes = std::size_t{1} << 20U;
        o.max_redirects = 0;  // hasło nie idzie za przekierowaniem
        net::PublicHttpsClient http(std::move(o));
        *found =
            app::ra_check(name, secret.reveal(), [&](const net::PublicRequest& q) { return http.send(q); });
    };
    away(player_net_, work, [this, turn, found] {
        if (key_try_.value(kAccountTry) != turn || !keys_ || !keys_claimed_) {
            return;  // w tym czasie inne logowanie albo wylogowanie
        }
        raChecked(!*found                         ? found->error()
                  : app::ra_save(*keys_, **found) ? app::KeyCheck::saved
                                                  : app::KeyCheck::not_saved);
    });
}

void ClientCore::raChecked(app::KeyCheck r) {
    QString message;
    switch (r) {
        case app::KeyCheck::saved:
            break;
        case app::KeyCheck::malformed:
            message = QStringLiteral("Podaj nazwę gracza i hasło.");
            break;
        case app::KeyCheck::rejected:
            message = QStringLiteral("Zła nazwa gracza albo hasło.");
            break;
        case app::KeyCheck::unavailable:
            message = QStringLiteral("RetroAchievements nie odpowiada. Spróbuj później.");
            break;
        case app::KeyCheck::not_saved:
            message = QStringLiteral("Logowanie działa, ale nie da się go zapisać na dysku.");
            break;
    }
    publishAchievements(message, !message.isEmpty());
}

void ClientCore::raUse(const QString& family) {
    if (const QString why = keysBlocked(); !why.isEmpty()) {
        publishAchievements(why, true);
        return;
    }
    bool ok = false;
    ++key_try_[kAccountTry];
    for (const app::RaFound& f : app::ra_found(client_root_->root / "emulators")) {
        if (keys_ && f.family == utf8(family)) {
            ok = app::ra_save(*keys_, f.account);
        }
    }
    publishAchievements(ok ? QString() : QStringLiteral("Nie udało się przejąć konta z emulatora."), !ok);
}

void ClientCore::raLogout() {
    if (const QString why = keysBlocked(); !why.isEmpty()) {
        publishAchievements(why, true);
        return;
    }
    ++key_try_[kAccountTry];
    const bool ok = keys_ && app::ra_logout(*keys_);
    exclusive([this] {
        if (launcher_) {
            launcher_->recover();  // konto po nieudanym przywróceniu
        }
    });
    publishAchievements(ok ? QString() : QStringLiteral("Nie udało się wylogować."), !ok);
}

void ClientCore::removeArtKey(const QString& provider) {
    if (!keysMine(provider)) {
        return;
    }
    ++key_try_[provider];
    const auto id = api::parse<api::ArtProvider>(utf8(provider));
    const bool ok = id && keys_ && keys_->erase(app::art_key_name(*id));
    if (ok) {  // „usuń” obejmuje też odłożone pliki z innego komputera
        stopSeries();
        restartArt();
        std::error_code ec;
        for (int n = 1; n < 100; ++n) {
            std::filesystem::remove(client_root_->account_dir() / ("keys.bin.old" + std::to_string(n)), ec);
        }
    }
    publishArtSources(provider,
                      !ok ? QStringLiteral("Nie udało się usunąć klucza.")
                      : app::has_vault(*keys_) && vault_status_ != app::VaultStatus::missing
                          ? QStringLiteral("Klucz usunięty. Zniknie też z pozostałych Twoich komputerów.")
                          : QStringLiteral("Klucz usunięty z tego komputera."),
                      !ok);
    if (ok) {
        syncVault();
    }
}

void ClientCore::chooseArt(const QString& gameId, const QString& kind, bool animated, const QString& provider,
                           const QString& ref) {
    const auto k = api::parse<api::MediaKind>(utf8(kind));
    const auto p = api::parse<api::ArtProvider>(utf8(provider));
    if (!k || (!ref.isEmpty() && (!p || !app::art_url(*p, utf8(ref))))) {
        return;
    }
    if (!link_ || !online_) {
        emit jobFinished(false,
                         QStringLiteral("Bez połączenia z serwerem nie da się zapisać wyboru grafiki."));
        return;
    }
    const api::ArtChoice choice{utf8(gameId), *k,  animated, ref.isEmpty() ? std::nullopt : p,
                                utf8(ref),    true};
    const QString note =
        animated && !ref.isEmpty()
            ? QStringLiteral("Wybór zapisany. Animacja zagra w bibliotece, gdy się przygotuje.")
            : QString();
    ask(
        player_net_, [choice](Link& l) { return app::ArtSync::choose(*l.session, l.player_db, choice); },
        [this, note](const app::ClientResult<void>& r) {
            if (!r) {
                emit jobFinished(false, describe(r.error()));
                return;
            }
            art_chosen_ = true;
            backupArt();
            publishLibrary(true);
            restartArt(false);
            emit jobFinished(true, note);
        });
}

void ClientCore::rememberArt(const app::ArtSync::Matches& changed) {
    for (const auto& [key, match] : changed) {
        if (const auto r = app::ArtSync::remember(*db_, key.first, key.second, match); !r) {
            emit jobFinished(false, describe(r.error()));
            return;
        }
    }
    if (link_ && online_) {
        restartArt(false);
    }
}

namespace {

// Poza folderami, które mają własne sprawdzenie. Ta sama reguła dla wyboru gracza i wartości z serwera.
// Ustawienia czytane w QML przez `JSON.parse`: uszkodzony wpis zatrzymałby wybór serii albo menu Decka.
bool valid_json_setting(const std::string& k, const std::string& v) {
    const bool list = k == "library.hidden_series";  // przedrostek `*` = lista widocznych, nie ukrytych
    const std::string body = list && v.starts_with('*') ? v.substr(1) : v;
    if (body.empty()) {
        return true;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(body));
    return list ? doc.isArray() : doc.isObject();
}

bool valid_setting(const std::string& k, const std::string& v) {
    static const std::array<std::pair<const char*, std::array<std::string_view, 6>>, 15> kAllowed{{
        {"profile", {"desktop", "tv", "desktop"}},
        {"updates.check_interval", {"daily", "weekly", "daily"}},
        {"updates.apply_policy", {"ask", "auto", "ask"}},
        // shortcut: wybór rozmiaru logo tylko do oceny przez użytkownika (5c-21); po wyborze zostaje jeden
        // rozmiar.
        {"tv.logo_size", {"small", "medium", "large"}},
        {"look.animations", {"0", "1", "0"}},
        {"look.series_desktop", {"picture", "logo", "picture"}},
        {"look.series_tv", {"picture", "logo", "picture"}},
        {"look.scroll_speed", {"slow", "normal", "fast"}},
        {"look.touch_view", {"board", "tv", "board"}},  // tylko na tym urządzeniu
        {"library.show", {"all", "installed", "missing", "played", "unplayed"}},
        {"library.sort", {"title", "new", "old", "recent", "time", "size"}},
        {"achievements.hardcore", {"0", "1", "0"}},
        {"deck.enabled", {"0", "1", "0"}},
        {"deck.told", {"0", "1", "0"}},
        {"xenia.full_version", {"0", "1", "0"}},
    }};
    const auto number = [&v] { return QString::fromStdString(v).toDouble(); };
    return k == "library.hidden" || k == "library.hide" ||
           (k == "look.art_size" && v.size() <= 8 && number() >= 0.7 && number() <= 2.2) ||
           ((k == "pads.order" || k == "library.filters") && v.size() <= std::size_t{64} * 1024) ||
           (k == "library.series_order" && v.size() <= api::kMaxAccountSettingValue &&
            valid_json_setting(k, v)) ||
           ((k == "library.hidden_series" || k == "library.series_saved" || k == "deck.layout") &&
            v.size() <= std::size_t{1024} * 1024 && valid_json_setting(k, v)) ||
           std::ranges::any_of(kAllowed, [&](const auto& e) {
               return k == e.first && !v.empty() && std::ranges::find(e.second, v) != e.second.end();
           });
}

}  // namespace

void ClientCore::syncSettings() {
    if (!link_ || !online_ || link_->settings_asked.exchange(true)) {
        return;  // zmiany czekają w bazie
    }
    ask(
        back_net_,
        [](Link& l) {
            l.settings_asked = false;
            // Najpierw biblioteka: to ona wykrywa bazę z kopii i zapisuje wybory gracza, zanim serwer je
            // nadpisze (8-119). Po powrocie połączenia ustawienia wyprzedzałyby jej `hello`.
            if (auto library = l.sync.sync(); !library) {
                return app::ClientResult<bool>(std::unexpected(std::move(library.error())));
            }
            return app::sync_settings(*l.session, l.back_db, valid_setting);
        },
        [this](const app::ClientResult<bool>& changed) {
            if (!changed) {
                artFailed(changed.error().message);
            } else if (*changed) {
                publishSettings();
            }
        });
}

void ClientCore::setSetting(const QString& key, const QString& value) {
    const std::string k = utf8(key);
    if (k == kLanguagesKey || k == kRegionsKey) {
        setPreference(k, value);
        return;
    }
    std::string v = utf8(value);
    if (k == app::kRomsDirKey && v == "roms") {
        v = app::default_roms_dir();
    }
    const bool emulator = k == app::kRetroArchDirKey || k == app::kPs2DirKey;
    const bool folder = emulator || k == app::kGamesDirKey || k == app::kRomsDirKey;
    if (folder &&
        v != (k == app::kGamesDirKey ? "games"
                                     : app::default_roms_dir())) {  // domyślny leży w folderze programu
        const auto dir = infra::ClientRoot::check(common::path_of(v));
        if (!dir) {
            publishFolders(QStringLiteral("Tego folderu nie da się użyć: ") + qs(dir.error().message), true);
            return;
        }
        v = common::utf8_of(common::path_of(v).lexically_normal());
        std::ranges::replace(v, '\\', '/');
        while (v.ends_with('/')) {
            v.pop_back();
        }
    }
    if (k.starts_with(app::kGogSavesKey)) {  // folder zapisów gry GOG spoza spisu (6c-5)
        if (!app::gog_own_folder_ok(common::path_of(v), app::system_folders({}))) {
            emit jobFinished(
                false,
                QStringLiteral("Tego folderu nie da się użyć: wskaż folder z zapisami tej jednej gry."));
        } else if (db_ && app::save_setting(*db_, k, v)) {
            emit jobFinished(true,
                             QStringLiteral("Od następnej gry zapisy z tego folderu trafią na serwer."));
        }
        return;
    }
    if ((folder || valid_setting(k, v)) && db_ && app::save_setting(*db_, k, v)) {
        publishSettings();
        if (folder) {
            publishInstalled();
            publishFolders(emulator ? QStringLiteral("Zapisane.")
                                    : QStringLiteral("Zapisane. Nowe gry trafią tutaj. Dotychczasowe gry i "
                                                     "zapisy zostają tam, gdzie były."));
        }
        if (k == "deck.enabled" && !online_) {
            publishLibrary(true);  // Deck potrzebuje całej biblioteki
        }
        if (app::shared_setting(k)) {
            syncSettings();
        }
    } else if (updates_) {
        publishSettings();  // ekran pokazał już odrzuconą wartość
    }
}

void ClientCore::runScheduler(bool force) {
    if (!scheduler_) {
        emit updatesChecked(QStringLiteral("Brak połączenia z serwerem."));
        return;
    }
    if (force && playerJob()) {
        emit updatesChecked(QStringLiteral("Sprawdzę po zakończeniu bieżącego zadania."));
    }
    exclusive([this, force] {
        const auto run = std::make_shared<std::optional<decltype(scheduler_->run_if_due(0, force))>>();
        const auto work = [this, force, run] {
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count();
            app::InstallOptions o;
            o.pause = [this] { return yield_ || stopping_; };
            *run = scheduler_->run_if_due(now, force, o);
            if (**run && ***run) {
                // Nieudane usunięcie ponowi następne sprawdzenie.
                [[maybe_unused]] const auto pruned = job_.provisioner->prune((***run)->gone);
            }
        };
        const auto done = [this, run] {
            if (!**run) {
                emit updatesChecked(describe((*run)->error()));
                return;
            }
            if (!***run) {
                return;  // jeszcze nie pora
            }
            const auto& r = ****run;
            if (r.interrupted) {  // za zadaniem, któremu ustąpiła
                if (!stopping_) {
                    QTimer::singleShot(0, this, [this] { runScheduler(false); });
                }
                return;
            }
            QStringList waiting;
            for (const std::string& package : r.pending) {
                const auto game = cache_->find(package);
                waiting.push_back(game && *game ? qs((*game)->title) : qs(package));
            }
            QString s = r.applied.empty() && r.pending.empty()
                            ? QStringLiteral("Wszystko aktualne.")
                            : QStringLiteral("Zaktualizowano: %1.").arg(r.applied.size());
            if (!waiting.isEmpty()) {
                s += QStringLiteral(" Nowsza wersja czeka: %1. Wybierz „Zaktualizuj” na stronie gry.")
                         .arg(waiting.join(QStringLiteral(", ")));
            }
            if (!r.failed.empty()) {
                s +=
                    QStringLiteral(" Nie udało się: %1 (%2).").arg(r.failed.size()).arg(qs(r.errors.front()));
            }
            emit updatesChecked(s);
        };
        startJob({.work = work, .done = done, .background = true});
    });
}

void ClientCore::checkUpdatesNow() {
    checkProgram(true);
    runScheduler(true);
}

// Osobno od ustawień: pytanie o wolne miejsce może obudzić uśpiony dysk.
void ClientCore::publishFolders(const QString& message, bool failed) {
    if (!installer_) {
        return;
    }
    QVariantMap m{{QStringLiteral("message"), message}, {QStringLiteral("failed"), failed}};
    for (const auto& [key, fallback] : {std::pair<const char*, std::string>{app::kGamesDirKey, "games"},
                                        {app::kRomsDirKey, app::default_roms_dir()}}) {
        const std::string set = installer_->base_dir(key, fallback);
        const fs::path dir = app::under(client_root_->root, set).lexically_normal().make_preferred();
        const app::DiskPlace place = app::disk_place(dir);
        m.insert(QString::fromLatin1(key),
                 QVariantMap{{QStringLiteral("path"), qs(common::utf8_of(dir))},
                             {QStringLiteral("custom"), set != fallback},
                             {QStringLiteral("free"), place.free ? static_cast<double>(*place.free) : -1.0}});
    }
    if (const QStringList roots = storage_roots(); !roots.isEmpty()) {
        const fs::path storage = common::path_of(utf8(roots.front()));
        std::error_code ec;
        const bool asked = !installer_->base_dir(app::kFoldersAskedKey, "").empty();
        const fs::path retro = storage / "RetroArch";
        const auto own = [&](const char* key, const std::function<fs::path()>& found) {
            std::string set = installer_->base_dir(key, "");
            if (set.empty()) {
                if (const fs::path detected = found(); !detected.empty()) {
                    set = common::utf8_of(detected);
                    if (asked && db_) {
                        [[maybe_unused]] const auto ok = app::save_setting(*db_, key, set);
                    }
                }
            }
            m.insert(QString::fromLatin1(key), QVariantMap{{QStringLiteral("path"), qs(set)},
                                                           {QStringLiteral("custom"), false},
                                                           {QStringLiteral("free"), -1.0}});
        };
        own(app::kRetroArchDirKey, [&] { return fs::is_directory(retro, ec) ? retro : fs::path(); });
        own(app::kPs2DirKey, [&] {
            if (ps2_found_.empty() || !fs::is_directory(ps2_found_, ec)) {
                const auto roms = installer_->base_dir(app::kRomsDirKey, app::default_roms_dir());
                ps2_found_ =
                    app::find_ps2_dir(storage, app::under(client_root_->root, roms).lexically_normal());
            }
            return ps2_found_;
        });
        m.insert(QStringLiteral("asked"), asked);
        folders_shown_ = m;
    }
    emit foldersLoaded(m);
}

void ClientCore::confirmFolders() {
    if (!db_) {
        return;
    }
    bool saved = true;
    for (const char* key : {app::kRetroArchDirKey, app::kPs2DirKey}) {
        const std::string path =
            utf8(folders_shown_.value(QString::fromLatin1(key)).toMap()["path"].toString());
        saved = saved && (path.empty() || app::save_setting(*db_, key, path));
    }
    if (!saved || !app::save_setting(*db_, app::kFoldersAskedKey, "1")) {
        emit jobFinished(false, QStringLiteral("Nie udało się zapisać folderów. Spróbuj jeszcze raz."));
        return;
    }
    publishFolders();
}

void ClientCore::connectNow() {
    if (session_) {
        emit jobFinished(true, QStringLiteral("Łączę się z serwerem…"));
    }
    wake();
}

void ClientCore::wake() {
    // W tle i w uśpieniu system odcina sieć: tamte nieudane próby nie mogą opóźniać następnej.
    reconnect_ = reconnect_base_;
    next_connect_ = {};
    if (std::exchange(asleep_, false)) {
        stale_pump_ = pump_busy_;
        stale_media_ = media_busy_;
    }
    if (session_) {
        session_->recheck();
    }
    if (connected_ && online_ && catch_up_) {
        catchUp();
    } else {
        pumpEvents();
    }
    for (const auto slice : std::exchange(asleep_slices_, {})) {
        (this->*slice)();
    }
}

void ClientCore::sleep() {
    asleep_ = true;
}

void ClientCore::checkProgram(bool force) {
    if (!force && std::chrono::steady_clock::now() < program_check_) {
        return;
    }
    ask(
        back_net_, [root = root_](Link& l) { return app::ClientUpdater(*l.session, root).check(); },
        [this, force](app::ClientResult<std::optional<app::ClientRelease>> found) {
            if (!found) {
                common::diag::line("nowa wersja programu: " + found.error().message);
                if (force && found.error().code == app::ClientErrc::protocol) {
                    emit jobFinished(false, describe(found.error()));
                }
                return;  // następna próba za godzinę
            }
            program_check_ = std::chrono::steady_clock::now() + std::chrono::hours(24);
            release_ = std::move(*found);
            emit programUpdateFound(release_ ? qs(release_->version) : QString(),
                                    release_ ? static_cast<double>(release_->size) : 0.0);
        });
}

void ClientCore::installProgram(const QStringList& args) {
    if (!link_ || !release_) {
        return;
    }
    const QString title = QStringLiteral("Pobieranie nowej wersji programu");
    if (playerJob()) {
        emit jobFinished(true, QStringLiteral("W kolejce: %1. Zacznie się po bieżącym zadaniu.").arg(title));
    } else {
        cancel_ = false;
        emit jobProgress(title, 0, static_cast<double>(release_->size), QStringLiteral("bytes"));
    }
    exclusive([this, args, title, release = *release_, session = session_] {
        const auto r = std::make_shared<std::optional<app::ClientResult<void>>>();
        const auto work = [this, title, release, r, session] {
            app::ClientUpdater updater(*session, root_);
            *r = updater.download(
                release,
                [&](std::uint64_t done, std::uint64_t total) {
                    emit jobProgress(title, static_cast<double>(done), static_cast<double>(total),
                                     QStringLiteral("bytes"));
                },
                [this] { return cancel_ || stopping_; },
                [this] {
                    emit jobProgress(QStringLiteral("Przygotowanie nowej wersji programu"), 0, 0,
                                     QStringLiteral("bytes"));
                });
        };
        const auto done = [this, args, release, r] {
            if (!**r) {
                const auto& error = (*r)->error();
                if (error.code == app::ClientErrc::version_gone) {
                    checkProgram(true);
                }
                emit jobFinished(false, describe(error));
                return;
            }
            if (stopping_) {
                return;
            }
            std::vector<std::wstring> client_args;
            for (const QString& a : args) {
                client_args.push_back(a.toStdWString());
            }
            if (const auto started =
                    update::begin_update(update::client_at(root_), release.version, client_args);
                !started) {
                emit jobFinished(false, QStringLiteral("Podmiana programu: ") + qs(started.error()));
                return;
            }
            emit jobFinished(true, QStringLiteral("Uruchamiam nową wersję programu…"));
            emit restartRequested();
        };
        startJob({.work = work, .done = done});
    });
}

void ClientCore::pollPending() {
    if (playing_ || !link_ || !admin_ || poll_busy_ || session_->offline()) {
        return;
    }
    poll_busy_ = true;
    ask(
        back_net_, [](Link& l) { return app::DeviceApprovals(*l.session).list(); },
        [this](const app::ClientResult<std::optional<std::vector<api::EnrollRequestInfo>>>& list) {
            poll_busy_ = false;
            if (!list) {
                return;  // serwer niedostępny: następna próba za 30 s
            }
            if (!*list) {
                admin_ = false;  // 403: nie admin albo strefa publiczna
                emit adminKnown(false);
                pending_->stop();
                return;
            }
            emit adminKnown(true);
            QVariantList out;
            for (const api::EnrollRequestInfo& r : **list) {
                QVariantMap m;
                m.insert(QStringLiteral("id"), QVariant::fromValue<qint64>(r.id));
                m.insert(QStringLiteral("login"), qs(r.login));
                m.insert(QStringLiteral("deviceName"), qs(r.device_name));
                out.push_back(m);
            }
            emit pendingDevices(out);
        });
}

void ClientCore::decideDevice(qint64 requestId, bool allow) {
    ask(
        player_net_,
        [requestId, allow](Link& l) { return app::DeviceApprovals(*l.session).decide(requestId, allow); },
        [this](const app::ClientResult<void>& r) {
            if (!r) {
                emit jobFinished(false, describe(r.error()));
            }
            pollPending();
        });
}

void ClientCore::findDescription(const QString& gameId, const QString& query) {
    ask(
        player_net_,
        [game = utf8(gameId), query = utf8(query.simplified().left(256))](Link& l) {
            return app::DeviceApprovals(*l.session).find_description(game, query);
        },
        [this, gameId, query](const app::ClientResult<api::DescriptionCandidates>& found) {
            QVariantMap out{{QStringLiteral("query"), query}};
            if (!found) {
                out.insert(QStringLiteral("error"), describe(found.error()));
                emit descriptionFound(gameId, out);
                return;
            }
            QVariantList items;
            for (const api::DescriptionCandidate& c : found->items) {
                items.push_back(QVariantMap{{QStringLiteral("id"), QVariant::fromValue<qint64>(c.id)},
                                            {QStringLiteral("title"), qs(c.title)},
                                            {QStringLiteral("year"), c.year.value_or(0)}});
            }
            out.insert(QStringLiteral("title"), qs(found->title));
            out.insert(QStringLiteral("manual"), found->manual);
            out.insert(QStringLiteral("items"), items);
            emit descriptionFound(gameId, out);
        });
}

void ClientCore::setDescription(const QString& gameId, const QString& title, qint64 id) {
    api::DescriptionMatch match{utf8(title.simplified().left(256)), std::nullopt};
    if (id > 0) {
        match.id = id;
    }
    ask(
        player_net_,
        [game = utf8(gameId), match = std::move(match)](Link& l) {
            return app::DeviceApprovals(*l.session).set_description(game, match);
        },
        [this, gameId](const app::ClientResult<void>& r) {
            if (!r) {
                emit jobFinished(false, describe(r.error()));
            } else if (shown_game_ == gameId) {
                openGame(gameId);
            }
        });
}

void ClientCore::findReleases(const QString& gameId, const QString& query) {
    const std::string id = utf8(gameId);
    const auto game = cache_->find(id);
    const auto releases = cache_->releases_of(id);
    const auto titles = cache_->release_titles();
    const auto library = cache_->all();
    if (!game || !*game || !releases || !titles || !library) {
        // Gra zniknęła po synchronizacji.
        emit releasesFound(gameId, {{QStringLiteral("query"), query},
                                    {QStringLiteral("releases"), QVariantList{}},
                                    {QStringLiteral("items"), QVariantList{}}});
        return;
    }
    const auto system_of = [](std::string_view key) {
        return key.substr(0, key.find(':', key.find(':') + 1)).substr(key.find(':') + 1);
    };
    const auto row = [&](const std::string& key, const std::string& title) {
        const std::string_view system = system_of(key);
        const QString name = qs(title);
        return QVariantMap{
            {QStringLiteral("id"), qs(key)},
            {QStringLiteral("title"),
             system == system_of(id) ? name
                                     : name + QStringLiteral(" · ") + qs(std::string(system)).toUpper()}};
    };
    QVariantList own{row(id, (*game)->title)};
    for (const api::GameRelease& r : *releases) {
        own.push_back(row(r.id, r.title));
    }
    constexpr qsizetype kMaxFound = 50;
    const QStringList words = query.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QVariantList found;
    for (const api::LibraryItem& other : *library) {
        if (words.isEmpty() || found.size() == kMaxFound) {
            break;
        }
        const auto arcade = [](const std::optional<std::string>& s) { return s == "mame" || s == "fbneo"; };
        if (other.id == id || (other.system_id != (*game)->system_id &&
                               !(arcade(other.system_id) && arcade((*game)->system_id)))) {
            continue;
        }
        QString text = qs(other.title);
        if (const auto more = titles->find(other.id); more != titles->end()) {
            text += QLatin1Char('\n') + qs(more->second);
        }
        if (std::ranges::all_of(words,
                                [&](const QString& w) { return text.contains(w, Qt::CaseInsensitive); })) {
            found.push_back(row(other.id, other.title));
        }
    }
    emit releasesFound(gameId, {{QStringLiteral("query"), query},
                                {QStringLiteral("releases"), own},
                                {QStringLiteral("items"), found}});
}

void ClientCore::setRelease(const QString& releaseId, const QString& mode, const QString& target) {
    api::ReleaseFix fix{mode == QStringLiteral("auto"), std::nullopt};
    if (mode == QStringLiteral("join")) {
        fix.main = utf8(target);
    }
    ask(
        player_net_,
        [release = utf8(releaseId), fix = std::move(fix)](Link& l) {
            return app::DeviceApprovals(*l.session).set_release(release, fix);
        },
        [this](const app::ClientResult<void>& r) {
            if (!r) {
                emit jobFinished(false, describe(r.error()));
                return;
            }
            startLibrarySync();
            if (!shown_game_.isEmpty()) {
                openGame(shown_game_);
            }
        });
}

void ClientCore::publishLibrary(bool force) {
    const auto rev = cache_->rev();
    if (!rev || (!force && published_rev_ && *rev == published_rev_)) {
        return;
    }
    auto items = cache_->all(!online_);  // bez serwera tylko to, w co da się zagrać
    if (!items) {
        return;
    }
    // Okładka tylko z lokalnej kopii (wybór konta wygrywa z `cover_sha256` serwera); brak pliku = tytuł.
    const auto covers = pictures(api::MediaKind::cover);
    for (api::LibraryItem& item : *items) {
        item.cover_sha256.reset();
        if (const auto it = covers.find(item.id); it != covers.end()) {
            item.cover_sha256 = it->second;
        }
    }
    auto art = std::make_shared<LibraryArt>();
    art->hero = pictures(api::MediaKind::hero);
    art->logo = pictures(api::MediaKind::logo);
    if (auto own = app::ArtSync::own(*db_)) {
        art->own = std::move(*own);
    }
    emit artLoaded(art);
    queueLogos(*items);
    const bool changed = published_rev_ != *rev;
    if (!force || !published_rev_) {  // nową listę zapamiętuje dopiero `pumped`: dociąga opisy i grafiki
        published_rev_ = *rev;
    }
    if (changed || !force) {
        publishInstalled();
    }
    if (const auto titles = cache_->release_titles()) {
        QHash<QString, QString> other;
        for (const auto& [id, names] : *titles) {
            other.insert(qs(id), qs(names));
        }
        emit releaseTitlesLoaded(other);
    }
    LibraryItems whole;  // Deck ustala z niej serie zainstalowanych gier
    if (const auto deck = updates_->setting("deck.enabled"); !online_ && deck && *deck == "1") {
        if (auto every = cache_->all(false)) {
            whole = std::make_shared<const std::vector<api::LibraryItem>>(std::move(*every));
        }
    }
    emit libraryLoaded(std::make_shared<const std::vector<api::LibraryItem>>(std::move(*items)), whole);
    if (changed && !force && !verifying_account_) {
        syncMedia();
        syncArt();
    }
}

void ClientCore::queueLogos(const std::vector<api::LibraryItem>& items) {
    std::set<std::string> keys;
    for (const api::LibraryItem& g : items) {
        keys.insert(g.system_id ? "sys:" + *g.system_id : "src:" + std::string(api::to_string(g.source)));
    }
    logo_queue_.clear();
    bool own_new = false;
    for (const std::string& key : keys) {
        if (const auto own = app::own_logo(key, client_root_->data() / "logos")) {
            const QString now = QString::fromStdWString(own->wstring());
            own_new = own_new || logos_.value(qs(key)) != now;
            logos_.insert(qs(key), now);
            continue;
        }
        const app::SystemLogo* logo = app::find_system_logo(key);
        if (logo != nullptr && !logos_.contains(qs(key))) {
            logo_queue_.push_back(logo);
        }
    }
    if (!logo_busy_ && !logo_queue_.empty()) {
        QTimer::singleShot(0, this, &ClientCore::logoSlice);
    }
    if (own_new) {
        emit logosLoaded(logos_);
    }
}

void ClientCore::logoSlice() {
    if (logo_busy_ || resting(&ClientCore::logoSlice) || logo_queue_.empty()) {
        return;
    }
    logo_busy_ = true;
    struct Got {
        bool ok = false;
        bool offline = false;
    };
    const auto got = std::make_shared<Got>();
    const app::SystemLogo* logo = logo_queue_.back();
    const auto work = [this, logo, got] {
        if (!logo_http_) {
            net::PublicHttpsOptions o;
            o.allowed_hosts = {std::string(app::kSystemLogoHost)};
            o.timeout = std::chrono::seconds(10);
            o.total_timeout = std::chrono::seconds(30);
            o.max_response_bytes = std::size_t{1} << 20U;
            o.keep_alive = true;
            logo_http_ = std::make_unique<net::PublicHttpsClient>(std::move(o));
        }
        got->ok = app::fetch_system_logo(*logo, client_root_->data() / "images",
                                         [&](const std::string& url) -> std::optional<std::string> {
                                             net::PublicRequest request;
                                             request.url = url;
                                             auto res = logo_http_->send(request);
                                             got->offline = !res;
                                             if (!res || res->result_int() != 200) {
                                                 return std::nullopt;
                                             }
                                             return std::move(res->body());
                                         });
    };
    away(back_net_, work, [this, logo, got] {
        logo_busy_ = false;
        if (got->ok) {
            const QString tint = logo->tint.empty() ? QString() : u'/' + qs(std::string(logo->tint));
            logos_.insert(qs(std::string(logo->key)), qs(std::string(logo->sha256)) + tint);
        } else if (!got->offline) {  // jeden zły plik nie zatrzymuje pozostałych
            artFailed("logo " + std::string(logo->key) + ": brak pliku albo inna zawartość");
        }
        if (got->ok || !got->offline) {
            std::erase(logo_queue_, logo);  // lista mogła się w tym czasie zmienić
        } else {
            logo_queue_.clear();  // bez internetu nie próbujemy kolejnych: widać nazwy platform
        }
        if (logo_queue_.empty()) {
            emit logosLoaded(logos_);
            return;
        }
        logoSlice();
    });
}

void ClientCore::publishSeriesArt() {
    QHash<QString, QString> out;
    for (const api::SeriesArtItem& i : series_art_->items()) {
        if (const QString key = title_words(i.name); !out.contains(key) && series_art_->present(i)) {
            out.insert(key, qs(app::SeriesArt::file(i)));
        }
    }
    emit seriesArtLoaded(out);
}

// Tylko serie z biblioteki gracza, nie cała paczka serwera.
void ClientCore::syncSeriesArt() {
    if (!link_ || !online_ || series_art_total_ > 0) {
        return;
    }
    ask(
        back_net_, [](Link& l) { return l.series_art.refresh(*l.session); },
        [this](const app::ClientResult<void>& r) {
            if (!r) {
                artFailed(r.error().message);
            } else if (series_art_total_ == 0) {
                queueSeriesArt();
            }
        });
}

void ClientCore::queueSeriesArt() {
    // Lista zapisana przez wątek sieci.
    series_art_ = std::make_unique<app::SeriesArt>(client_root_->data() / "images",
                                                   client_root_->data() / "series-art.json");
    QSet<QString> wanted;
    if (const auto known = app::load_series(*db_)) {
        for (const api::GameSeries& s : *known) {
            for (const std::string& name : s.series.value_or(std::vector<std::string>{})) {
                wanted.insert(title_words(name));
            }
            for (const std::string& name : s.groups) {
                wanted.insert(title_words(name));
            }
        }
    }
    series_art_queue_.clear();
    for (const api::SeriesArtItem& i : series_art_->items()) {
        if (wanted.remove(title_words(i.name)) && !series_art_->present(i)) {
            series_art_queue_.push_back(i);
        }
    }
    publishSeriesArt();
    series_art_total_ = series_art_queue_.size();
    if (series_art_total_ > 0) {
        QTimer::singleShot(0, this, &ClientCore::seriesArtSlice);
    }
}

void ClientCore::seriesArtSlice() {
    if (resting(&ClientCore::seriesArtSlice)) {
        return;
    }
    if (series_art_total_ == 0 || series_art_busy_) {
        return;
    }
    if (media_running_ || runtime_running_) {
        QTimer::singleShot(std::chrono::seconds(5), this, &ClientCore::seriesArtSlice);
        return;
    }
    if (!link_ || !online_ || series_art_queue_.empty()) {
        seriesArtStep(std::unexpected(app::ClientError{}));
        return;
    }
    const fs::path exe = fs::path(QCoreApplication::applicationDirPath().toStdWString()) / "es-imgdec.exe";
    series_art_busy_ = true;
    ask(
        back_net_,
        [item = series_art_queue_.back(), exe](Link& l) {
            return l.series_art.fetch(
                *l.session, item, [&exe](std::span<const std::uint8_t> b, const imgdec::DecodeRequest& r) {
                    return imgdec::ImageDecoder(exe).decode(b, r);
                });
        },
        [this](const app::ClientResult<app::SeriesArt::Got>& got) { seriesArtStep(got); });
}

void ClientCore::seriesArtStep(const app::ClientResult<app::SeriesArt::Got>& got) {
    series_art_busy_ = false;
    if (got && *got == app::SeriesArt::Got::limited) {
        QTimer::singleShot(std::chrono::seconds(5), this, &ClientCore::seriesArtSlice);
        return;
    }
    if (got) {
        if (*got == app::SeriesArt::Got::skipped) {
            artFailed("ilustracja serii " + series_art_queue_.back().name + ": brak pliku albo to nie obraz");
        }
        series_art_queue_.pop_back();
    }
    if (!got && online_) {
        artFailed(got.error().message);
    }
    const bool over = !got || series_art_queue_.empty();  // błąd: następna próba za godzinę
    if (over || series_art_queue_.size() % 25 == 0) {
        publishSeriesArt();
    }
    if (!over) {
        showArtProgress();
        QTimer::singleShot(0, this, &ClientCore::seriesArtSlice);
        return;
    }
    series_art_total_ = 0;
    if (art_ || series_) {
        showArtProgress();
    } else {
        emit jobFinished(true, {});
    }
}

void ClientCore::publishInstalled() {
    found_.clear();
    QStringList ids;
    if (auto items = cache_->all(true)) {
        for (const api::LibraryItem& g : *items) {
            ids.append(qs(g.id));
        }
    }
    if (installer_) {
        const std::set<std::string> dirs{"games", installer_->base_dir(app::kGamesDirKey, "games")};
        for (const std::string& dir : dirs) {
            for (app::FoundGame& g : app::find_games(client_root_->root, dir)) {
                const std::string id = "gog:" + g.product_id;
                const auto state = installer_->state_of(id);
                const auto known = cache_->find(id);
                if (state && !*state && known && *known && found_.emplace(id, std::move(g)).second) {
                    ids.append(qs(id));
                }
            }
        }
    }
    emit installedLoaded(ids);
    if (db_) {
        if (const auto waiting = infra::PackageStore(*db_).unfinished()) {
            emit unfinishedLoaded(strings_of(*waiting));
        }
    }
    if (db_) {
        if (const auto played = infra::PlayLog(*db_).played()) {
            QVariantMap m;
            for (const auto& [id, p] : *played) {
                m.insert(qs(id), QVariantList{static_cast<qint64>(p.last), static_cast<qint64>(p.time)});
            }
            emit playedLoaded(m);
        }
    }
}

void ClientCore::syncMedia() {
    if (!link_ || media_running_) {
        return;
    }
    media_running_ = true;
    media_queue_.clear();
    media_pos_ = media_done_ = media_reported_ = media_downloaded_ = 0;
    media_rounds_ = 0;
    planMedia(true);
}

void ClientCore::planMedia(bool first) {
    struct Plan {
        bool forgot = false;
        app::ClientResult<std::vector<api::MediaPlanItem>> items;
    };
    media_busy_ = true;
    ask(
        back_net_,
        // Po zmianie urządzenia albo utracie indeksu ponownie zgłaszamy istniejące pliki bez pobierania.
        [again = !media_resynced_](Link& l) {
            if (again) {
                if (auto reset = l.media.reconcile(); !reset) {
                    return Plan{false, std::unexpected(reset.error())};
                }
            }
            auto items = l.media.plan();
            if (items && items->empty()) {
                if (auto saved = l.media.remember_report(); !saved) {
                    return Plan{false, std::unexpected(saved.error())};
                }
            }
            return Plan{again, std::move(items)};
        },
        [this, first](Plan plan) {
            media_busy_ = false;
            if (plan.items) {
                stale_media_ = false;  // następne porcje zaczynają się już po powrocie na ekran
            }
            media_resynced_ = media_resynced_ || plan.forgot;
            if (!plan.items) {
                mediaOver(false, describe(plan.items.error()));
                return;
            }
            if (plan.items->empty()) {
                mediaOver(true, {}, first);
                return;
            }
            media_queue_ = std::move(*plan.items);
            media_pos_ = 0;
            media_reported_ = 0;
            if (first) {
                emit jobProgress(QStringLiteral("Pobieranie grafik"), 0,
                                 static_cast<double>(media_queue_.size()), QStringLiteral("items"), true);
            }
            mediaSlice();
        });
}

void ClientCore::backupArt() {
    if (!link_ || verifying_account_ || session_->login().empty()) {
        return;
    }
    ask(
        back_net_,
        [folder = client_root_->account_dir()](Link& l) {
            return infra::backup_art(l.back_db, folder, l.session->identity().server_id,
                                     std::to_string(l.session->user_id()));
        },
        [](const db::DbResult<void>& result) {
            if (!result) {
                remember_problem(QStringLiteral("Kopia powiązań grafik"), qs(result.error().message));
            }
        });
}

void ClientCore::mediaOver(bool ok, const QString& message, bool quiet) {
    media_running_ = false;
    media_queue_.clear();
    if (!quiet) {
        emit jobFinished(ok, message);
    }
    if (std::exchange(media_changed_, false)) {
        publishLibrary(true);
        backupArt();
    }
    startRuntime();
}

void ClientCore::mediaSlice() {
    if (resting(&ClientCore::mediaSlice)) {
        return;
    }
    // Między porcjami wchodzi pozostała praca tego wątku.
    constexpr std::size_t kSlice = 25;
    if (!media_running_ || media_busy_ || media_queue_.empty()) {
        return;
    }
    const std::size_t n = std::min(kSlice, media_queue_.size() - media_pos_);
    const auto from = media_queue_.begin() + static_cast<std::ptrdiff_t>(media_pos_);
    media_busy_ = true;
    ask(
        back_net_,
        [items = std::vector(from, from + static_cast<std::ptrdiff_t>(n))](Link& l) {
            return l.media.fetch(items);
        },
        [this](const app::ClientResult<app::MediaSync::Batch>& batch) { mediaStep(batch); });
}

void ClientCore::mediaStep(const app::ClientResult<app::MediaSync::Batch>& batch) {
    constexpr int kMaxRounds = 100;
    media_busy_ = false;
    const bool stale = std::exchange(stale_media_, false) || asleep_;
    if (!batch) {
        media_changed_ = true;  // błąd raportu mógł nastąpić już po zatwierdzeniu powiązań
        catch_up_ = catch_up_ || batch.error().code == app::ClientErrc::network;
        const bool cut = stale && batch.error().code == app::ClientErrc::network;
        mediaOver(false, describe(batch.error()), cut);
        if (cut && !asleep_ && online_ && connected_) {
            syncMedia();  // sieć wróciła wcześniej niż błąd z czasu uśpienia
        }
        return;
    }
    media_pos_ += batch->done;
    media_done_ += batch->done;
    media_reported_ += batch->reported;
    media_downloaded_ += batch->downloaded;
    media_changed_ = media_changed_ || batch->changed != 0 || batch->downloaded != 0;
    const std::size_t total = media_done_ + (media_queue_.size() - media_pos_);
    emit jobProgress(QStringLiteral("Pobieranie grafik"), static_cast<double>(media_done_),
                     static_cast<double>(total), QStringLiteral("items"), true);
    const auto now = std::chrono::steady_clock::now();
    if (media_changed_ && now >= media_refresh_ && media_pos_ < media_queue_.size()) {
        media_changed_ = false;
        media_refresh_ = now + std::chrono::seconds(30);
        publishLibrary(true);  // pobrane okładki widać od razu, nie dopiero po całości
    }
    if (batch->limited) {
        QTimer::singleShot(std::chrono::seconds(5), this, &ClientCore::mediaSlice);
        return;
    }
    if (media_pos_ < media_queue_.size()) {
        QTimer::singleShot(0, this, &ClientCore::mediaSlice);
        return;
    }
    // Koniec planu: następny plan (powyżej limitu), chyba że runda nic nie zgłosiła (pozostałe niedostępne).
    if (media_reported_ == 0 || ++media_rounds_ >= kMaxRounds) {
        mediaOver(true, {});
        return;
    }
    planMedia(false);
}

// Grafika sklepu, chyba że gracz wybrał inną albo dostawca ma pierwszeństwo; bez niej grafika od dostawcy.
std::map<std::string, std::string> ClientCore::pictures(api::MediaKind kind) {
    const auto role = kind == api::MediaKind::hero ? "background" : api::to_string(kind);
    auto out = app::MediaSync::images(*db_, client_root_->data() / "images", role)
                   .value_or(std::map<std::string, std::string>{});
    if (const auto art = app::ArtSync::pictures(*db_, kind)) {
        for (const auto& [target, picture] : *art) {
            if (picture.manual || !out.contains(target) || app::replaces_store(target, kind)) {
                out.insert_or_assign(target, picture.sha256);
            }
        }
    }
    return out;
}

// Trwająca praca trzyma kopię kluczy, a przerwa po limicie dotyczyła poprzedniego klucza.
void ClientCore::restartArt(bool new_key) {
    if (new_key) {
        ++art_keys_;
        art_pauses_.clear();
    }
    stopArt();
    art_timer_->stop();
    syncArt();
}

void ClientCore::artFailed(const std::string& message) {
    std::ofstream(client_root_->data() / "logs" / "grafiki.log", std::ios::app)
        << QDateTime::currentDateTime().toString(Qt::ISODate).toStdString() << ' ' << message << '\n';
}

void ClientCore::publishGroups() {
    auto series = app::load_series(*db_);
    auto collections = app::load_collections(*db_);
    if (series && collections) {
        emit groupsLoaded(std::make_shared<const LibraryGroups>(
            LibraryGroups{std::move(*series), std::move(*collections)}));
    }
}

void ClientCore::syncCollections() {
    if (!link_ || !online_ || link_->collections_asked.exchange(true)) {
        return;  // zmiany czekają w bazie
    }
    ask(
        back_net_,
        [](Link& l) {
            l.collections_asked = false;
            return app::sync_collections(*l.session, l.back_db);
        },
        [this](const app::ClientResult<bool>& changed) {
            if (!changed) {
                artFailed(changed.error().message);
            } else if (*changed) {
                publishGroups();
            }
        });
}

void ClientCore::setCollection(const QString& gameId, const QString& name, bool member) {
    const auto known = app::load_collections(*db_);
    if (!known) {
        emit jobFinished(false, describe(known.error()));
        return;
    }
    // Ta sama nazwa inną wielkością liter to ta sama kolekcja: dopisanie używa znanej pisowni, usunięcie
    // obejmuje wszystkie.
    std::string spelling = utf8(name.simplified());
    std::set<std::string> gone;
    for (const api::CollectionEntry& c : *known) {
        if (qs(c.name).toCaseFolded() == name.simplified().toCaseFolded()) {
            spelling = c.name;
            if (c.game == utf8(gameId)) {
                gone.insert(c.name);
            }
        }
    }
    if (member) {
        gone = {spelling};
    }
    for (const std::string& n : gone) {
        if (const auto r = app::set_collection(*db_, {n, utf8(gameId), member}); !r) {
            emit jobFinished(false,
                             QStringLiteral("Nie da się zapisać kolekcji: %1").arg(describe(r.error())));
            return;
        }
    }
    publishGroups();
    syncCollections();
}

void ClientCore::setSeries(const QString& gameId, const QString& mode, const QString& name) {
    std::optional<std::vector<std::string>> series;
    if (mode == QStringLiteral("own")) {
        series = {utf8(name.simplified())};
        if (!api::valid_collection_name(series->front())) {
            return;
        }
    } else if (mode == QStringLiteral("none")) {
        series.emplace();
    }
    if (const auto r = app::set_series(*db_, utf8(gameId), series); !r) {
        emit jobFinished(false, describe(r.error()));
        return;
    }
    publishGroups();
    series_due_ = true;  // rozpoznawanie w toku wyśle poprawkę przy najbliższym zapisie
    syncArt();
}

void ClientCore::findSeries() {
    if (!link_ || !online_) {
        emit jobFinished(false, QStringLiteral("Serie podaje serwer, a teraz nie ma z nim połączenia."));
        return;
    }
    series_forget_ = true;
    emit jobFinished(true, QStringLiteral("Szukam serii jeszcze raz."));
    stopSeries();
    series_due_ = true;  // trwająca runda grafik zacznie serie sama
    syncArt();
}

void ClientCore::syncArt() {
    // Runda, w której został tylko serwis dodatkowy albo proszący o przerwę, nie może godzinami zasłaniać
    // nowych gier przed pozostałymi: zrobione jest zapisane, a przerwę nowa runda zna.
    if (link_ && art_ && (art_step_.wait.count() > 0 || art_step_.extras)) {
        stopArt();
        art_timer_->stop();
    }
    if (link_ && !art_timer_->isActive()) {
        series_due_ = art_due_ = true;
        art_over_ = false;
        if (!art_busy_) {
            art_timer_->start(0);
        }
    }
}

void ClientCore::stopSeries() {
    if (series_) {
        series_->stop();
        series_.reset();
    }
}

void ClientCore::artSlice() {
    if (resting(&ClientCore::artSlice)) {
        return;
    }
    if (!link_ || !online_) {
        stopSeries();
        stopArt();
        return;
    }
    // Serie i kolekcje idą obok grafik z serwera: na nowym urządzeniu tych bywa na kilkanaście minut.
    const bool files = media_running_ || runtime_running_;
    if (files && !series_ && !series_due_) {  // samo pytanie serwera o listę trwa krótko
        art_timer_->start(media_queue_.empty() && runtime_queue_.empty() ? std::chrono::milliseconds(200)
                                                                         : std::chrono::seconds(5));
        return;
    }
    if (art_busy_) {
        return;
    }
    art_due_ = files;  // grafiki od dostawców dopiero po plikach z serwera
    const storage::SecretStore* keys = keys_ ? &*keys_ : nullptr;
    if (!series_ && std::exchange(series_due_, false)) {
        series_ = std::make_shared<SeriesRun>(*link_->session, link_->back_db, series_forget_);
        series_step_ = {};
        syncCollections();
    }
    if (!files && !art_ && !art_over_) {
        art_ = std::make_shared<ArtRun>(
            *link_->session, link_->back_db, keys, client_root_->data(),
            fs::path(QCoreApplication::applicationDirPath().toStdWString()) / "es-imgdec.exe", art_pauses_);
        art_step_ = {};
        art_resume_ = {};  // przerwy serwisów zna sama runda
    }
    // Przerwa dostawcy grafik nie zatrzymuje serii.
    const auto left = art_resume_ - std::chrono::steady_clock::now();
    const auto art = files || left.count() > 0 ? nullptr : art_;
    if (!series_ && !art) {
        if (art_) {
            art_timer_->start(std::chrono::ceil<std::chrono::milliseconds>(left));
        } else {
            art_chosen_ = false;
        }
        return;
    }
    art_busy_ = true;
    using Steps = std::pair<std::optional<SeriesRun::Step>, std::optional<ArtRun::Step>>;
    ask(
        back_net_,
        [series = series_, art](Link& /*l*/) {
            Steps out;
            if (series) {
                out.first = series->step();
            }
            if (art) {
                out.second = art->step();
            }
            return out;
        },
        [this, series = series_, art, keys = art_keys_](const Steps& steps) {
            art_busy_ = false;
            if (art && art != art_ && keys == art_keys_) {
                app::ArtSync::keep_later(art_pauses_, steps.second->pauses);  // zna je następna runda
            }
            // Runda zatrzymana w czasie kroku (nowy klucz, wybór gracza): jej wynik już się nie liczy.
            if (series && series == series_) {
                seriesStep(*steps.first);
            }
            if (art && art == art_) {
                artStep(*steps.second);
            } else if (series_ || art_) {
                art_timer_->start(std::chrono::milliseconds(500));
            }
            if (art_due_ && !art_timer_->isActive()) {
                art_timer_->start(0);
            }
        });
}

void ClientCore::seriesStep(const SeriesRun::Step& s) {
    series_forget_ = false;
    for (const std::string& e : s.errors) {
        artFailed(e);
    }
    if (s.groups) {
        publishGroups();
    }
    series_step_ = s;
    const bool shown = art_ || media_running_ || runtime_running_;  // postęp pokazuje tamta praca
    if (s.over) {
        series_.reset();
        if (s.waiting && s.errors.empty()) {
            steam_timer_->start(std::chrono::minutes(1));
        }
        if (!shown && !s.nothing) {
            emit jobFinished(true, {});
        }
    } else if (!shown) {
        showArtProgress();
    }
}

void ClientCore::artStep(const ArtRun::Step& s) {
    const bool series = series_ != nullptr;
    if (!s.error.empty()) {
        artFailed(s.error);
    }
    if (s.rejected) {
        publishArtSources(qs(std::string(api::to_string(*s.rejected))),
                          QStringLiteral("Serwis nie przyjmuje już tego klucza. Wpisz nowy."), true);
    }
    art_step_ = s;
    art_pauses_ = s.pauses;
    art_resume_ = std::chrono::steady_clock::now() + s.wait;
    if (s.over && s.error.empty()) {
        backupArt();
    }
    art_changed_ = art_changed_ || s.changed;
    const auto now = std::chrono::steady_clock::now();
    if ((art_changed_ && (s.over || s.nothing || s.wait.count() > 0 || now >= art_refresh_)) ||
        (art_chosen_ && s.settled)) {
        art_changed_ = art_chosen_ = false;
        art_refresh_ = now + std::chrono::seconds(30);
        publishLibrary(true);
    }
    if (s.nothing) {
        stopArt();
        art_over_ = series;
        art_chosen_ = false;
        if (series) {
            art_timer_->start(std::chrono::milliseconds(500));
        }
        return;
    }
    if (s.over) {
        stopArt();
        emit jobFinished(true, {});  // błąd sieci: następna próba za godzinę
        art_chosen_ = false;
        art_over_ = series;
        if (series) {
            art_timer_->start(0);
        }
        return;
    }
    if (series) {
        showArtProgress();
        art_timer_->start(0);
        return;
    }
    if (s.wait.count() > 0) {
        emit jobFinished(true, {});  // limit dostawcy: pasek znika do wznowienia
    } else {
        showArtProgress();
    }
    art_timer_->start(s.wait);
}

// Jeden licznik na obie prace: tytuł zmieniany w trakcie zerowałby szacowany czas.
void ClientCore::showArtProgress() {
    if (series_art_total_ > 0) {
        emit jobProgress(QStringLiteral("Pobieranie ilustracji serii"),
                         static_cast<double>(series_art_total_ - series_art_queue_.size()),
                         static_cast<double>(series_art_total_), QStringLiteral("items"), true);
        return;
    }
    const std::size_t done = (art_ ? art_step_.position : 0) + (series_ ? series_step_.position : 0);
    const std::size_t total = (art_ ? art_step_.total : 0) + (series_ ? series_step_.total : 0);
    emit jobProgress(!series_ && art_ && art_step_.extras
                         ? QStringLiteral("Szukanie dodatkowych grafik w iiDB")
                     : !series_ ? QStringLiteral("Szukanie brakujących grafik")
                     : art_     ? QStringLiteral("Szukanie grafik i serii gier")
                                : QStringLiteral("Rozpoznawanie serii gier"),
                     static_cast<double>(done), static_cast<double>(total), QStringLiteral("items"), true);
}

void ClientCore::startRuntime() {
    if (!link_ || runtime_running_ || media_running_) {
        return;  // po grafikach wywoła ją ich zakończenie
    }
    runtime_running_ = true;
    runtime_queue_.clear();
    ask(
        back_net_, [](Link& l) { return l.back.provisioner->missing(); },
        [this](app::ClientResult<std::vector<api::RuntimePackage>> items) {
            if (!items || items->empty()) {
                runtime_running_ = false;
                return;  // serwer niedostępny (następna próba za godzinę) albo wszystko jest
            }
            installRuntime(std::move(*items));
        });
}

void ClientCore::fetchChosen(const std::string& key) {
    const QStringList part = qs(key).split(QLatin1Char('|'));
    if (part.size() != 3) {
        return;  // powrót do domyślnego
    }
    if (part[1].isEmpty()) {
        chosen_.insert("emu:" + utf8(part[0]) + ":" + utf8(part[2]));
    } else {
        chosen_.insert({"emu:retroarch:nightly", "core:" + utf8(part[1]) + ":" + utf8(part[2])});
    }
    chosen_tries_ = 0;
    chosen_timer_->start();
    askChosen();
}

void ClientCore::askChosen() {
    std::erase_if(chosen_, [this](const std::string& id) {
        const auto found = infra::PackageStore(*db_).find(id);
        return found && *found && (*found)->state == "installed";
    });
    if (chosen_.empty() || !link_ || chosen_tries_ >= 60) {
        chosen_.clear();
        chosen_timer_->stop();
        return;  // czego serwer nie dostał przez 5 minut, przyjdzie z grą albo o pełnej godzinie
    }
    if (playing_ || runtime_running_ || media_running_) {
        return;
    }
    ++chosen_tries_;
    runtime_running_ = true;
    ask(
        back_net_, [](Link& l) { return l.back.provisioner->missing(); },
        [this](app::ClientResult<std::vector<api::RuntimePackage>> items) {
            // Każdy wybrany pakiet próbowany raz: błąd pokazuje pasek zadania i nie wraca co 5 sekund.
            std::size_t ready = 0;
            for (const api::RuntimePackage& p : items ? *items : std::vector<api::RuntimePackage>{}) {
                ready += chosen_.erase(p.package);
            }
            if (ready == 0) {
                runtime_running_ = false;
                return;
            }
            if (!shown_game_.isEmpty()) {
                openGame(shown_game_);  // strona mówiła, że serwer nie ma jeszcze emulatora
            }
            installRuntime(std::move(*items));
        });
}

void ClientCore::installRuntime(std::vector<api::RuntimePackage> items) {
    runtime_queue_ = std::move(items);
    runtime_pos_ = runtime_failed_ = 0;
    runtime_error_.clear();
    runtime_done_ = runtime_total_ = runtime_no_space_ = 0;
    for (const api::RuntimePackage& p : runtime_queue_) {
        runtime_total_ += static_cast<double>(p.size);
    }
    exclusive([this] { runtimeSlice(); });
}

void ClientCore::runtimeSlice() {
    if (!runtime_running_) {
        return;
    }
    if (media_running_) {
        runtime_running_ = false;  // grafiki dokończą się pierwsze i wznowią instalację
        return;
    }
    if (runtime_pos_ >= runtime_queue_.size()) {
        runtime_running_ = false;
        QString message;
        if (runtime_no_space_ > 0) {
            message = QStringLiteral("Za mało miejsca na część emulatorów: potrzeba jeszcze %1 MB.")
                          .arg(runtime_no_space_ / 1e6, 0, 'f', 0);
        } else if (runtime_failed_ > 0) {
            message = QStringLiteral("Nie udało się zainstalować emulatorów: %1. Ponowię za godzinę.")
                          .arg(runtime_failed_);
        }
        if (!runtime_error_.isEmpty()) {
            message += QStringLiteral(" ") + runtime_error_;
        }
        emit jobFinished(runtime_no_space_ == 0 && runtime_failed_ == 0, message);
        return;
    }
    const auto r = std::make_shared<std::optional<app::ClientResult<void>>>();
    const api::RuntimePackage p = runtime_queue_[runtime_pos_];
    const QString label =
        QStringLiteral("%1 (%2/%3)").arg(qs(p.package)).arg(runtime_pos_ + 1).arg(runtime_queue_.size());
    const auto stage = std::make_shared<QString>(QStringLiteral("Instalacja"));
    const auto work = [this, r, p, label, stage, before = runtime_done_, total = runtime_total_] {
        auto last = std::chrono::steady_clock::time_point{};
        app::InstallOptions o;
        o.pause = [this] { return yield_ || stopping_; };
        o.stage = [&](const std::string& value) {
            *stage = qs(value);
            emit jobProgress(label + QStringLiteral(" • ") + *stage, before, total, QStringLiteral("bytes"),
                             true);
        };
        o.stage("Instalacja");
        o.progress = [&](std::uint64_t done, std::uint64_t) {
            const auto now = std::chrono::steady_clock::now();
            if (now - last >= std::chrono::milliseconds(250)) {
                last = now;
                emit jobProgress(label + QStringLiteral(" • ") + *stage, before + static_cast<double>(done),
                                 total, QStringLiteral("bytes"), true);
            }
        };
        *r = job_.provisioner->install(p.package, o);
    };
    const auto done = [this, r, p, stage, label] {
        if (!runtime_running_ || stopping_) {
            return;
        }
        const auto code = **r ? std::nullopt : std::optional((*r)->error().code);
        if (code && code != app::ClientErrc::paused) {
            // Dane odpowiedzi, ścieżki i URL są prywatne. Zachowujemy tylko kody i znane opisy.
            QString reason;
            switch (*code) {
                case app::ClientErrc::disk:
                    reason = QStringLiteral("Błąd odczytu lub zapisu pliku.");
                    break;
                case app::ClientErrc::protocol:
                    reason = (*r)->error().message.ends_with("ma inną treść niż w manifeście")
                                 ? QStringLiteral("Niezgodna suma kontrolna pliku.")
                                 : QStringLiteral("Nieprawidłowa odpowiedź serwera lub uszkodzony pakiet.");
                    break;
                case app::ClientErrc::version_gone:
                    reason = QStringLiteral("Serwer wycofał wersję pakietu.");
                    break;
                default:
                    reason = short_text({*code, {}});
                    break;
            }
            runtime_error_ = QStringLiteral("%1 • %2 • %3 (kod %4)")
                                 .arg(label, *stage, reason)
                                 .arg(static_cast<int>(*code));
            remember_problem(label, runtime_error_);
            if (code == app::ClientErrc::network || code == app::ClientErrc::cancelled) {
                runtime_running_ = false;
                emit jobFinished(false, runtime_error_);
                return;
            }
        }
        if (code != app::ClientErrc::paused) {
            if (code == app::ClientErrc::no_space) {
                runtime_no_space_ += static_cast<double>(p.size);
            } else if (code) {
                ++runtime_failed_;
            }
            runtime_done_ += static_cast<double>(p.size);
            ++runtime_pos_;
            emit jobProgress(label, runtime_done_, runtime_total_, QStringLiteral("bytes"), true);
        }
        exclusive([this] { runtimeSlice(); });  // za poleceniami gracza, które już czekają
    };
    startJob({.work = work, .done = done, .background = true});
}

// Zaległości wobec serwera; bez połączenia czekają na nie do `pumpEvents`.
void ClientCore::catchUp() {
    catch_up_ = false;
    syncPreferences();
    syncSettings();
    syncSaves();
    syncMedia();
    checkProgram(false);
    runScheduler(false);  // przy starcie, jeśli zaległe
    startRuntime();
    syncArt();
    syncSeriesArt();
    syncVault();
    pollPending();
}

void ClientCore::setOnline(bool online) {
    if (online == online_ || (online && !confirmAccount())) {
        return;
    }
    online_ = online;
    emit phaseChanged(online ? QStringLiteral("ready") : QStringLiteral("offline"),
                      online ? QString() : describe({app::ClientErrc::network, {}}));
    publishLibrary(true);
}

void ClientCore::pumpEvents() {
    const auto now = std::chrono::steady_clock::now();
    if (std::exchange(pumped_at_, now) + std::chrono::seconds(30) < now) {
        reconnect_ = reconnect_base_;
        next_connect_ = {};
    }
    if (!link_ || playing_ || pump_busy_ || (asleep_ && !playerJob()) ||
        (!connected_ && std::chrono::steady_clock::now() < next_connect_)) {
        return;
    }
    pump_busy_ = true;
    ask(back_net_, [](Link& l) { return pump(l); }, [this](const Pumped& p) { pumped(p); });
}

ClientCore::Pumped ClientCore::pump(Link& l) {
    Pumped p;
    if (!l.events) {
        const auto& id = l.session->identity();
        const auto token = l.session->access_token();
        auto ev = std::make_unique<net::EventsClient>(l.session->endpoints(), id.spki_sha256, id.host);
        p.failed = true;
        p.unreachable = !token && token.error().code == app::ClientErrc::network;
        if (token) {
            if (const auto r = ev->connect(*token)) {
                l.events = std::move(ev);
                p.failed = false;
                p.connected = true;
            } else {
                p.unreachable =
                    r.error().code == net::NetErrc::unreachable || r.error().code == net::NetErrc::timeout;
            }
        }
        return p;
    }
    // Kilka ramek na takt, bez czekania: wątek obsługuje też grafiki i serie.
    for (int i = 0; i < 16; ++i) {
        const auto r = app::pump_event(*l.events, l.sync, std::chrono::milliseconds(1));
        if (!r) {
            l.events.reset();  // ponowne połączenie za `reconnect_base_`; `hello` dogoni bibliotekę
            p.lost = true;
            p.broken = r.error().code != app::ClientErrc::token_expired;
            p.revoked = r.error().code == app::ClientErrc::rejected;
            if (r.error().code == app::ClientErrc::token_expired) {
                // 4001 (docs/api/events.md): nowy token; dopiero 401 z `/auth/token` znaczy unieważnienie.
                const auto fresh = l.session->refresh(std::nullopt);
                p.revoked = !fresh && fresh.error().code == app::ClientErrc::rejected;
            }
            break;
        }
        if (*r == app::EventsState::revoked) {
            p.revoked = true;
            break;
        }
    }
    return p;
}

void ClientCore::pumped(const Pumped& p) {
    pump_busy_ = false;
    if (std::exchange(stale_pump_, false) && p.failed) {
        catch_up_ = true;
        pumpEvents();
        return;
    }
    if (p.failed) {
        next_connect_ = std::chrono::steady_clock::now() + reconnect_;
        reconnect_ = std::min<std::chrono::milliseconds>(reconnect_ * 2, kReconnectMax);
        if (p.unreachable) {
            catch_up_ = true;
            if (!asleep_) {
                setOnline(false);
            }
        }
        return;
    }
    if (p.connected) {
        connected_ = true;
        reconnect_ = reconnect_base_;
        next_connect_ = std::chrono::steady_clock::now() + reconnect_base_;
        if (session_) {
            session_->recheck();
        }
        setOnline(true);
        if (catch_up_ && online_) {
            catchUp();
        }
        return;
    }
    if (p.lost) {
        connected_ = false;
        catch_up_ = catch_up_ || p.broken;  // to, co trwało, mogło się przerwać
    }
    if (p.revoked) {
        endSession(kRevoked);
    }
    publishLibrary();
}

// Koniec pracy z serwerem do ponownej rejestracji (timery stoją, bez zapytań starym tokenem).
void ClientCore::endSession(const QString& message) {
    art_timer_->stop();
    stopSeries();
    stopArt();
    closeLink();
    // Numery gier należą do tego serwera: na innym koncie albo serwerze oznaczałyby coś innego.
    export_stop_ = true;
    export_plan_ = {};
    queue_.drop_waiting();
    publishQueue();
    pump_->stop();
    saves_pull_->stop();
    hourly_->stop();
    pending_->stop();
    emit phaseChanged(QStringLiteral("enroll"), message);
}

void ClientCore::startEnroll() {
    // Łączenie czekałoby na koniec zadania, a wstrzymane ruszyłoby już na innym koncie albo serwerze.
    if (busy() || !queue_.jobs().empty()) {
        emit jobFinished(false,
                         QStringLiteral("Trwa zadanie z grą. Poczekaj na jego koniec albo je anuluj, a "
                                        "potem połącz się z serwerem od nowa."));
        return;
    }
    emit enrollOpened();
    if (session_) {
        endSession({});
    }
}

void ClientCore::stopEnroll() {
    enroll_cancel_ = true;
    if (std::exchange(enroll_queued_, false)) {  // praca w tle mogłaby kazać na to czekać
        emit enrollFailed({});
    }
}

void ClientCore::cancelEnroll() {
    enroll_cancel_ = true;
    exclusive([this] {
        if (session_) {
            openSession();
        }
    });
}

namespace {
void wipe_string(std::string& s) noexcept {
    if (!s.empty()) {
        es::crypto::wipe(
            std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(s.data()), s.size()));  // NOLINT
        s.clear();
    }
}
}  // namespace

void ClientCore::createDeviceEnroll() {
    if (!keys_ || !link_ || !online_ || account_id_ == 0) {
        emit deviceEnrollFailed(QString::fromUtf8(kNoServer));
        return;
    }
    const std::uint64_t seq = ++device_enroll_seq_;
    const auto state = app::load_vault(*keys_, {link_->session->identity().server_id, account_id_});
    ask(
        player_net_,
        [state](Link& l) -> app::ClientResult<std::pair<api::EnrollCodeCreated, std::string>> {
            api::UserEnrollCodeCreate req;
            std::string vk_param;
            if (state.key) {
                crypto::SecretKey pairing_key;
                const auto rnd = crypto::random_bytes(pairing_key.bytes.size());
                if (!rnd || rnd->size() != pairing_key.bytes.size()) {
                    return std::unexpected(app::ClientError{app::ClientErrc::protocol,
                                                            "nie da się przygotować klucza parowania"});
                }
                std::ranges::copy(*rnd, pairing_key.bytes.begin());
                const auto box = app::seal_vault_transfer(state.owner, pairing_key, *state.key);
                if (!box) {
                    return std::unexpected(
                        app::ClientError{app::ClientErrc::protocol, "nie da się zaszyfrować klucza sejfu"});
                }
                req.vault_transfer = *box;
                vk_param = "&vk=" + crypto::base64url_encode(pairing_key.bytes);
            }
            const auto res = l.session->send(net::Request{
                boost::beast::http::verb::post, "/api/v1/me/enroll-codes", api::to_json(req), std::nullopt});
            if (!res) {
                wipe_string(vk_param);
                return std::unexpected(res.error());
            }
            if (res->result_int() != 201 && res->result_int() != 200) {
                wipe_string(vk_param);
                return std::unexpected(app::ClientError{
                    app::ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int())});
            }
            const auto created = api::parse_enroll_code_created(res->body());
            if (!created) {
                wipe_string(vk_param);
                return std::unexpected(
                    app::ClientError{app::ClientErrc::protocol, "odpowiedź spoza kontraktu"});
            }
            return std::pair{*created, std::move(vk_param)};
        },
        [this, seq](app::ClientResult<std::pair<api::EnrollCodeCreated, std::string>> r) {
            if (seq != device_enroll_seq_) {
                if (r) {
                    wipe_string(r->second);
                }
                return;
            }
            if (!r) {
                emit deviceEnrollFailed(describe(r.error()));
                return;
            }
            std::string uri = r->first.enroll_uri;
            if (!uri.empty() && !r->second.empty()) {
                uri += r->second;
            }
            wipe_string(r->second);
            std::string svg;
            if (!uri.empty()) {
                const auto qr = qrcodegen::QrCode::encodeText(uri.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
                const std::string side = std::to_string(qr.getSize() + 8);
                std::string path;
                for (int y = 0; y < qr.getSize(); ++y) {
                    for (int x = 0; x < qr.getSize(); ++x) {
                        if (qr.getModule(x, y)) {
                            path += "M" + std::to_string(x + 4) + "," + std::to_string(y + 4) + "h1v1h-1z";
                        }
                    }
                }
                svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + side + " " + side +
                      "\" shape-rendering=\"crispEdges\"><rect width=\"100%\" height=\"100%\" "
                      "fill=\"#fff\"/><path d=\"" +
                      path + "\" fill=\"#000\"/></svg>";
            }
            const QString data_uri =
                svg.empty() ? QString()
                            : QStringLiteral("data:image/svg+xml;utf8,") +
                                  QString::fromUtf8(QUrl::toPercentEncoding(QString::fromStdString(svg)));
            const QString q_uri = qs(uri);
            wipe_string(uri);
            const int ttl_s = static_cast<int>(std::max<std::int64_t>(
                0, (r->first.expires_at - QDateTime::currentMSecsSinceEpoch()) / 1000));
            emit deviceEnrollReady(q_uri, data_uri, ttl_s > 0 ? ttl_s : 600);
        });
}

void ClientCore::enroll(const QString& link, const QString& login, const QString& password,
                        const QString& deviceName) {
    enroll_cancel_ = false;
    enroll_queued_ = true;
    exclusive([=, this] {
        if (std::exchange(enroll_queued_, false)) {
            enrollNow(link, login, password, deviceName);
        }
    });
}

void ClientCore::enrollNow(const QString& link, const QString& login, const QString& password,
                           const QString& deviceName) {
    auto target = app::parse_enroll_uri(utf8(link.trimmed()));
    if (!target) {
        emit enrollFailed(
            QStringLiteral("To nie jest link do połączenia z EmuStart (zaczyna się od esn-enroll:)."));
        return;
    }
    // Serwer wydaje klucz tylko raz: zanim kod zostanie zużyty, urządzenie musi umieć go zaszyfrować.
    constexpr std::array<std::uint8_t, 1> kProbe{1};
    if (!storage::system_protect(kProbe, "probe")) {
        emit enrollFailed(QStringLiteral(
            "To urządzenie nie pozwala zaszyfrować danych logowania, więc nic nie zostało wysłane. "
            "Uruchom je ponownie i spróbuj jeszcze raz tym samym linkiem."));
        return;
    }
    const bool with_code = target->code.has_value();
    const auto pairing_key = target->vault_key;
    const auto res = std::make_shared<app::ClientResult<app::EnrolledDevice>>(
        std::unexpected(app::ClientError{app::ClientErrc::cancelled, {}}));
    const auto work = [this, res, target = std::move(*target),
                       who = app::Credentials{utf8(login), utf8(password), utf8(deviceName)}] {
        app::EnrollOptions o;
        o.cancelled = [this] { return enroll_cancel_ || stopping_; };
        o.waiting = [this] { emit enrollWaiting(); };
        o.sleep = [&](std::chrono::seconds time) {  // rezygnacja nie czeka na następne pytanie
            const auto until = std::chrono::steady_clock::now() + time;
            while (!o.cancelled() && std::chrono::steady_clock::now() < until) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        };
        *res = app::enroll_with_vault(target, who, o);
    };
    const auto done = [this, res, with_code, pairing_key] {
        if (!*res) {  // przyjęty komputer zapisujemy także po „Anuluj”: serwer wydaje klucz tylko raz
            const QString link_expired = QStringLiteral(
                "Serwer nie przyjął linku. Mógł wygasnąć albo został już użyty. Wróć na stronę serwera i weź "
                "nowy link.");
            const bool used = with_code && res->error().code == app::ClientErrc::rejected;
            emit enrollFailed(enroll_cancel_ ? QString() : used ? link_expired : describe(res->error()));
            return;
        }
        closeLink();
        settled([this, res, pairing_key] {
            std::optional<app::PendingVaultTransfer> transfer;
            if (pairing_key && (*res)->vault_transfer) {
                transfer = app::PendingVaultTransfer{*pairing_key, *(*res)->vault_transfer};
            }
            enrolled((*res)->identity, std::move(transfer));
        });
    };
    startJob({.work = work, .done = done, .background = true});
}

void ClientCore::enrolled(const infra::DeviceIdentity& id,
                          std::optional<app::PendingVaultTransfer> transfer) {
    // Przed zapisem urządzenia: po awarii między krokami zostaje najwyżej pełna synchronizacja więcej.
    // Nowy gracz (6d-1) nie miał jeszcze serwera, a grafiki ma już skopiowane.
    std::error_code ec;
    if (fs::exists(client_root_->device_file(), ec) || ec) {
        const auto old = infra::load_device(client_root_->device_file());
        if (!old || old->server_id != id.server_id) {
            // Nieczytelny plik urządzenia: ostatni znany serwer, a w bazie sprzed zapisu pochodzenia nowy.
            const auto known = db_->query_text("SELECT value FROM meta WHERE key = 'server_id'");
            const std::string before = old ? old->server_id : known && *known ? **known : id.server_id;
            if (auto scoped = cache_->server(before, mixedServers(before)); !scoped) {
                emit enrollFailed(qs(scoped.error().message));
                return;
            }
            if (const auto r = app::forget_account(*db_); !r) {
                emit enrollFailed(describe(r.error()));
                return;
            }
            if (auto forgot = cache_->forget(); !forgot) {
                emit enrollFailed(qs(forgot.error().message));
                return;
            }
        }
        if (const auto r = updates_->set_setting(kCheckAccount, "1"); !r) {
            emit enrollFailed(qs(r.error().message));
            return;
        }
        verifying_account_ = true;
        keys_claimed_ = false;
    }
    if (auto saved = infra::save_device(client_root_->device_file(), id); !saved) {
        emit enrollFailed(QStringLiteral("Nie da się zapisać pliku urządzenia: ") +
                          qs(saved.error().message));
        return;
    }
    just_enrolled_ = true;
    pending_vault_transfer_ = std::move(transfer);
    openSession();
}

// Serwer nie zna gier Steam: wszystko, co o nich wiadomo, jest na tym komputerze.
void ClientCore::scanSteam() {
    if (playing_) {
        return;
    }
    const auto games = steam_folder_ ? app::steam_games(*steam_folder_) : std::vector<api::LibraryItem>{};
    if (!games) {
        return;  // Steam właśnie zapisuje listę: następna próba za 30 s
    }
    if (const auto changed = cache_->set_steam(*games); changed && *changed) {
        publishInstalled();
        publishLibrary(true);
        syncArt();
    }
    askSteamStore();
}

app::ClientResult<app::GameView> ClientCore::viewOf(db::Database& db, Services& s, const std::string& game) {
    if (!game.starts_with("steam:")) {
        return s.actions->view(game);
    }
    const auto found = infra::LibraryCache(db).find(game);
    if (!found || !*found) {
        return std::unexpected(
            app::ClientError{app::ClientErrc::protocol, "Tej gry nie ma już w Steamie na tym komputerze."});
    }
    app::GameView v;
    v.details.id = (*found)->id;
    v.details.source = api::GameSource::steam;
    v.details.title = (*found)->title;
    v.package = (*found)->id;
    v.state = app::PackageState::installed;
    if (auto store = app::steam_store_entry(db, game); store && store->details) {
        store->details->title = v.details.title;
        v.details = std::move(*store->details);
        if (v.details.description) {
            v.description = app::plain_description(*v.details.description);
        }
    }
    return v;
}

void ClientCore::askSteamStore(const QString& gameId) {
    using Got = std::expected<bool, app::ArtFail>;  // true = nowe dane
    const bool all = gameId.isEmpty();
    if (!link_ || QDateTime::currentMSecsSinceEpoch() < steam_store_rest_ ||
        (all && (steam_store_busy_ || playing_ || steam_store_next_->isActive()))) {
        return;
    }
    steam_store_busy_ = steam_store_busy_ || all;
    const int turn = page_;
    ask(
        back_net_,
        [this, turn, all, wanted = utf8(gameId)](Link& l) -> Got {
            const std::int64_t now = QDateTime::currentMSecsSinceEpoch();
            const auto next = all ? app::next_steam_store(l.back_db, now) : std::optional(wanted);
            if (!next) {
                return false;
            }
            const std::string& game = *next;
            const auto known = app::steam_store_entry(l.back_db, game);
            const auto item = infra::LibraryCache(l.back_db).find(game);
            if ((!all && turn != page_) || !item || !*item ||
                (known && now - known->fetched_at < app::kSteamStoreFresh)) {
                return false;
            }
            net::PublicHttpsOptions o;
            o.allowed_hosts = {std::string(app::kSteamStoreHost)};
            o.timeout = std::chrono::seconds(10);
            o.total_timeout = std::chrono::seconds(30);
            o.max_response_bytes = std::size_t{2} << 20U;
            net::PublicHttpsClient http(std::move(o));
            auto found = app::fetch_steam_details(game, (*item)->title,
                                                  [&](const net::PublicRequest& q) { return http.send(q); });
            if (!found) {
                return std::unexpected(found.error());
            }
            if (!*found && known) {
                *found = known->details;  // gra znikła ze sklepu: stary opis zostaje
            }
            if (!app::save_steam_store(l.back_db, game, {now, std::move(*found)})) {
                return std::unexpected(app::ArtFail{});
            }
            return true;
        },
        [this, turn, all, gameId](const Got& got) {
            steam_store_busy_ = steam_store_busy_ && !all;
            if (!got) {
                const bool limited = got.error().why == app::ArtFail::Why::limited;
                if (limited || all) {  // w tle każda odmowa przerywa na chwilę całą kolejkę
                    const auto rest = std::max<std::chrono::milliseconds>(
                        limited ? std::chrono::milliseconds(got.error().retry_after)
                                : std::chrono::milliseconds(0),
                        all ? std::chrono::minutes(10) : std::chrono::minutes(0));
                    steam_store_rest_ = QDateTime::currentMSecsSinceEpoch() + rest.count();
                }
            }
            if (all) {
                steam_store_new_ = steam_store_new_ || got.value_or(false);
                if (got.value_or(false)) {
                    // Sklep przyjmuje około 200 pytań na 5 minut z jednego adresu.
                    steam_store_next_->start(std::chrono::seconds(3));
                } else if (std::exchange(steam_store_new_, false)) {
                    publishLibrary(true);  // raz na koniec: lista bywa długa
                }
                return;
            }
            if (!got) {
                return;  // strona zostaje, jaka była; następna próba po ponownym otwarciu
            }
            if (*got) {
                publishLibrary(true);  // rok wydania ustawia grę w serii
                if (turn == page_) {
                    openGame(gameId);
                }
            }
        });
}

void ClientCore::openGame(const QString& gameId) {
    shown_game_ = gameId;
    const int turn = ++page_;
    if (!link_) {
        emit gameFailed(gameId, QStringLiteral("Brak połączenia z serwerem."));
        return;
    }
    struct Page {
        app::ClientResult<app::GameView> view;
        std::optional<app::Launcher::GogSavesPlace> saves;
    };
    ask(
        player_net_,
        [this, turn, game = utf8(gameId), languages = languages_](Link& l) -> std::optional<Page> {
            if (turn != page_) {
                return std::nullopt;  // gracz otworzył już inną grę
            }
            l.player.actions->set_languages(languages);
            Page p{viewOf(l.player_db, l.player, game)};
            if (p.view && p.view->package && p.view->state == app::PackageState::installed) {
                p.saves = l.player.launcher->gog_saves_place(*p.view->package);
            }
            return p;
        },
        [this, turn, gameId](const std::optional<Page>& p) {
            if (!p || turn != page_) {
                return;
            }
            if (!p->view) {
                emit gameFailed(gameId, describe(p->view.error()));
                return;
            }
            publishGame(gameId, *p->view, p->saves);
            if (gameId.startsWith(QStringLiteral("steam:"))) {
                askSteamStore(gameId);
            }
        });
}

void ClientCore::measureInstall(const QString& package, const QStringList& languages,
                                const std::optional<QStringList>& dlcs, double extrasBytes) {
    if (!link_) {
        return;
    }
    const int turn = ++measure_;
    const auto chosen = dlcs.transform(strings);
    ask(
        player_net_,
        [this, turn, chosen, package = utf8(package), langs = strings(languages), languages = languages_,
         extras = static_cast<std::uint64_t>(std::max(extrasBytes, 0.0))](
            Link& l) -> std::optional<app::ClientResult<app::InstallCost>> {
            if (turn != measure_) {
                return std::nullopt;  // gracz zmienił już wybór
            }
            l.player.actions->set_languages(languages);
            return l.player.actions->cost(package, langs, chosen, extras);
        },
        [this, turn, package](const std::optional<app::ClientResult<app::InstallCost>>& cost) {
            if (cost && turn == measure_) {
                QVariantMap m = *cost ? cost_map(**cost) : QVariantMap{};
                m.insert(QStringLiteral("package"), package);
                emit installMeasured(m);
            }
        });
}

void ClientCore::publishGame(const QString& gameId, const app::GameView& v,
                             const std::optional<app::Launcher::GogSavesPlace>& saves) {
    QVariantMap m;
    m.insert(QStringLiteral("asked"), gameId);
    m.insert(QStringLiteral("gameId"), qs(v.details.id));
    m.insert(QStringLiteral("title"), qs(v.details.title));
    const auto covers = pictures(api::MediaKind::cover);
    const auto cover = covers.find(gameId.toStdString());
    m.insert(QStringLiteral("cover"),
             cover != covers.end() ? QStringLiteral("image://es/") + qs(cover->second) : QString());
    QString description = qs(v.description);
    if (v.details.description && v.details.description->source == api::DescriptionSource::launchbox) {
        description += QStringLiteral("\n\nOpis: LaunchBox Games Database");
    } else if (v.details.description && v.details.description->source == api::DescriptionSource::igdb) {
        description += QStringLiteral("\n\nDane: IGDB.com");
    }
    // Okładka ROM-u z serwera pochodzi z IGDB (8-60).
    if (cover != covers.end() && v.details.id.starts_with("emu:")) {
        auto s = db_->prepare(
            "SELECT 1 FROM images WHERE game_id = ?1 AND kind = 'cover' AND lower(hex(sha256)) = ?2");
        if (s && s->bind_text(1, v.details.id) && s->bind_text(2, cover->second) &&
            s->step().value_or(false)) {
            description += QStringLiteral("%1Okładka: IGDB.com")
                               .arg(description.isEmpty() ? QString() : QStringLiteral("\n\n"));
        }
    }
    m.insert(QStringLiteral("description"), description);
    // Szczegóły pod okładką (5c-17): studio, wydawca, data wydania, gatunki z metadanych serwera; brak =
    // pominięte.
    if (const auto& meta = v.details.meta) {
        m.insert(QStringLiteral("developer"), meta->developer ? qs(*meta->developer) : QString());
        m.insert(QStringLiteral("publisher"), meta->publisher ? qs(*meta->publisher) : QString());
        m.insert(QStringLiteral("releaseDate"), meta->release_date ? qs(*meta->release_date) : QString());
        QStringList genres;
        for (const std::string& g : meta->genres.value_or(std::vector<std::string>{})) {
            genres.append(qs(g));
        }
        m.insert(QStringLiteral("genres"), genres);
    }
    m.insert(QStringLiteral("package"), v.package ? qs(*v.package) : QString());
    m.insert(QStringLiteral("problem"), qs(v.problem));
    m.insert(QStringLiteral("unfinished"), v.unfinished);
    m.insert(QStringLiteral("hasUpdate"), v.newer);
    static constexpr std::array<const char*, 3> kStates{"none", "installing", "installed"};
    m.insert(QStringLiteral("state"), QString::fromLatin1(kStates[static_cast<std::size_t>(v.state)]));
    // Gra leży na dysku bez wpisu: "same" = wersja jak na serwerze, "other" = inna, "unknown" = nie wiadomo.
    if (const auto it = found_.find(v.details.id); it != found_.end() && v.state == app::PackageState::none) {
        m.insert(QStringLiteral("found"), it->second.build_id.empty() || v.server_build.empty()
                                              ? QStringLiteral("unknown")
                                          : it->second.build_id == v.server_build ? QStringLiteral("same")
                                                                                  : QStringLiteral("other"));
        m.insert(QStringLiteral("foundDir"), qs(it->second.dir));
    }
    QStringList languages;
    for (const std::string& l : v.languages) {
        languages.append(qs(l));
    }
    m.insert(QStringLiteral("languages"), languages);
    if (saves) {
        m.insert(QStringLiteral("savesFolder"), saves->own || !saves->synced);
        m.insert(QStringLiteral("savesPlace"), saves->synced     ? QStringLiteral("synced")
                                               : saves->registry ? QStringLiteral("registry")
                                                                 : QStringLiteral("unknown"));
    }
    m.insert(QStringLiteral("singleLanguage"), v.single_language);
    // Extras: "" = brak, "available" = na serwerze, "installed" = na dysku (`extrasUrl` otwiera folder).
    m.insert(QStringLiteral("extras"), !v.extras            ? QString()
                                       : v.extras_installed ? QStringLiteral("installed")
                                                            : QStringLiteral("available"));
    const auto extras_mb = (v.extras_bytes + 999'999) / 1'000'000;  // w górę do pełnych MB
    m.insert(QStringLiteral("extrasMb"), static_cast<double>(extras_mb));
    m.insert(QStringLiteral("extrasUrl"),
             v.extras_installed
                 ? QUrl::fromLocalFile(QString::fromStdWString(v.extras_dir.wstring())).toString()
                 : QString());
    // Pliki extras do wyboru: ścieżka (klucz wyboru), nazwa pliku, rozmiar w bajtach, czy wybrany.
    QVariantList files;
    for (const app::ExtrasFile& e : v.extras_files) {
        QVariantMap f;
        f.insert(QStringLiteral("path"), qs(e.path));
        f.insert(QStringLiteral("name"), qs(common::utf8_of(common::path_of(e.path).filename())));
        f.insert(QStringLiteral("bytes"), static_cast<double>(e.size));
        f.insert(QStringLiteral("selected"), e.selected);
        files.append(f);
    }
    m.insert(QStringLiteral("extrasFiles"), files);
    // DLC do wyboru: product_id (klucz wyboru), nazwa, rozmiar w bajtach, czy wybrane.
    QVariantList dlcs;
    for (const app::DlcView& d : v.dlcs) {
        QVariantMap e;
        e.insert(QStringLiteral("id"), qs(d.product_id));
        e.insert(QStringLiteral("title"), qs(d.title));
        e.insert(QStringLiteral("bytes"), static_cast<double>(d.size));
        e.insert(QStringLiteral("selected"), d.selected);
        dlcs.append(e);
    }
    m.insert(QStringLiteral("dlcs"), dlcs);
    QVariantList tasks;
    for (const app::LaunchTask& t : v.launch_tasks) {
        QVariantMap e;
        e.insert(QStringLiteral("key"), qs(app::Launcher::task_key(t)));
        const std::string label = t.name.empty() ? t.path : t.name + " (" + t.path + ")";
        e.insert(QStringLiteral("label"), qs(label));
        tasks.append(e);
    }
    m.insert(QStringLiteral("launchTasks"), tasks);
    m.insert(QStringLiteral("selectedTask"), qs(v.selected_task));
    // Wersje gry z ROM-u: klucz wyboru, nazwa; `versionChoice` = wybór na koncie ("" = domyślna serwera).
    // Nazwa bez powtarzania tytułu („(Europe) (Rev 1)”), chyba że wersja nazywa się inaczej niż pierwsza.
    const auto tags_at = [](const std::string& name) { return name.find_first_of("(["); };
    const auto label = [&](const api::RomVariant& r) {
        const std::string& name = r.name;
        const std::string& first = v.details.variants.front().name;
        const std::size_t at = tags_at(name);
        const bool same = at != std::string::npos && at > 0 && tags_at(first) == at &&
                          name.compare(0, at, first, 0, at) == 0;
        const QString text = qs(same ? name.substr(at) : name);
        return r.system_id ? text + QStringLiteral(" · ") + qs(*r.system_id).toUpper() : text;
    };
    QVariantList versions;
    for (const api::RomVariant& r : v.details.variants) {
        QVariantMap e;
        e.insert(QStringLiteral("key"), QString::number(r.id));
        e.insert(QStringLiteral("label"), label(r));
        versions.append(e);
        if (v.runtime && v.runtime->variant_id == r.id) {
            m.insert(QStringLiteral("version"), label(r));
        }
    }
    m.insert(QStringLiteral("versions"), versions);
    if (v.cost) {
        m.insert(QStringLiteral("cost"), cost_map(*v.cost));
    }
    if (online_ && prefs_ && v.runtime) {
        if (const auto o = app::translation_offer(v.details, prefs_->rom_languages)) {
            const auto entry = [](std::int64_t id, const std::string& lang) {
                return QVariantMap{{QStringLiteral("key"), QString::number(id)},
                                   {QStringLiteral("lang"), qs(lang)}};
            };
            m.insert(QStringLiteral("translation"),
                     QVariantMap{{QStringLiteral("original"), entry(o->original, o->original_lang)},
                                 {QStringLiteral("translated"), entry(o->translated, o->translated_lang)}});
        }
    }
    // Emulatory gry z ROM-u: `emulator` = bieżący, wybór gry i systemu ("" = wybór serwera).
    if (v.details.source == api::GameSource::emu) {
        QVariantList emulators;
        if (v.runtime) {
            for (const api::EmulatorOption& o : v.runtime->options) {
                const std::string channel(api::to_string(o.choice.channel));
                const QString key = qs(app::GameActions::emulator_key(o.choice));
                emulators.append(
                    QVariantMap{{QStringLiteral("key"), key}, {QStringLiteral("label"), qs(o.display)}});
                if (o.choice.core ? v.runtime->core == "core:" + *o.choice.core + ":" + channel
                                  : v.runtime->emulator == "emu:" + o.choice.emulator + ":" + channel) {
                    m.insert(QStringLiteral("emulator"), qs(o.display));
                    m.insert(QStringLiteral("emulatorKey"), key);
                }
            }
            m.insert(QStringLiteral("emulatorSource"),
                     qs(std::string(api::to_string(v.runtime->choice_source))));
        }
        // Serwer dopiero przygotowuje wybrany rdzeń: inny da się wybrać już teraz.
        for (const api::EmulatorOption& o : v.pending_options) {
            emulators.append(
                QVariantMap{{QStringLiteral("key"), qs(app::GameActions::emulator_key(o.choice))},
                            {QStringLiteral("label"), qs(o.display)}});
        }
        m.insert(QStringLiteral("emulators"), emulators);
        m.insert(QStringLiteral("emulated"), true);
    }
    m.insert(QStringLiteral("versionChoice"),
             v.details.variant_choice ? QString::number(*v.details.variant_choice) : QString());
    emit gameLoaded(m);
}

void ClientCore::exclusive(std::function<void()> f) {
    job_queue_.push_back(std::move(f));
    nextJob();
}

void ClientCore::nextJob() {
    while (!job_running_ && !job_queue_.empty()) {
        const auto f = std::move(job_queue_.front());
        job_queue_.pop_front();
        f();
    }
    yield_ = !job_queue_.empty();
}

void ClientCore::startJob(Job job) {
    job_running_ = true;
    job_background_ = job.background;
    playing_ = job.playing;
    if (job_.actions) {
        job_.actions->set_languages(languages_);
        job_.launcher->follow_shown(shown_saves_);
    }
    job_account_ = keys_ && keys_claimed_ ? app::ra_account(*keys_) : std::nullopt;
    if (job_account_) {
        const auto on = updates_->setting("achievements.hardcore");
        job_account_->hardcore = on && *on && **on == "1";
    }
    if (!job.background) {
        emit jobRunning(true, job.game, job.game_title);
    }
    QMetaObject::invokeMethod(
        job_side_,
        [this, job = std::move(job)] {
            job.work();
            QMetaObject::invokeMethod(
                this,
                [this, done = job.done] {
                    job_running_ = playing_ = false;
                    if (!job_background_) {
                        cancel_ = false;  // anulowanie dotyczyło tego zadania, nie następnego
                        emit jobRunning(false, {}, {});
                    }
                    done();
                    nextJob();
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

bool ClientCore::resting(void (ClientCore::*slice)()) {
    if (asleep_) {
        if (std::ranges::find(asleep_slices_, slice) == asleep_slices_.end()) {
            asleep_slices_.push_back(slice);
        }
        return true;
    }
    if (playing_) {
        job_queue_.emplace_back([this, slice] { (this->*slice)(); });
    }
    return playing_;
}

void ClientCore::runJob(
    const QString& title, const QString& gameId,
    std::function<app::ClientResult<void>(const app::GameView&, const app::InstallOptions&)> op,
    std::function<void()> after, bool playing) {
    if (stopping_) {
        return;
    }
    if (const GameJob* job = queue_.find(gameId)) {
        if (!(playing && job->playing)) {  // drugie naciśnięcie GRAJ: bez komunikatu
            emit jobFinished(false, QStringLiteral("Ta gra ma już zadanie. Poczekaj, aż się skończy."));
        }
        return;
    }
    if (playerJob()) {
        emit jobFinished(
            true, playing ? QStringLiteral("Gra uruchomi się, gdy zatrzyma się bieżące zadanie.")
                          : QStringLiteral("W kolejce: %1. Zacznie się po bieżącym zadaniu.").arg(title));
    } else {
        cancel_ = false;
        emit jobProgress(title, 0, 0, QStringLiteral("bytes"));
    }
    const auto known = cache_->find(utf8(gameId));
    const QString game_title = known && *known ? qs((*known)->title) : QString();
    auto start = [this, title, gameId, game_title, op = std::move(op), after = std::move(after), playing] {
        if (!job_.actions || !link_) {
            queue_.remove(gameId);
            publishQueue();
            emit jobFinished(false, QStringLiteral("Brak połączenia z serwerem."));
            if (after) {
                after();
            }
            return;
        }
        struct Result {
            std::optional<app::ClientResult<void>> value;
            QString notes;
            int percent = -1;
        };
        const auto result = std::make_shared<Result>();
        job_title_ = title;
        const auto work = [this, title, op, result, gameId] {
            const auto v = viewOf(*job_db_, job_, utf8(gameId));
            if (!v) {
                result->value = std::unexpected(v.error());
                return;
            }
            auto last = std::chrono::steady_clock::time_point{};
            QString current = title;  // nazwa etapu zostaje przy liczbach tego etapu
            app::InstallOptions o;
            o.cancel = [this] { return cancel_.load(); };
            o.pause = [this] { return stopping_ || yield_game_; };
            o.progress = [&](std::uint64_t done, std::uint64_t total) {
                result->percent =
                    total > 0
                        ? static_cast<int>(static_cast<double>(done) * 100.0 / static_cast<double>(total))
                        : -1;
                const auto now = std::chrono::steady_clock::now();
                if (now - last >= std::chrono::milliseconds(250) || done == total) {
                    last = now;
                    emit jobProgress(current, static_cast<double>(done), static_cast<double>(total),
                                     QStringLiteral("bytes"));
                }
            };
            o.notice = [&](const std::string& text) {
                result->notes += (result->notes.isEmpty() ? QString() : QStringLiteral(" ")) + qs(text);
            };
            o.stage = [&](const std::string& name) {
                current = qs(name);
                last = {};
                emit jobProgress(current, 0, 0, QStringLiteral("bytes"));
            };
            emit jobProgress(title, 0, 0, QStringLiteral("bytes"));
            result->value = op(*v, o);
        };
        const auto done = [this, title, gameId, game_title, result, after] {
            const auto& r = *result->value;
            GameJob* job = queue_.find(gameId);
            const bool kept =
                job != nullptr && !r && r.error().code == app::ClientErrc::paused && link_ && !stopping_;
            if (kept) {  // pobrane części zostają; wznowi je to samo zadanie
                job->running = false;
                job->percent = result->percent;
                emit jobFinished(
                    true,
                    job->paused
                        ? QStringLiteral("Wstrzymane: %1.").arg(game_title.isEmpty() ? title : game_title)
                        : QString());
            } else {
                queue_.remove(gameId);
                emit jobFinished(r.has_value(), r ? result->notes : describe(r.error()));
            }
            publishQueue();
            publishInstalled();
            if (shown_game_ == gameId) {
                openGame(gameId);  // gracz mógł w tym czasie otworzyć inną grę
            }
            if (after && !kept) {
                after();
            }
            pumpGames();
        };
        startJob({.work = work, .done = done, .playing = playing, .game = gameId, .game_title = game_title});
    };
    queue_.add({.game = gameId,
                .game_title = game_title,
                .title = title,
                .start = std::move(start),
                .playing = playing});
    yield_game_ = queue_.must_yield();
    publishQueue();
    pumpGames();
}

void ClientCore::pumpGames() {
    if (std::exchange(games_pumped_, true)) {
        return;
    }
    exclusive([this] {
        games_pumped_ = false;
        GameJob* job = queue_.next();
        if (job == nullptr) {
            return;
        }
        yield_game_ = false;
        if (job->cancelled) {
            cancel_ = true;  // dokończenie anulowania: usuwa pobrane części
        }
        job->running = job->started = true;
        const auto start = job->start;  // zadanie może się od razu usunąć z kolejki
        start();
        publishQueue();
    });
}

void ClientCore::changeQueue(const QString& gameId, const QString& action) {
    const GameJob* job = queue_.find(gameId);
    if (job == nullptr) {
        return;
    }
    if (action == QStringLiteral("cancel") && job->running) {
        cancel_ = true;
    }
    queue_.change(gameId, action);
    yield_game_ = queue_.must_yield();
    publishQueue();
    if (!playerJob()) {
        pumpGames();
    }
}

void ClientCore::publishQueue() {
    QVariantList out;
    for (const GameJob& j : queue_.jobs()) {
        if (j.playing) {
            continue;
        }
        const char* state = j.cancelled                ? "cancelling"
                            : j.running && yield_game_ ? "yielding"
                            : j.running                ? "running"
                            : j.paused                 ? "paused"
                                                       : "waiting";
        out.append(QVariantMap{{QStringLiteral("game"), j.game},
                               {QStringLiteral("gameTitle"), j.game_title},
                               {QStringLiteral("title"), j.title},
                               {QStringLiteral("state"), QLatin1String(state)},
                               {QStringLiteral("percent"), j.percent},
                               {QStringLiteral("started"), j.started}});
    }
    emit queueLoaded(out);
}

void ClientCore::install(const QString& gameId, const QStringList& languages, bool withExtras,
                         const QStringList& extrasSkipped, const std::optional<QStringList>& dlcs) {
    const auto langs = strings(languages);
    const auto skipped = strings(extrasSkipped);
    const auto chosen = dlcs.transform(strings);
    runJob(QStringLiteral("Instalacja"), gameId,
           [this, langs, skipped, chosen, withExtras](const app::GameView& v, const app::InstallOptions& o) {
               return job_.actions->install(v, o, langs, withExtras, skipped, chosen);
           });
}

void ClientCore::adopt(const QString& gameId) {
    const auto it = found_.find(gameId.toStdString());
    if (it == found_.end()) {
        emit jobFinished(false, QStringLiteral("Folderu tej gry nie ma już na dysku."));
        return;
    }
    runJob(QStringLiteral("Sprawdzanie plików gry"), gameId,
           [this, found = it->second](const app::GameView& v, const app::InstallOptions& o) {
               return job_.actions->adopt(v, found, o);
           });
}

void ClientCore::chooseDlcs(const QString& gameId, const QStringList& dlcs) {
    const auto chosen = strings(dlcs);
    runJob(QStringLiteral("Zmiana DLC"), gameId,
           [this, chosen](const app::GameView& v, const app::InstallOptions& o) {
               return job_.actions->choose_dlcs(v, chosen, o);
           });
}

void ClientCore::change(const QString& gameId, std::function<app::ClientResult<void>(Link&)> op) {
    if (!link_) {
        emit jobFinished(false, QStringLiteral("Brak połączenia z serwerem."));
        return;
    }
    ask(
        player_net_,
        [op = std::move(op), languages = languages_](Link& l) {
            l.player.actions->set_languages(languages);
            return op(l);
        },
        [this, gameId](const app::ClientResult<void>& r) {
            if (!r) {
                emit jobFinished(false, describe(r.error()));
            } else if (shown_game_ == gameId) {
                openGame(gameId);
            }
        });
}

void ClientCore::chooseTask(const QString& gameId, const QString& key) {
    change(gameId, [game = utf8(gameId), key = utf8(key)](Link& l) -> app::ClientResult<void> {
        const auto v = viewOf(l.player_db, l.player, game);
        return v ? l.player.actions->choose_task(*v, key) : std::unexpected(v.error());
    });
}

void ClientCore::chooseVersion(const QString& gameId, const QString& key) {
    const auto id = key.isEmpty() ? std::nullopt : std::optional<std::int64_t>(key.toLongLong());
    change(gameId, [game = utf8(gameId), id](Link& l) { return l.player.actions->choose_variant(game, id); });
}

void ClientCore::chooseEmulator(const QString& gameId, const QString& key) {
    change(gameId, [game = utf8(gameId), key = utf8(key)](Link& l) -> app::ClientResult<void> {
        const auto v = viewOf(l.player_db, l.player, game);
        return v ? l.player.actions->choose_emulator(*v, key) : std::unexpected(v.error());
    });
    fetchChosen(utf8(key));
}

void ClientCore::openEmulator(const QString& key) {
    const QStringList part = key.split(QLatin1Char('|'));
    if (part.size() != 3) {
        return;
    }
    if (busy()) {
        emit jobFinished(false, QStringLiteral("Trwa inne zadanie. Emulator otworzysz, gdy się skończy."));
        return;
    }
    // Rdzeń działa w RetroArchu, a ten jest tylko z jednego kanału.
    const std::string package = part[1].isEmpty() ? "emu:" + utf8(part[0]) + ":" + utf8(part[2])
                                                  : std::string("emu:retroarch:nightly");
    const auto found = infra::PackageStore(*db_).find(package);
    if (!found || !*found || (*found)->state != "installed") {
        emit jobFinished(false, QStringLiteral("Tego emulatora nie ma jeszcze na tym komputerze. Pobiera się "
                                               "z pierwszą grą, która go używa."));
        return;
    }
    exclusive([this, package] {
        if (stopping_ || !job_.launcher) {
            return;
        }
        const auto r = std::make_shared<app::ClientResult<void>>();
        const auto notice = std::make_shared<std::string>();
        const auto work = [this, r, notice, package] {
            const auto say = [this](const std::string& text) {
                emit jobProgress(qs(text), 0, 0, QString(), false);
            };
            *r = job_.launcher->open_emulator(package, say,
                                              [notice](const std::string& text) { *notice = text; });
        };
        const auto done = [this, r, notice] {  // zawsze jeden koniec: bez niego strona gry czeka na zadanie
            emit jobFinished(*r && notice->empty(), *r ? qs(*notice) : describe(r->error()));
        };
        startJob({.work = work, .done = done, .playing = true});
    });
}

fs::path ClientCore::exportDir() const {
    return client_root_->root / "Export" / "Batocera";
}

void ClientCore::planExport(const QStringList& games) {
    if (exporting_) {
        emit exportChanged({{QStringLiteral("running"), true}});
        return;
    }
    std::vector<std::string> ids;
    ids.reserve(static_cast<std::size_t>(games.size()));
    for (const QString& g : games) {
        ids.push_back(utf8(g));
    }
    ask(
        player_net_,
        [ids = std::move(ids)](Link& l) {
            return app::plan_export(*l.session, ids, [&l] { return l.closed.load(); });
        },
        [this](app::ClientResult<app::ExportPlan> plan) {
            if (exporting_) {
                return;
            }
            if (!plan) {
                emit exportChanged({{QStringLiteral("error"), describe(plan.error())}});
                return;
            }
            infra::PackageStore store(*db_);
            std::uint64_t missing = 0;
            int to_fetch = 0;
            for (const app::ExportGame& g : plan->games) {
                const auto found = store.find(g.package);
                if (!found || !*found || (*found)->state != "installed") {
                    missing += g.size;
                    ++to_fetch;
                }
            }
            export_plan_ = std::move(*plan);
            const app::DiskPlace place = app::disk_place(exportDir());
            std::uint64_t there = 0;  // gry z poprzedniego, przerwanego eksportu
            {
                std::error_code ec;
                for (fs::recursive_directory_iterator it(exportDir(), ec), end; !ec && it != end;
                     it.increment(ec)) {
                    std::error_code one;
                    const auto size = it->is_regular_file(one) ? it->file_size(one) : 0;
                    there += one ? 0 : size;
                }
            }
            QVariantMap m{
                {QStringLiteral("games"), static_cast<int>(export_plan_.games.size())},
                {QStringLiteral("skipped"), export_plan_.skipped},
                {QStringLiteral("missing"), to_fetch},
                {QStringLiteral("bytes"), static_cast<double>(missing)},
                {QStringLiteral("drive"), qs(place.drive)},
                {QStringLiteral("fits"), !place.free || *place.free + there >= app::with_reserve(missing)},
                {QStringLiteral("dir"), QString::fromStdWString(exportDir().wstring())}};
            if (place.free) {
                m.insert(QStringLiteral("free"), static_cast<double>(*place.free));
            }
            emit exportChanged(m);
        });
}

void ClientCore::startExport() {
    if (exporting_ || export_plan_.games.empty()) {
        return;
    }
    exporting_ = true;
    export_stop_ = false;
    emit exportChanged({{QStringLiteral("running"), true}});
    exclusive([this] { exportSlice(); });
}

void ClientCore::exportDone(bool ok, const QString& message) {
    exporting_ = false;
    emit exportChanged({});
    emit jobFinished(ok, message);
}

void ClientCore::exportSlice() {
    if (stopping_ || !job_.installer) {
        exportDone(false, QStringLiteral("Eksport przerwany: brak połączenia z serwerem."));
        return;
    }
    QFile file(QStringLiteral(":/emustart/batocera.json"));
    auto systems =
        file.open(QIODevice::ReadOnly) ? app::parse_batocera(file.readAll().toStdString()) : std::nullopt;
    if (!systems) {
        exportDone(false, QStringLiteral("Eksport: brak danych Batocery w programie."));
        return;
    }
    const auto r = std::make_shared<std::optional<app::ClientResult<app::ExportResult>>>();
    const auto work = [this, r, systems = std::move(*systems), dir = exportDir(), plan = export_plan_] {
        const QString title = QStringLiteral("Eksport do Batocery");
        QString current = title;
        double done_bytes = 0;
        double all_bytes = 0;
        auto last = std::chrono::steady_clock::time_point{};
        const auto show = [&] {
            emit jobProgress(current, done_bytes, all_bytes, QStringLiteral("bytes"), true);
        };
        app::InstallOptions o;
        o.cancel = [this] { return export_stop_.load(); };
        o.pause = [this] { return yield_ || stopping_; };
        o.stage = [&](const std::string& name) {
            current = title + QStringLiteral(" • ") + qs(name);
            show();
        };
        o.progress = [&](std::uint64_t done, std::uint64_t total) {
            done_bytes = static_cast<double>(done);
            all_bytes = static_cast<double>(total);
            if (const auto now = std::chrono::steady_clock::now();
                now - last >= std::chrono::milliseconds(250)) {
                last = now;
                show();
            }
        };
        const fs::path extractor =
            fs::path(QCoreApplication::applicationDirPath().toStdWString()) / "es-extract.exe";
        *r = app::run_export(*job_.installer, *job_.provisioner, *job_db_, plan, systems, dir, extractor, o);
    };
    const auto done = [this, r] {
        if (stopping_) {
            return;
        }
        const auto& result = **r;
        if (!result) {
            if (result.error().code == app::ClientErrc::paused) {
                exclusive([this] { exportSlice(); });  // za poleceniami gracza, które już czekają
                return;
            }
            exportDone(false,
                       result.error().code == app::ClientErrc::cancelled
                           ? QStringLiteral("Eksport zatrzymany. Gotowe gry zostały w folderze.")
                           : QStringLiteral("Eksport przerwany: %1 Uruchom go ponownie, a dokończy resztę.")
                                 .arg(describe(result.error())));
            return;
        }
        QString text = QStringLiteral(
                           "Eksport do Batocery gotowy. Gry: %1, pliki systemowe: %2. Skopiuj foldery "
                           "roms i bios z %3 na udział Batocery.")
                           .arg(result->games)
                           .arg(result->bios)
                           .arg(QString::fromStdWString(exportDir().wstring()));
        if (result->unreadable > 0) {
            text += QStringLiteral(" Gry w formacie, którego Batocera może nie odczytać: %1.")
                        .arg(result->unreadable);
        }
        if (result->failed > 0) {
            text +=
                QStringLiteral(" Nie udało się: %1 (%2).").arg(result->failed).arg(qs(result->first_error));
        }
        exportDone(result->failed == 0, text);
    };
    startJob({.work = work, .done = done, .background = true});
}

void ClientCore::openSystemEmulators() {
    system_emulators_ = {};
    if (!link_ || !online_) {
        publishSystemEmulators(
            std::unexpected(app::ClientError{app::ClientErrc::network, "brak połączenia z serwerem"}));
        return;
    }
    ask(
        player_net_, [](Link& l) { return l.player.provisioner->system_emulators(); },
        [this](const app::ClientResult<api::SystemEmulatorList>& list) { publishSystemEmulators(list); });
}

void ClientCore::publishSystemEmulators(const app::ClientResult<api::SystemEmulatorList>& list) {
    QVariantMap m;
    QVariantList items;
    if (!list) {
        m[QStringLiteral("message")] = describe(list.error());
    } else {
        system_emulators_ = *list;
        for (const auto& s : list->items) {
            QVariantList options;
            for (const auto& o : s.options) {
                options.append(
                    QVariantMap{{QStringLiteral("key"), qs(app::GameActions::emulator_key(o.choice))},
                                {QStringLiteral("label"), qs(o.display)},
                                {QStringLiteral("standard"), o.is_default}});
            }
            items.append(QVariantMap{{QStringLiteral("id"), qs(s.system_id)},
                                     {QStringLiteral("label"), qs(s.title)},
                                     {QStringLiteral("choice"),
                                      s.choice ? qs(app::GameActions::emulator_key(*s.choice)) : QString()},
                                     {QStringLiteral("options"), options}});
        }
    }
    m[QStringLiteral("items")] = items;
    emit systemEmulatorsLoaded(m);
}

void ClientCore::chooseSystemEmulator(const QString& system, const QString& key) {
    const auto id = utf8(system);
    const auto wanted = utf8(key);
    std::optional<es::api::EmulatorChoice> choice;
    for (const auto& s : system_emulators_.items) {
        for (const auto& o : s.options) {
            if (s.system_id == id && app::GameActions::emulator_key(o.choice) == wanted) {
                choice = o.choice;
            }
        }
    }
    if (!link_ || (!wanted.empty() && !choice)) {
        emit jobFinished(false, QStringLiteral("Tego emulatora nie ma już na liście serwera."));
        openSystemEmulators();
        return;
    }
    ask(
        player_net_,
        [id, choice](Link& l) { return l.player.provisioner->choose_system_emulator(id, choice); },
        [this, wanted](const app::ClientResult<void>& r) {
            if (!r) {
                emit jobFinished(false, describe(r.error()));
            } else {
                fetchChosen(wanted);
            }
            openSystemEmulators();
        });
}

void ClientCore::installExtras(const QString& gameId, const QStringList& skipped) {
    const auto skip = strings(skipped);
    runJob(QStringLiteral("Pobieranie extras"), gameId,
           [this, skip](const app::GameView& v, const app::InstallOptions& o) {
               return job_.actions->install_extras(v, o, skip);
           });
}

void ClientCore::chooseExtras(const QString& gameId, const QStringList& skipped) {
    const auto skip = strings(skipped);
    runJob(QStringLiteral("Zmiana extras"), gameId,
           [this, skip](const app::GameView& v, const app::InstallOptions& o) {
               return job_.actions->choose_extras(v, skip, o);
           });
}

void ClientCore::update(const QString& gameId) {
    runJob(
        QStringLiteral("Aktualizacja"), gameId,
        [this](const app::GameView& v, const app::InstallOptions& o) { return job_.actions->update(v, o); });
}

void ClientCore::repair(const QString& gameId) {
    runJob(QStringLiteral("Naprawa"), gameId, [this](const app::GameView& v, const app::InstallOptions& o) {
        return job_.actions->repair(v, o);
    });
}

void ClientCore::remove(const QString& gameId, bool removeGame, const QStringList& extrasRemove) {
    const auto drop = strings(extrasRemove);
    runJob(
        QStringLiteral("Odinstalowanie"), gameId,
        [this, drop, removeGame](const app::GameView& v, const app::InstallOptions& o) {
            return job_.actions->remove(v, removeGame, drop, o);
        },
        [this] {
            if (!online_) {
                publishLibrary(true);  // odinstalowana gra znika z listy
            }
        });
}

void ClientCore::play(const QString& gameId, const QString& saves, const QString& state) {
    const auto choice = saves == QStringLiteral("local")    ? app::SaveChoice::local
                        : saves == QStringLiteral("remote") ? app::SaveChoice::remote
                                                            : app::SaveChoice::ask;
    // Pobieranie innej gry ustępuje. Druga gra naraz, gra z własnym zadaniem i zadanie spoza kolejki: nie.
    const GameJob* own = queue_.find(gameId);
    const bool other = playerJob() && std::ranges::none_of(queue_.jobs(), &GameJob::running);
    if (own != nullptr ? !own->playing : queue_.playing() || other) {
        emit jobFinished(false, own != nullptr
                                    ? QStringLiteral("Ta gra ma już zadanie. Poczekaj, aż się skończy.")
                                : queue_.playing()
                                    ? QStringLiteral("Inna gra jest już uruchomiona.")
                                    : QStringLiteral("Trwa inne zadanie. Grę uruchomisz, gdy się skończy."));
        emit playEnded(gameId, false);
        return;
    }
    struct Result {
        std::optional<app::SaveConflict> conflict;
        bool ok = false;
    };
    const auto result = std::make_shared<Result>();
    runJob(
        QStringLiteral("Gra uruchomiona"), gameId,
        [this, choice, state, result](const app::GameView& v, const app::InstallOptions& o) {
            if (v.details.source == api::GameSource::steam) {
                auto played =
                    app::play_steam(v.details.id, app::steam_host(), [this] { return cancel_ || stopping_; });
                result->ok = played.has_value();
                if (!played) {
                    return app::ClientResult<void>(std::unexpected(played.error()));
                }
                if (played->count() > 0) {
                    const std::int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::system_clock::now().time_since_epoch())
                                                 .count();
                    if (auto r = infra::PlayLog(*job_db_).add(v.details.id, now - played->count(), now); !r) {
                        return app::ClientResult<void>(std::unexpected(app::ClientError{
                            app::ClientErrc::storage, "zapis sesji gry: " + r.error().message}));
                    }
                }
                return app::ClientResult<void>{};
            }
            auto r = job_.actions->play(v, o, choice, utf8(state));
            if (r) {
                result->conflict = std::move(r->save_conflict);
            }
            result->ok = r.has_value();
            return r ? app::ClientResult<void>{} : app::ClientResult<void>(std::unexpected(r.error()));
        },
        [this, gameId, state, result] {
            if (const auto& c = result->conflict) {
                emit saveConflict({{QStringLiteral("gameId"), gameId},
                                   {QStringLiteral("state"), state},
                                   {QStringLiteral("localAt"), static_cast<double>(c->local_at)},
                                   {QStringLiteral("serverAt"), static_cast<double>(c->server_at)},
                                   {QStringLiteral("device"), qs(c->device)}});
            }
            emit playEnded(gameId, result->ok);
        },
        true);
}

// Miniatura mogła przyjść z innego urządzenia, więc dekoduje ją es-imgdec, a okno dostaje jego wynik.
QString ClientCore::savePicture(const fs::path& picture) {
    std::error_code ec;
    const auto size = picture.empty() ? 0 : fs::file_size(picture, ec);
    const auto time = picture.empty() || ec ? fs::file_time_type{} : fs::last_write_time(picture, ec);
    if (picture.empty() || ec) {
        return {};
    }
    auto& [known_size, known_time, url] = save_pictures_[picture];
    if (known_size == size && known_time == time) {
        return url;
    }
    known_size = size;
    known_time = time;
    url.clear();
    const std::string bytes = app::picture_bytes(picture);
    if (bytes.empty()) {
        return {};
    }
    const fs::path dir = client_root_->data() / "images" / "podglad";
    const fs::path file = dir / ("zapis-" + crypto::to_hex(crypto::sha256(bytes)) + ".webp");
    if (!fs::exists(file, ec)) {
        imgdec::DecodeRequest request;
        request.orig_max = 1280;
        const fs::path exe =
            fs::path(QCoreApplication::applicationDirPath().toStdWString()) / "es-imgdec.exe";
        const auto img = imgdec::ImageDecoder(exe).decode(
            std::span(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()), request);  // NOLINT
        if (!img || img->variants.empty()) {
            return {};
        }
        const auto& out = img->variants.front().bytes;
        fs::create_directories(dir, ec);
        if (!app::write_atomic(file, {reinterpret_cast<const char*>(out.data()), out.size()})) {  // NOLINT
            return {};
        }
    }
    url = QUrl::fromLocalFile(QString::fromStdWString(file.wstring())).toString();
    return url;
}

void ClientCore::publishSaves(const QString& gameId, const QString& message) {
    if (!link_) {
        emit savesLoaded({{QStringLiteral("gameId"), gameId},
                          {QStringLiteral("message"), QStringLiteral("Brak połączenia z serwerem.")}});
        return;
    }
    ask(
        player_net_,
        [this, gameId, message](Link& l) {
            loadSaves(l, gameId, message);
            return true;
        },
        [](bool) {});
}

// W wątku sieci: pytanie serwera i dekodowanie miniatur.
void ClientCore::loadSaves(Link& l, const QString& gameId, const QString& message) {
    QVariantMap m{{QStringLiteral("gameId"), gameId}, {QStringLiteral("message"), message}};
    const auto v = viewOf(l.player_db, l.player, utf8(gameId));
    if (!v || !v->runtime) {
        m[QStringLiteral("message")] = v ? qs(v->problem) : describe(v.error());
        emit savesLoaded(m);
        return;
    }
    const auto saves = l.player.launcher->saves_of(*v->runtime);
    if (!saves) {
        m[QStringLiteral("message")] = describe(saves.error());
        emit savesLoaded(m);
        return;
    }
    QMetaObject::invokeMethod(
        this, [this, game = saves->game] { shown_saves_ = game; }, Qt::QueuedConnection);
    if (!app::SaveSync::supported(saves->game.family)) {
        m[QStringLiteral("message")] =
            app::SaveSync::synced(saves->game.family)
                ? QStringLiteral(
                      "Zapisy tej gry są osobne dla każdego gracza i trafiają na serwer, ale program "
                      "jeszcze nie pokazuje ich listy dla tego emulatora.")
                : QStringLiteral(
                      "Zapisy tego emulatora zostają tylko na tym komputerze i są wspólne dla graczy.");
        emit savesLoaded(m);
        return;
    }
    m[QStringLiteral("slot")] = saves->game.slot;
    QVariantList slots_list;
    for (const auto& s : saves->places) {
        slots_list.append(QVariantMap{{QStringLiteral("states"), static_cast<int>(s.states)},
                                      {QStringLiteral("at"), static_cast<double>(s.at)}});
    }
    m[QStringLiteral("slots")] = slots_list;
    const auto rows = [&](const std::vector<app::SavedState>& states, bool active) {
        QVariantList out;
        for (const app::SavedState& s : states) {
            QVariantList free;
            if (active) {
                for (const int n : app::free_state_numbers(saves->dir, s.name)) {
                    if (free.size() == 30) {
                        break;  // RetroArch ma 999 miejsc
                    }
                    free.append(n);
                }
            }
            out.append(QVariantMap{{QStringLiteral("name"), qs(s.name)},
                                   {QStringLiteral("number"), s.number.value_or(-1)},
                                   {QStringLiteral("at"), static_cast<double>(s.at)},
                                   {QStringLiteral("free"), free},
                                   {QStringLiteral("picture"), QString()}});
        }
        return out;
    };
    QVariantList states = rows(saves->states, true);
    m[QStringLiteral("trash")] = rows(saves->trash, false);
    QVariantList versions;
    for (const auto& w : saves->versions) {
        versions.append(QVariantMap{{QStringLiteral("kind"), qs(std::string(api::to_string(w.kind)))},
                                    {QStringLiteral("id"), QString::number(w.version.id)},
                                    {QStringLiteral("at"), static_cast<double>(w.version.saved_at)},
                                    {QStringLiteral("device"), qs(w.version.device)}});
    }
    m[QStringLiteral("versions")] = versions;
    m[QStringLiteral("states")] = states;
    emit savesLoaded(m);  // lista od razu, miniatury po dekodowaniu
    bool any = false;
    for (qsizetype i = 0; i < states.size(); ++i) {
        const QString picture = savePicture(saves->states[static_cast<std::size_t>(i)].picture);
        if (!picture.isEmpty()) {
            QVariantMap row = states[i].toMap();
            row[QStringLiteral("picture")] = picture;
            states[i] = row;
            any = true;
        }
    }
    if (any) {
        m[QStringLiteral("states")] = states;
        emit savesLoaded(m);
    }
}

void ClientCore::openSaves(const QString& gameId) {
    publishSaves(gameId, {});
}

void ClientCore::changeSaves(const QString& gameId, const QString& what, const QString& name,
                             const QString& value) {
    using What = app::SavesChange::What;
    static const std::map<QString, What> kWhat{{QStringLiteral("slot"), What::slot},
                                               {QStringLiteral("number"), What::number},
                                               {QStringLiteral("copy"), What::copy},
                                               {QStringLiteral("move"), What::move},
                                               {QStringLiteral("remove"), What::remove},
                                               {QStringLiteral("restore"), What::restore},
                                               {QStringLiteral("savesVersion"), What::version},
                                               {QStringLiteral("statesVersion"), What::version}};
    const auto known = kWhat.find(what);
    if (known == kWhat.end() || !link_) {
        return publishSaves(gameId, {});
    }
    app::SavesChange change;
    change.what = known->second;
    change.name = utf8(name);
    change.kind = what == QStringLiteral("statesVersion") ? api::SaveKind::states : api::SaveKind::saves;
    if (change.what == What::version) {
        change.version = value.toLongLong();
    } else {
        change.number = value.toInt();
    }
    if (playerJob()) {
        publishSaves(gameId, QStringLiteral("Zmiana zapisów zaczeka na koniec bieżącego zadania."));
    }
    exclusive([this, gameId, change] {
        const auto r = std::make_shared<app::ClientResult<void>>();
        const auto work = [this, gameId, change, r] {
            const auto v = viewOf(*job_db_, job_, utf8(gameId));
            *r = !v            ? std::unexpected(v.error())
                 : !v->runtime ? std::unexpected(app::ClientError{app::ClientErrc::protocol, v->problem})
                               : job_.launcher->change_saves(*v->runtime, change);
        };
        startJob({.work = work,
                  .done = [this, gameId, r] { publishSaves(gameId, *r ? QString() : describe(r->error())); },
                  .background = true});
    });
}

void ClientCore::openEmuSettings() {
    if (!link_) {
        publishEmuSettings(
            std::unexpected(app::ClientError{app::ClientErrc::network, "brak połączenia z serwerem"}));
        return;
    }
    ask(
        player_net_, [](Link& l) { return l.player.launcher->emu_settings(); },
        [this](const app::ClientResult<std::vector<app::Launcher::EmuSettings>>& all) {
            publishEmuSettings(all);
        });
}

void ClientCore::publishEmuSettings(const app::ClientResult<std::vector<app::Launcher::EmuSettings>>& all) {
    static const std::map<std::string, const char*> kNames{
        {"retroarch", "RetroArch"}, {"duckstation", "DuckStation"},
        {"pcsx2", "PCSX2"},         {"dolphin", "Dolphin"},
        {"ppsspp", "PPSSPP"},       {"rpcs3", "RPCS3"},
        {"vita3k", "Vita3K"},       {"ares", "ares"},
        {"flycast", "Flycast"},     {"melonds", "melonDS"},
        {"mgba", "mGBA"},           {"snes9x", "Snes9x"},
        {"xemu", "xemu"},           {"xenia", "Xenia"}};
    QVariantMap m;
    QVariantList items;
    if (!all) {
        m[QStringLiteral("message")] = describe(all.error());
    } else {
        for (const auto& e : *all) {
            const auto name = kNames.find(e.family);
            for (const auto& w : e.versions) {
                items.append(
                    QVariantMap{{QStringLiteral("family"), qs(e.family)},
                                {QStringLiteral("label"),
                                 name == kNames.end() ? qs(e.family) : QString::fromUtf8(name->second)},
                                {QStringLiteral("id"), QString::number(w.version.id)},
                                {QStringLiteral("at"), static_cast<double>(w.version.saved_at)},
                                {QStringLiteral("device"), qs(w.version.device)}});
            }
        }
    }
    m[QStringLiteral("items")] = items;
    emit emuSettingsLoaded(m);
}

void ClientCore::restoreEmuSettings(const QString& family, const QString& version) {
    if (!link_) {
        return;
    }
    exclusive([this, family, version] {
        const auto r = std::make_shared<app::ClientResult<void>>();
        startJob(
            {.work = [this, family, version,
                      r] { *r = job_.launcher->restore_emu_settings(utf8(family), version.toLongLong()); },
             .done =
                 [this, r] {
                     emit jobFinished(r->has_value(),
                                      *r ? QStringLiteral("Poprzednie ustawienia wrócą przy następnej grze.")
                                         : describe(r->error()));
                 },
             .background = true});
    });
}

void ClientCore::pullSaves() {
    if (!link_ || !online_ || asleep_ || playing_ || saves_pull_busy_) {
        return;
    }
    saves_pull_busy_ = true;
    // Błąd bez komunikatu: następna próba za 15 s, a uruchomienie gry i tak wymienia zapisy.
    ask(
        back_net_,
        [this](Link& l) {
            return l.back.launcher->pull_saves([this, &l] { return stopping_ || l.closed; }).has_value();
        },
        [this](bool) { saves_pull_busy_ = false; });
}

// Zapisy z gier bez połączenia i sprzed 6c-2.
void ClientCore::syncSaves() {
    exclusive([this] {
        if (!job_.launcher || !online_) {
            return;
        }
        struct Result {
            std::optional<decltype(job_.launcher->upload_saves({}))> sent;
            bool shown = false;
        };
        const auto result = std::make_shared<Result>();
        const auto work = [this, result] {
            result->sent = job_.launcher->upload_saves([&](const std::string& text) {
                result->shown = true;
                emit jobProgress(qs(text), 0, 0, QStringLiteral("items"), true);
            });
        };
        const auto done = [this, result] {
            const auto& sent = *result->sent;
            if (sent && sent->left > 0) {
                emit jobFinished(false,
                                 QStringLiteral("Zapisy %1 gier zostały tylko na tym komputerze. Szczegóły "
                                                "pokażę przy uruchomieniu gry.")
                                     .arg(sent->left));
            } else if (result->shown || (!sent && sent.error().code != app::ClientErrc::network)) {
                emit jobFinished(sent.has_value(),
                                 sent ? QStringLiteral("Zapisy gier są na serwerze.")
                                 : sent.error().code != app::ClientErrc::network
                                     ? describe(sent.error())
                                     : QStringLiteral("Zapisy gier wyślę po powrocie połączenia."));
            }
        };
        startJob({.work = work, .done = done, .background = true});
    });
}

}  // namespace es::ui
