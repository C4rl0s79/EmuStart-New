#include "es/ui/client_core.hpp"

#include "es/cli/app/account_prefs.hpp"
#include "es/cli/app/account_settings.hpp"
#include "es/cli/app/achievements.hpp"
#include "es/cli/app/collections.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/cli/infra/device_file.hpp"
#include "es/common/diag.hpp"
#include "es/common/path.hpp"
#include "es/crypto/ct.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/ui/library_model.hpp"
#include "es/update/self_update.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QLocale>
#include <QSet>
#include <QUrl>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <tuple>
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
QString describe(const app::ClientError& e) {
    switch (e.code) {
        case app::ClientErrc::network:
            return QStringLiteral("Serwer nie odpowiada. Sprawdź połączenie i spróbuj ponownie.");
        case app::ClientErrc::pin_mismatch:
            return QStringLiteral("Klucz serwera nie zgadza się z kodem rejestracji. Nie łączę się.");
        case app::ClientErrc::rejected:
            return QStringLiteral("Serwer odrzucił dane logowania albo urządzenie.");
        case app::ClientErrc::forbidden:
            return QStringLiteral("Serwer nie pozwala na to z tej sieci.");
        case app::ClientErrc::rate_limited:
            return QStringLiteral("Za dużo prób. Spróbuj za chwilę.");
        case app::ClientErrc::no_space:
            return QStringLiteral("Za mało miejsca na dysku.");
        case app::ClientErrc::cancelled:
            return QStringLiteral("Anulowano.");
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

constexpr auto kReconnectMax = std::chrono::minutes(5);
// Kopia preferencji konta w ustawieniach: wartości po przecinku, do pokazania bez połączenia.
constexpr const char* kLanguagesKey = "account.languages";
constexpr const char* kRegionsKey = "account.regions";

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
}

ClientCore::~ClientCore() {
    stopping_ = true;
    job_thread_.quit();
    job_thread_.wait();  // zadanie używa pól tego obiektu
    stopSeries();
    stopArt();
}

// Zapytania w toku wracają od razu z błędem, zamiast trzymać wątek do limitu czasu.
void ClientCore::stopArt() {
    if (art_) {
        art_api_->cancel();
        art_files_->cancel();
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
            QStringLiteral("offline"),
            QStringLiteral("Katalog programu nie nadaje się na dane klienta: ") + qs(opened.error().message));
        return;
    }
    client_root_ = std::make_unique<infra::ClientRoot>(std::move(*opened));
    auto db = infra::open_client_db(client_root_->data() / "client.sqlite");
    if (!db) {
        emit phaseChanged(QStringLiteral("offline"),
                          QStringLiteral("Nie da się otworzyć bazy klienta: ") + qs(db.error().message));
        return;
    }
    db_ = std::make_unique<db::Database>(std::move(*db));
    accounts_ = std::make_unique<infra::AccountStore>(*db_, client_root_->data());
    (void)accounts_->prune();
    const auto players = accounts_->list();
    const auto last = accounts_->active();
    if (!players || !last) {
        emit phaseChanged(QStringLiteral("offline"),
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
        emit phaseChanged(QStringLiteral("offline"),
                          QStringLiteral("Nie da się odczytać danych gracza: ") + qs(id.error().message));
        return;
    }
    client_root_->account = accounts_->folder(*id);
    cache_ = std::make_unique<infra::LibraryCache>(*db_);
    updates_ = std::make_unique<infra::UpdateStore>(*db_);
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
    }
    publishPlayer();
    publishSettings();
    publishArtSources();
    if (const auto matches = app::ArtSync::matches(*db_)) {
        emit artMatchesLoaded(*matches);
    }
    publishAchievements();
    publishGroups();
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
    });
    pending_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    pending_->setInterval(std::chrono::seconds(30));
    connect(pending_, &QTimer::timeout, this, &ClientCore::pollPending);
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
                                   [this](bool save, bool load) {
                                       game_menu_ = app::GameMenuAction::none;
                                       emit gameMenuChanged(QStringLiteral("menu") +
                                                            (save ? QStringLiteral(" save") : QString()) +
                                                            (load ? QStringLiteral(" load") : QString()));
                                   },
                               .close = [this] { emit gameMenuChanged(QString()); },
                               .action = [this] { return game_menu_.exchange(app::GameMenuAction::none); }});
    s.launcher->set_stopping([this] { return stopping_.load(); });
    s.installer->set_before_update([l = s.launcher.get()](const std::string& package) {
        return package.starts_with("gog:") ? l->keep_gog_saves(package) : app::ClientResult<void>{};
    });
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
    if (!id) {
        emit phaseChanged(
            QStringLiteral("enroll"),
            id.error().code == infra::DeviceFileErrc::missing
                ? QString()
                : QStringLiteral("Plik urządzenia jest z innego komputera albo uszkodzony. Zarejestruj "
                                 "urządzenie ponownie."));
        return;
    }
    if (!job_db_) {
        auto db = infra::open_client_db(client_root_->data() / "client.sqlite");
        if (!db) {
            emit phaseChanged(QStringLiteral("offline"),
                              QStringLiteral("Nie da się otworzyć bazy klienta: ") + qs(db.error().message));
            return;
        }
        job_db_ = std::make_unique<db::Database>(std::move(*db));
    }
    art_timer_->stop();
    stopSeries();
    stopArt();  // trzyma wskaźnik poprzedniej sesji
    prefs_.reset();
    session_ = std::make_unique<app::Session>(std::move(*id));
    Services now = makeServices(*db_);
    installer_ = std::move(now.installer);
    launcher_ = std::move(now.launcher);
    finalizer_ = std::move(now.finalizer);
    provisioner_ = std::move(now.provisioner);
    actions_ = std::move(now.actions);
    job_ = makeServices(*job_db_);
    job_updates_ = std::make_unique<infra::UpdateStore>(*job_db_);
    launcher_->recover();
    applyLanguages();
    sync_ = std::make_unique<app::LibrarySync>(*session_, *cache_);
    media_ = std::make_unique<app::MediaSync>(*session_, *db_, client_root_->data() / "images");
    scheduler_ = std::make_unique<app::UpdateScheduler>(*job_.installer, *job_updates_);
    approvals_ = std::make_unique<app::DeviceApprovals>(*session_);
    updater_ = std::make_unique<app::ClientUpdater>(*session_, root_);
    program_check_ = {};
    (void)installer_->recover();  // dziennik aktualizacji po awarii
    auto synced = sync_->sync();
    if (!synced) {
        emit phaseChanged(QStringLiteral("offline"),
                          synced.error().code == app::ClientErrc::pin_mismatch
                              ? QStringLiteral("To inny serwer niż ten, z którym połączono ten komputer. "
                                               "Jeśli serwer został zmieniony, otwórz Ustawienia i wybierz "
                                               "POŁĄCZ Z SERWEREM OD NOWA.")
                              : describe(synced.error()));
    } else {
        emit phaseChanged(QStringLiteral("ready"), {});
    }
    online_ = synced.has_value();
    if (const std::string login = session_->login(); !login.empty() && accounts_->rename(login)) {
        publishPlayer();
    }
    // Wymuszone: pierwsza publikacja (przed sesją) była bez okładek, a rewizja zwykle się nie zmienia; z tego
    // samego powodu pobieranie grafik trzeba uruchomić jawnie.
    publishInstalled();
    publishLibrary(true);
    reconnect_ = reconnect_base_;
    pump_->start();
    hourly_->start();
    admin_ = true;  // nowe urządzenie może należeć do administratora
    pending_->start();
    catch_up_ = !synced;
    if (synced) {
        catchUp();
    }
}

void ClientCore::syncPreferences() {
    auto prefs = app::sync_preferences(*session_, strings(QLocale::system().uiLanguages()));
    if (!prefs) {
        return;  // zostają języki z ostatniego połączenia
    }
    prefs_ = std::move(*prefs);
    (void)updates_->set_setting(kLanguagesKey, joined(prefs_->rom_languages));
    (void)updates_->set_setting(kRegionsKey, joined(prefs_->rom_regions));
    applyLanguages();
    publishSettings();
}

void ClientCore::applyLanguages() {
    const auto saved = updates_->setting(kLanguagesKey);
    const QStringList list = saved && *saved ? qs(**saved).split(QLatin1Char(','), Qt::SkipEmptyParts)
                                             : QLocale::system().uiLanguages();
    const auto languages = strings(list);
    languages_ = saved && *saved ? languages : app::player_languages(languages);
    actions_->set_languages(languages_);  // `job_.actions` dostaje je przed zadaniem
}

// Języki i kolejność regionów są na koncie, więc zmiana wymaga serwera.
void ClientCore::setPreference(const std::string& key, const QString& value) {
    const auto list = strings(value.split(QLatin1Char(','), Qt::SkipEmptyParts));
    if (!prefs_ || list.empty()) {
        publishSettings();  // ekran pokazał już nową wartość
        return;
    }
    api::AccountPreferences next = *prefs_;
    (key == kLanguagesKey ? next.rom_languages : next.rom_regions) = list;
    if (auto r = app::save_preferences(*session_, next); !r) {
        publishSettings();
        emit jobFinished(false, describe(r.error()));
        return;
    }
    prefs_ = std::move(next);
    (void)updates_->set_setting(key, joined(list));
    applyLanguages();
    publishSettings();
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
    m.insert(QStringLiteral("deck"), get("deck.enabled", "0"));
    m.insert(QStringLiteral("deckLayout"), get("deck.layout", ""));
    m.insert(QStringLiteral("artSize"), get("look.art_size", "1"));
    m.insert(QStringLiteral("show"), get("library.show", "all"));
    m.insert(QStringLiteral("hidden"), get("library.hidden", ""));
    m.insert(QStringLiteral("hide"), get("library.hide", "beta,demo,prototype,program,pirate,bad_dump"));
    m.insert(QStringLiteral("hiddenSeries"), get("library.hidden_series", ""));
    m.insert(QStringLiteral("sort"), get("library.sort", "title"));
    m.insert(QStringLiteral("filters"), get("library.filters", ""));
    m.insert(QStringLiteral("languages"), get(kLanguagesKey, ""));
    m.insert(QStringLiteral("pads"), get("pads.order", ""));
    m.insert(QStringLiteral("hardcore"), get("achievements.hardcore", "0"));
    m.insert(QStringLiteral("xeniaFull"), get("xenia.full_version", "0"));
    m.insert(QStringLiteral("regions"), get(kRegionsKey, "USA,World,Europe,Japan"));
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
                        {QStringLiteral("secretLabel"), qs(std::string(s.secret_label))},
                        {QStringLiteral("ready"), keys_ && keys_->contains(app::art_key_name(s.provider))},
                        {QStringLiteral("message"), here ? message : QString()},
                        {QStringLiteral("failed"), here && failed}});
    }
    emit artSourcesLoaded(out);
}

void ClientCore::setArtKey(const QString& provider, const QString& key) {
    const auto id = api::parse<api::ArtProvider>(utf8(provider));
    if (!id || !keys_) {
        publishArtSources(provider, QStringLiteral("Nie da się otworzyć pliku kluczy na tym komputerze."),
                          true);
        return;
    }
    net::PublicHttpsOptions o;
    o.allowed_hosts = app::art_key_hosts();
    o.timeout = std::chrono::seconds(10);
    o.max_response_bytes = std::size_t{1} << 20U;
    o.max_redirects = 0;  // klucz nie idzie za przekierowaniem
    net::PublicHttpsClient http(std::move(o));
    const auto r = app::check_and_save_key(*keys_, *id, utf8(key.trimmed()),
                                           [&](const net::PublicRequest& q) { return http.send(q); });
    QString message;
    switch (r) {
        case app::KeyCheck::saved:
            message = QStringLiteral("Klucz działa i jest zapisany.");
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
    }
}

void ClientCore::publishAchievements(const QString& message, bool failed) {
    const auto account = keys_ ? app::ra_account(*keys_) : std::nullopt;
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
    net::PublicHttpsOptions o;
    o.allowed_hosts = {std::string(app::kRaHost)};
    o.timeout = std::chrono::seconds(10);
    o.max_response_bytes = std::size_t{1} << 20U;
    o.max_redirects = 0;  // hasło nie idzie za przekierowaniem
    net::PublicHttpsClient http(std::move(o));
    QString message;
    switch (app::ra_login(*keys_, utf8(user), utf8(password),
                          [&](const net::PublicRequest& q) { return http.send(q); })) {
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
    bool ok = false;
    for (const app::RaFound& f : app::ra_found(client_root_->root / "emulators")) {
        if (keys_ && f.family == utf8(family)) {
            ok = app::ra_save(*keys_, f.account);
        }
    }
    publishAchievements(ok ? QString() : QStringLiteral("Nie udało się przejąć konta z emulatora."), !ok);
}

void ClientCore::raLogout() {
    const bool ok = keys_ && app::ra_logout(*keys_);
    exclusive([this] {
        if (launcher_) {
            launcher_->recover();  // konto po nieudanym przywróceniu
        }
    });
    publishAchievements(ok ? QString() : QStringLiteral("Nie udało się wylogować."), !ok);
}

void ClientCore::removeArtKey(const QString& provider) {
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
                      ok ? QStringLiteral("Klucz usunięty z tego komputera.")
                         : QStringLiteral("Nie udało się usunąć klucza."),
                      !ok);
}

void ClientCore::chooseArt(const QString& gameId, const QString& kind, bool animated, const QString& provider,
                           const QString& ref) {
    const auto k = api::parse<api::MediaKind>(utf8(kind));
    const auto p = api::parse<api::ArtProvider>(utf8(provider));
    if (!k || (!ref.isEmpty() && (!p || !app::art_url(*p, utf8(ref))))) {
        return;
    }
    if (!session_ || !online_) {
        emit jobFinished(false,
                         QStringLiteral("Bez połączenia z serwerem nie da się zapisać wyboru grafiki."));
        return;
    }
    const auto r = app::ArtSync::choose(
        *session_, *db_, {utf8(gameId), *k, animated, ref.isEmpty() ? std::nullopt : p, utf8(ref), true});
    if (!r) {
        emit jobFinished(false, describe(r.error()));
        return;
    }
    art_chosen_ = true;
    publishLibrary(true);
    restartArt();
    emit jobFinished(true,
                     animated && !ref.isEmpty()
                         ? QStringLiteral("Wybór zapisany. Animacja zagra w bibliotece, gdy się przygotuje.")
                         : QString());
}

void ClientCore::rememberArt(const app::ArtSync::Matches& changed) {
    for (const auto& [key, match] : changed) {
        if (const auto r = app::ArtSync::remember(*db_, key.first, key.second, match); !r) {
            emit jobFinished(false, describe(r.error()));
            return;
        }
    }
    if (session_ && online_) {
        restartArt();
    }
}

namespace {

// Poza folderami, które mają własne sprawdzenie. Ta sama reguła dla wyboru gracza i wartości z serwera.
bool valid_setting(const std::string& k, const std::string& v) {
    static const std::array<std::pair<const char*, std::array<std::string_view, 6>>, 12> kAllowed{{
        {"profile", {"desktop", "tv", "desktop"}},
        {"updates.check_interval", {"daily", "weekly", "daily"}},
        {"updates.apply_policy", {"ask", "auto", "ask"}},
        // shortcut: wybór rozmiaru logo tylko do oceny przez użytkownika (5c-21); po wyborze zostaje jeden
        // rozmiar.
        {"tv.logo_size", {"small", "medium", "large"}},
        {"look.animations", {"0", "1", "0"}},
        {"look.series_desktop", {"picture", "logo", "picture"}},
        {"look.series_tv", {"picture", "logo", "picture"}},
        {"library.show", {"all", "installed", "missing", "played", "unplayed"}},
        {"library.sort", {"title", "new", "old", "recent", "time", "size"}},
        {"achievements.hardcore", {"0", "1", "0"}},
        {"deck.enabled", {"0", "1", "0"}},
        {"xenia.full_version", {"0", "1", "0"}},
    }};
    const auto number = [&v] { return QString::fromStdString(v).toDouble(); };
    return k == "library.hidden" || k == "library.hide" ||
           (k == "look.art_size" && v.size() <= 8 && number() >= 0.7 && number() <= 2.2) ||
           ((k == "pads.order" || k == "library.filters") && v.size() <= 64U * 1024U) ||
           ((k == "library.hidden_series" || k == "deck.layout") && v.size() <= 1024U * 1024U) ||
           std::ranges::any_of(kAllowed, [&](const auto& e) {
               return k == e.first && !v.empty() && std::ranges::find(e.second, v) != e.second.end();
           });
}

}  // namespace

void ClientCore::syncSettings() {
    if (!session_ || !online_) {
        return;  // zmiany czekają w bazie
    }
    const auto changed = app::sync_settings(*session_, *db_, valid_setting);
    if (!changed) {
        artFailed(changed.error().message);
    } else if (*changed) {
        publishSettings();
    }
}

void ClientCore::setSetting(const QString& key, const QString& value) {
    const std::string k = utf8(key);
    if (k == kLanguagesKey || k == kRegionsKey) {
        setPreference(k, value);
        return;
    }
    std::string v = utf8(value);
    const bool folder = k == app::kGamesDirKey || k == app::kRomsDirKey;
    if (folder) {
        const auto dir = infra::ClientRoot::check(common::path_of(v));
        if (!dir) {
            emit updatesChecked(QStringLiteral("Tego folderu nie da się użyć: ") + qs(dir.error().message));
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
            *run = scheduler_->run_if_due(now, force);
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
            QString s = r.applied.empty() && r.pending.empty()
                            ? QStringLiteral("Wszystko aktualne.")
                            : QStringLiteral("Zaktualizowano: %1, czeka na decyzję: %2.")
                                  .arg(r.applied.size())
                                  .arg(r.pending.size());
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

void ClientCore::checkProgram(bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!updater_ || (!force && now < program_check_)) {
        return;
    }
    auto found = updater_->check();
    if (!found) {
        common::diag::line("nowa wersja programu: " + found.error().message);
        if (force && found.error().code == app::ClientErrc::protocol) {
            emit jobFinished(false, describe(found.error()));
        }
        return;  // następna próba za godzinę
    }
    program_check_ = now + std::chrono::hours(24);
    release_ = std::move(*found);
    emit programUpdateFound(release_ ? qs(release_->version) : QString(),
                            release_ ? static_cast<double>(release_->size) : 0.0);
}

void ClientCore::installProgram(const QStringList& args) {
    if (!updater_ || !release_) {
        return;
    }
    const QString title = QStringLiteral("Pobieranie nowej wersji programu");
    if (playerJob()) {
        emit jobFinished(true, QStringLiteral("W kolejce: %1. Zacznie się po bieżącym zadaniu.").arg(title));
    } else {
        cancel_ = false;
        emit jobProgress(title, 0, static_cast<double>(release_->size), QStringLiteral("bytes"));
    }
    exclusive([this, args, title, release = *release_] {
        const auto r = std::make_shared<std::optional<decltype(updater_->download(release, {}, {}, {}))>>();
        const auto work = [this, title, release, r] {
            app::ClientUpdater updater(*session_, root_);  // `updater_` w tym czasie może pytać o wersję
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
    if (playing_) {
        return;
    }
    if (!approvals_ || !admin_ || session_->offline()) {  // pytanie wyłączonego serwera blokuje wątek
        return;
    }
    auto list = approvals_->list();
    if (!list) {
        return;  // serwer niedostępny: następna próba za 30 s
    }
    if (!*list) {
        admin_ = false;  // 403: nie admin albo strefa publiczna
        pending_->stop();
        return;
    }
    QVariantList out;
    for (const api::EnrollRequestInfo& r : **list) {
        QVariantMap m;
        m.insert(QStringLiteral("id"), QVariant::fromValue<qint64>(r.id));
        m.insert(QStringLiteral("login"), qs(r.login));
        m.insert(QStringLiteral("deviceName"), qs(r.device_name));
        out.push_back(m);
    }
    emit pendingDevices(out);
}

void ClientCore::decideDevice(qint64 requestId, bool allow) {
    if (approvals_) {
        if (auto r = approvals_->decide(requestId, allow); !r) {
            emit jobFinished(false, describe(r.error()));
        }
    }
    pollPending();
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
    published_rev_ = *rev;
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
    if (changed && !force) {
        syncMedia();
        syncArt();
    }
}

void ClientCore::queueLogos(const std::vector<api::LibraryItem>& items) {
    const bool running = !logo_queue_.empty();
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
    if (!running && !logo_queue_.empty()) {
        QTimer::singleShot(0, this, &ClientCore::logoSlice);
    }
    if (own_new) {
        emit logosLoaded(logos_);
    }
}

void ClientCore::logoSlice() {
    if (resting(&ClientCore::logoSlice)) {
        return;
    }
    if (logo_queue_.empty()) {
        return;
    }
    if (!logo_http_) {
        net::PublicHttpsOptions o;
        o.allowed_hosts = {std::string(app::kSystemLogoHost)};
        o.timeout = std::chrono::seconds(10);
        o.max_response_bytes = std::size_t{1} << 20U;
        o.keep_alive = true;
        logo_http_ = std::make_unique<net::PublicHttpsClient>(std::move(o));
    }
    const app::SystemLogo& logo = *logo_queue_.back();
    bool offline = false;
    const bool ok =
        app::fetch_system_logo(logo, client_root_->data() / "images",
                               [this, &offline](const std::string& url) -> std::optional<std::string> {
                                   net::PublicRequest request;
                                   request.url = url;
                                   auto res = logo_http_->send(request);
                                   offline = !res;
                                   if (!res || res->result_int() != 200) {
                                       return std::nullopt;
                                   }
                                   return std::move(res->body());
                               });
    if (ok) {
        const QString tint = logo.tint.empty() ? QString() : u'/' + qs(std::string(logo.tint));
        logos_.insert(qs(std::string(logo.key)), qs(std::string(logo.sha256)) + tint);
        logo_queue_.pop_back();
    } else if (!offline) {  // jeden zły plik nie zatrzymuje pozostałych
        artFailed("logo " + std::string(logo.key) + ": brak pliku albo inna zawartość");
        logo_queue_.pop_back();
    } else {
        logo_queue_.clear();  // bez internetu nie próbujemy kolejnych: widać nazwy platform
    }
    if (logo_queue_.empty()) {
        emit logosLoaded(logos_);
        return;
    }
    QTimer::singleShot(0, this, &ClientCore::logoSlice);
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
    if (!session_ || !online_ || series_art_total_ > 0) {
        return;
    }
    if (const auto r = series_art_->refresh(*session_); !r) {
        artFailed(r.error().message);
        return;
    }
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
    if (series_art_total_ == 0) {
        return;
    }
    if (media_running_ || runtime_running_) {
        QTimer::singleShot(std::chrono::seconds(5), this, &ClientCore::seriesArtSlice);
        return;
    }
    const fs::path exe = fs::path(QCoreApplication::applicationDirPath().toStdWString()) / "es-imgdec.exe";
    const auto got =
        session_ && online_ && !series_art_queue_.empty()
            ? series_art_->fetch(*session_, series_art_queue_.back(),
                                 [&exe](std::span<const std::uint8_t> b, const imgdec::DecodeRequest& r) {
                                     return imgdec::ImageDecoder(exe).decode(b, r);
                                 })
            : std::unexpected(app::ClientError{});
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
    if (!media_ || media_running_) {
        return;
    }
    // Raz na uruchomienie (5c-20): serwer zapomina, co urządzenie ma, i planuje od zera; pliki obecne na
    // dysku tylko się zgłaszają, brakujące (zgubiona baza, ręcznie usunięte) pobierają się ponownie.
    if (!media_resynced_ && media_->forget()) {
        media_resynced_ = true;
    }
    auto items = media_->plan();
    if (!items || items->empty()) {
        return;  // serwer niedostępny albo nic do pobrania: bez komunikatu (biblioteka działa offline)
    }
    media_queue_ = std::move(*items);
    media_pos_ = media_done_ = media_reported_ = media_downloaded_ = 0;
    media_rounds_ = 0;
    media_running_ = true;
    emit jobProgress(QStringLiteral("Pobieranie grafik"), 0, static_cast<double>(media_queue_.size()),
                     QStringLiteral("items"), true);
    QTimer::singleShot(0, this, &ClientCore::mediaSlice);
}

void ClientCore::mediaSlice() {
    if (resting(&ClientCore::mediaSlice)) {
        return;
    }
    // Porcja na jeden przebieg pętli zdarzeń: polecenia z UI (GRAJ, ZAINSTALUJ) wchodzą między porcje.
    constexpr std::size_t kSlice = 25;
    constexpr int kMaxRounds = 100;
    if (!media_running_) {
        return;
    }
    const QString title = QStringLiteral("Pobieranie grafik");
    const auto finish = [this](bool ok, const QString& message) {
        media_running_ = false;
        media_queue_.clear();
        emit jobFinished(ok, message);
        if (media_downloaded_ > 0) {
            publishLibrary(true);
        }
        startRuntime();
    };
    const std::size_t n = std::min(kSlice, media_queue_.size() - media_pos_);
    auto batch = media_->fetch(std::span(media_queue_).subspan(media_pos_, n));
    if (!batch) {
        finish(false, describe(batch.error()));
        return;
    }
    media_pos_ += batch->done;
    media_done_ += batch->done;
    media_reported_ += batch->reported;
    media_downloaded_ += batch->downloaded;
    const std::size_t total = media_done_ + (media_queue_.size() - media_pos_);
    emit jobProgress(title, static_cast<double>(media_done_), static_cast<double>(total),
                     QStringLiteral("items"), true);
    if (batch->limited) {
        if (batch->downloaded > 0) {
            publishLibrary(true);  // pobrane okładki widać od razu, nie dopiero po całości
        }
        QTimer::singleShot(std::chrono::seconds(5), this, &ClientCore::mediaSlice);
        return;
    }
    if (media_pos_ < media_queue_.size()) {
        QTimer::singleShot(0, this, &ClientCore::mediaSlice);
        return;
    }
    // Koniec planu: następny plan (powyżej limitu), chyba że runda nic nie zgłosiła (pozostałe niedostępne).
    if (media_reported_ == 0 || ++media_rounds_ >= kMaxRounds) {
        finish(true, {});
        return;
    }
    auto items = media_->plan();
    if (!items || items->empty()) {
        finish(true, {});
        return;
    }
    media_queue_ = std::move(*items);
    media_pos_ = 0;
    media_reported_ = 0;
    QTimer::singleShot(0, this, &ClientCore::mediaSlice);
}

// Grafika sklepu, chyba że gracz wybrał inną albo dostawca ma pierwszeństwo; bez niej grafika od dostawcy.
std::map<std::string, std::string> ClientCore::pictures(api::MediaKind kind) {
    std::map<std::string, std::string> out;
    if (media_) {
        out = media_->images(kind == api::MediaKind::hero ? "background" : api::to_string(kind))
                  .value_or(std::map<std::string, std::string>{});
    }
    if (const auto art = app::ArtSync::pictures(*db_, kind)) {
        for (const auto& [target, picture] : *art) {
            if (picture.manual || !out.contains(target) || app::replaces_store(target, kind)) {
                out.insert_or_assign(target, picture.sha256);
            }
        }
    }
    return out;
}

// Po zmianie klucza: trwająca praca trzyma jego kopię, a przerwa po limicie dotyczyła poprzedniego.
void ClientCore::restartArt() {
    art_resume_ = {};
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
    if (!session_ || !online_) {
        return;  // zmiany czekają w bazie
    }
    const auto changed = app::sync_collections(*session_, *db_);
    if (!changed) {
        artFailed(changed.error().message);
    } else if (*changed) {
        publishGroups();
    }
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

void ClientCore::syncArt() {
    if (session_ && !art_timer_->isActive()) {
        series_due_ = true;
        art_over_ = false;
        art_timer_->start(0);
    }
}

void ClientCore::stopSeries() {
    series_stop_ = true;
    if (series_http_) {
        series_http_->cancel();
    }
    if (series_result_.valid()) {
        series_result_.wait();
        series_result_ = {};
    }
    series_.reset();
    series_http_.reset();
    series_stop_ = false;
}

bool ClientCore::startSeries() {
    net::PublicHttpsOptions o;
    o.allowed_hosts = {"id.twitch.tv", "api.igdb.com", std::string(app::kWikidataHost)};
    o.timeout = std::chrono::seconds(20);
    o.total_timeout = std::chrono::seconds(30);
    o.max_response_bytes = std::size_t{16} << 20U;
    o.max_redirects = 0;  // klucz nie idzie za przekierowaniem
    series_http_ = std::make_shared<net::PublicHttpsClient>(std::move(o));
    const app::ArtSend send =
        [this, http = series_http_](const net::PublicRequest& q) -> net::NetResult<net::Response> {
        if (series_stop_) {
            return std::unexpected(net::NetError{});
        }
        return http->send(q);
    };
    app::IgdbQuery query;
    if (keys_) {
        if (const auto key = keys_->get(app::art_key_name(api::ArtProvider::igdb))) {
            query = app::igdb(*key, send);
        }
    }
    series_ = std::make_unique<app::SeriesSync>(*session_, *db_, static_cast<bool>(query),
                                                [] { return QDateTime::currentMSecsSinceEpoch(); });
    series_ask_ = [query, send](const std::vector<app::SeriesGame>& games) {
        return app::recognise_series(query, send, games);
    };
    const auto work = series_->begin();
    if (!work) {
        artFailed(work.error().message);
    }
    syncCollections();
    publishGroups();  // `begin` odbiera też serie z innych urządzeń
    if (!work || !*work) {
        series_.reset();
        return false;
    }
    return true;
}

bool ClientCore::seriesSlice() {
    if (!series_ && !std::exchange(series_due_, false)) {
        return false;
    }
    if (!series_ && !startSeries()) {
        return false;
    }
    if (series_result_.valid()) {
        if (series_result_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return true;
        }
        const app::SeriesResult found = series_result_.get();
        bool go_on = true;
        if (found) {
            const auto saved = series_->save(*found);
            go_on = saved.has_value();
            if (!saved) {
                artFailed(saved.error().message);
            } else {
                publishGroups();
            }
        } else if (found.error().why == app::ArtFail::Why::rejected) {
            go_on = false;
            publishArtSources(QStringLiteral("igdb"),
                              QStringLiteral("Serwis nie przyjmuje już tego klucza. Wpisz nowy."), true);
        } else {
            artFailed("serie gier: IGDB nie odpowiada");
            go_on = series_->skip();
        }
        if (!go_on) {
            series_.reset();  // reszta za godzinę
            if (!art_) {
                emit jobFinished(true, {});
            }
            return false;
        }
    }
    auto games = series_->batch();
    if (games.empty()) {
        series_.reset();
        if (!art_) {
            emit jobFinished(true, {});
        }
        return false;
    }
    if (!art_) {
        showArtProgress();
    }
    series_result_ = std::async(std::launch::async, series_ask_, std::move(games));
    return true;
}

bool ClientCore::startArt() {
    constexpr std::size_t kSearches = 12;
    constexpr std::size_t kDownloads = 6;
    const auto client = [](std::vector<std::string> hosts, std::chrono::seconds timeout, std::size_t max,
                           std::size_t connections) {
        net::PublicHttpsOptions o;
        o.max_connections = connections;
        o.allowed_hosts = std::move(hosts);
        o.timeout = timeout;
        o.max_response_bytes = max;
        o.max_redirects = 0;  // klucz nie idzie za przekierowaniem
        o.total_timeout = 3 * timeout;
        o.min_interval = std::chrono::milliseconds(100);
        return std::make_unique<net::PublicHttpsClient>(std::move(o));
    };
    art_api_ = client(app::art_key_hosts(), std::chrono::seconds(10), std::size_t{16} << 20U, kSearches);
    art_files_ = client(app::art_file_hosts(), std::chrono::seconds(20), std::size_t{32} << 20U, kDownloads);
    app::ArtSync::Options o;
    o.searches = kSearches;
    o.downloads = kDownloads;
    o.providers = app::art_providers(
        keys_ ? &*keys_ : nullptr, [this](const net::PublicRequest& q) { return art_api_->send(q); },
        client_root_->data() / "libretro", 100);
    o.download = [this](const net::PublicRequest& q) { return art_files_->send(q); };
    const fs::path exe = fs::path(QCoreApplication::applicationDirPath().toStdWString()) / "es-imgdec.exe";
    o.decode = [exe](std::span<const std::uint8_t> bytes, const imgdec::DecodeRequest& request) {
        return imgdec::ImageDecoder(exe).decode(bytes, request);
    };
    o.now = [] { return QDateTime::currentMSecsSinceEpoch(); };
    art_ = std::make_unique<app::ArtSync>(*session_, *db_, client_root_->data() / "images", std::move(o));
    const auto work = art_->begin();
    if (!work) {
        artFailed(work.error().message);
    }
    if (!work || !*work) {
        stopArt();
        return false;
    }
    return true;
}

void ClientCore::artSlice() {
    if (resting(&ClientCore::artSlice)) {
        return;
    }
    if (!session_ || !online_) {
        stopSeries();
        stopArt();
        return;
    }
    if (media_running_ || runtime_running_) {
        art_timer_->start(std::chrono::seconds(5));
        return;
    }
    const bool series = seriesSlice();
    if (!art_ && (art_over_ || !startArt())) {
        art_over_ = art_over_ || series;
        art_chosen_ = false;
        if (series) {
            art_timer_->start(std::chrono::milliseconds(500));
        }
        return;
    }
    if (series && std::chrono::steady_clock::now() < art_resume_) {
        art_timer_->start(std::chrono::milliseconds(500));
        return;
    }
    const std::size_t before = art_->downloaded();
    const auto p = art_->next();
    if (p && p->rejected) {
        const QString id = qs(std::string(api::to_string(*p->rejected)));
        publishArtSources(id, QStringLiteral("Serwis nie przyjmuje już tego klucza. Wpisz nowy."), true);
    }
    if (!p) {
        artFailed(p.error().message);
    }
    const bool over = !p || p->done;
    // Nowe grafiki widać w trakcie, co 25, a nie dopiero po całej bibliotece.
    if (art_->downloaded() / 25 != before / 25 || (over && art_->downloaded() % 25 != 0) ||
        (art_chosen_ && art_->files_settled())) {
        art_chosen_ = false;
        publishLibrary(true);
    }
    if (over) {
        stopArt();
        emit jobFinished(true, {});  // błąd sieci: następna próba za godzinę
        art_chosen_ = false;
        art_over_ = series;
        if (series) {
            art_timer_->start(0);
        }
        return;
    }
    if (series) {  // przerwa dostawcy grafik nie zatrzymuje serii
        art_resume_ = std::chrono::steady_clock::now() + p->wait;
        showArtProgress();
        art_timer_->start(0);
        return;
    }
    if (p->wait.count() > 0) {
        emit jobFinished(true, {});  // limit dostawcy: pasek znika do wznowienia
    } else {
        showArtProgress();
    }
    art_timer_->start(p->wait);
}

// Jeden licznik na obie prace: tytuł zmieniany w trakcie zerowałby szacowany czas.
void ClientCore::showArtProgress() {
    if (series_art_total_ > 0) {
        emit jobProgress(QStringLiteral("Pobieranie ilustracji serii"),
                         static_cast<double>(series_art_total_ - series_art_queue_.size()),
                         static_cast<double>(series_art_total_), QStringLiteral("items"), true);
        return;
    }
    const std::size_t done = (art_ ? art_->position() : 0) + (series_ ? series_->position() : 0);
    const std::size_t total = (art_ ? art_->total() : 0) + (series_ ? series_->total() : 0);
    emit jobProgress(!series_ && art_ && art_->extras() ? QStringLiteral("Szukanie dodatkowych grafik w iiDB")
                     : !series_                         ? QStringLiteral("Szukanie brakujących grafik")
                     : art_                             ? QStringLiteral("Szukanie grafik i serii gier")
                                                        : QStringLiteral("Rozpoznawanie serii gier"),
                     static_cast<double>(done), static_cast<double>(total), QStringLiteral("items"), true);
}

void ClientCore::startRuntime() {
    if (!provisioner_ || runtime_running_ || media_running_) {
        return;  // po grafikach wywoła ją ich zakończenie
    }
    auto items = provisioner_->missing();
    if (!items || items->empty()) {
        return;  // serwer niedostępny (następna próba za godzinę) albo wszystko jest
    }
    runtime_queue_ = std::move(*items);
    runtime_pos_ = runtime_failed_ = 0;
    runtime_done_ = runtime_total_ = runtime_no_space_ = 0;
    for (const api::RuntimePackage& p : runtime_queue_) {
        runtime_total_ += static_cast<double>(p.size);
    }
    runtime_running_ = true;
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
                          .arg(runtime_no_space_ / (1024.0 * 1024.0), 0, 'f', 0);
        } else if (runtime_failed_ > 0) {
            message = QStringLiteral("Nie udało się zainstalować emulatorów: %1. Ponowię za godzinę.")
                          .arg(runtime_failed_);
        }
        emit jobFinished(runtime_no_space_ == 0 && runtime_failed_ == 0, message);
        return;
    }
    const auto r = std::make_shared<std::optional<app::ClientResult<void>>>();
    const api::RuntimePackage p = runtime_queue_[runtime_pos_];
    const auto work = [this, r, p, before = runtime_done_, total = runtime_total_] {
        auto last = std::chrono::steady_clock::time_point{};
        app::InstallOptions o;
        o.pause = [this] { return yield_ || stopping_; };
        o.progress = [&](std::uint64_t done, std::uint64_t) {
            const auto now = std::chrono::steady_clock::now();
            if (now - last >= std::chrono::milliseconds(250)) {
                last = now;
                emit jobProgress(QStringLiteral("Emulatory i BIOS-y"), before + static_cast<double>(done),
                                 total, QStringLiteral("bytes"), true);
            }
        };
        *r = job_.provisioner->install(p.package, o);
    };
    const auto done = [this, r, p] {
        if (!runtime_running_ || stopping_) {
            return;
        }
        const auto code = **r ? std::nullopt : std::optional((*r)->error().code);
        if (code == app::ClientErrc::network) {
            runtime_running_ = false;  // serwer niedostępny: stan zostaje, następna próba za godzinę
            emit jobFinished(true, {});
            return;
        }
        if (code != app::ClientErrc::paused) {
            if (code == app::ClientErrc::no_space) {
                runtime_no_space_ += static_cast<double>(p.size);
            } else if (code) {
                ++runtime_failed_;
            }
            runtime_done_ += static_cast<double>(p.size);
            ++runtime_pos_;
            emit jobProgress(QStringLiteral("Emulatory i BIOS-y"), runtime_done_, runtime_total_,
                             QStringLiteral("bytes"), true);
        }
        exclusive([this] { runtimeSlice(); });  // za poleceniami gracza, które już czekają
    };
    startJob({.work = work, .done = done, .background = true});
}

// Zaległości wobec serwera; bez połączenia czekają na nie do `pumpEvents`, bo każde pytanie blokuje wątek.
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
    pollPending();
}

void ClientCore::setOnline(bool online) {
    if (online == online_) {
        return;
    }
    online_ = online;
    emit phaseChanged(online ? QStringLiteral("ready") : QStringLiteral("offline"),
                      online ? QString() : describe({app::ClientErrc::network, {}}));
    publishLibrary(true);
    if (online && !catch_up_) {  // inaczej zrobi to `catchUp`
        syncSaves();
    }
}

void ClientCore::pumpEvents() {
    if (!session_ || playing_) {
        return;
    }
    if (!events_) {
        if (std::chrono::steady_clock::now() < next_connect_) {
            return;
        }
        const auto& id = session_->identity();
        std::vector<net::Endpoint> eps;
        for (const auto& e : id.endpoints) {
            eps.push_back({e.host, e.port, e.ca});
        }
        auto token = session_->access_token();
        auto ev = std::make_unique<net::EventsClient>(std::move(eps), id.spki_sha256, id.host);
        bool unreachable = !token && token.error().code == app::ClientErrc::network;
        if (token) {
            if (auto r = ev->connect(*token)) {
                events_ = std::move(ev);
            } else {
                unreachable =
                    r.error().code == net::NetErrc::unreachable || r.error().code == net::NetErrc::timeout;
            }
        }
        if (!events_) {
            // Od końca próby: nieudana trwa dziesiątki sekund, a na tym samym wątku czekają polecenia gracza.
            next_connect_ = std::chrono::steady_clock::now() + reconnect_;
            reconnect_ = std::min<std::chrono::milliseconds>(reconnect_ * 2, kReconnectMax);
            if (unreachable) {
                setOnline(false);
            }
            return;
        }
        reconnect_ = reconnect_base_;
        next_connect_ = std::chrono::steady_clock::now() + reconnect_base_;
        setOnline(true);
        if (catch_up_) {
            catchUp();
        }
    }
    // Kilka ramek na takt, bez czekania: wątek roboczy obsługuje też polecenia z UI.
    for (int i = 0; i < 16; ++i) {
        auto r = app::pump_event(*events_, *sync_, std::chrono::milliseconds(1));
        if (!r) {
            events_.reset();  // ponowne połączenie za `reconnect_base_`; `hello` dogoni bibliotekę
            bool revoked = r.error().code == app::ClientErrc::rejected;
            if (r.error().code == app::ClientErrc::token_expired) {
                // 4001 (docs/api/events.md): nowy token; dopiero 401 z `/auth/token` znaczy unieważnienie.
                auto fresh = session_->refresh(std::nullopt);
                revoked = !fresh && fresh.error().code == app::ClientErrc::rejected;
            }
            if (revoked) {
                endSession(kRevoked);
            }
            break;
        }
        if (*r == app::EventsState::revoked) {
            endSession(kRevoked);
            break;
        }
    }
    publishLibrary();
}

// Koniec pracy z serwerem do ponownej rejestracji (timery stoją, bez zapytań starym tokenem).
void ClientCore::endSession(const QString& message) {
    events_.reset();
    media_running_ = false;  // porcja grafik w kolejce kończy się bez pobierania
    media_queue_.clear();
    art_timer_->stop();
    stopSeries();
    stopArt();
    series_art_total_ = 0;
    runtime_running_ = false;
    pump_->stop();
    hourly_->stop();
    pending_->stop();
    emit phaseChanged(QStringLiteral("enroll"), message);
}

void ClientCore::startEnroll() {
    if (session_) {
        endSession({});
    }
}

void ClientCore::cancelEnroll() {
    exclusive([this] {
        if (session_) {
            openSession();
        }
    });
}

void ClientCore::enroll(const QString& link, const QString& login, const QString& password,
                        const QString& deviceName) {
    exclusive([=, this] { enrollNow(link, login, password, deviceName); });
}

void ClientCore::enrollNow(const QString& link, const QString& login, const QString& password,
                           const QString& deviceName) {
    auto target = app::parse_enroll_uri(utf8(link.trimmed()));
    if (!target) {
        emit enrollFailed(QStringLiteral("To nie jest link rejestracji EmuStart (esn-enroll:…)."));
        return;
    }
    auto id = app::enroll(*target, {utf8(login), utf8(password), utf8(deviceName)}, {});
    if (!id) {
        emit enrollFailed(describe(id.error()));
        return;
    }
    // Przed zapisem urządzenia: po awarii między krokami zostaje najwyżej pełna synchronizacja więcej.
    // Nowy gracz (6d-1) nie miał jeszcze serwera, a grafiki ma już skopiowane.
    std::error_code ec;
    if (fs::exists(client_root_->device_file(), ec) || ec) {
        const auto before = db_->query_text(
            "SELECT a.name FROM accounts a JOIN settings s ON s.key = 'accounts.active' AND a.id = "
            "CAST(s.value AS INTEGER) UNION ALL SELECT name FROM accounts LIMIT 1");
        if (!before || !*before || qs(**before).compare(login.trimmed(), Qt::CaseInsensitive) != 0) {
            if (const auto r = app::forget_account(*db_); !r) {
                emit enrollFailed(describe(r.error()));
                return;
            }
        }
        if (auto forgot = cache_->forget(); !forgot) {
            emit enrollFailed(QStringLiteral("Nie da się wyczyścić biblioteki poprzedniego serwera: ") +
                              qs(forgot.error().message));
            return;
        }
    }
    if (auto saved = infra::save_device(client_root_->device_file(), *id); !saved) {
        emit enrollFailed(QStringLiteral("Nie da się zapisać pliku urządzenia: ") +
                          qs(saved.error().message));
        return;
    }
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
}

std::optional<app::GameView> ClientCore::view(const QString& gameId, bool page) {
    const auto failed = [&](const QString& message) {
        if (page) {
            emit gameFailed(gameId, message);
        } else {
            emit jobFinished(false, message);
        }
        return std::nullopt;
    };
    if (gameId.startsWith(QStringLiteral("steam:"))) {
        const auto game = cache_->find(utf8(gameId));
        if (!game || !*game) {
            return failed(QStringLiteral("Tej gry nie ma już w Steamie na tym komputerze."));
        }
        app::GameView v;
        v.details.id = (*game)->id;
        v.details.source = api::GameSource::steam;
        v.details.title = (*game)->title;
        v.package = (*game)->id;
        v.state = app::PackageState::installed;
        return v;
    }
    if (!actions_) {
        return failed(QStringLiteral("Brak połączenia z serwerem."));
    }
    auto v = actions_->view(gameId.toStdString());
    if (!v) {
        return failed(describe(v.error()));
    }
    return std::move(*v);
}

void ClientCore::openGame(const QString& gameId) {
    shown_game_ = gameId;
    const auto v = view(gameId, true);
    if (!v) {
        return;
    }
    QVariantMap m;
    m.insert(QStringLiteral("asked"), gameId);
    m.insert(QStringLiteral("gameId"), qs(v->details.id));
    m.insert(QStringLiteral("title"), qs(v->details.title));
    const auto covers = pictures(api::MediaKind::cover);
    const auto cover = covers.find(gameId.toStdString());
    m.insert(QStringLiteral("cover"),
             cover != covers.end() ? QStringLiteral("image://es/") + qs(cover->second) : QString());
    QString description = qs(v->description);
    if (v->details.description && v->details.description->source == api::DescriptionSource::launchbox) {
        description += QStringLiteral("\n\nOpis: LaunchBox Games Database");
    }
    m.insert(QStringLiteral("description"), description);
    // Szczegóły pod okładką (5c-17): studio, wydawca, data wydania, gatunki z metadanych serwera; brak =
    // pominięte.
    if (const auto& meta = v->details.meta) {
        m.insert(QStringLiteral("developer"), meta->developer ? qs(*meta->developer) : QString());
        m.insert(QStringLiteral("publisher"), meta->publisher ? qs(*meta->publisher) : QString());
        m.insert(QStringLiteral("releaseDate"), meta->release_date ? qs(*meta->release_date) : QString());
        QStringList genres;
        for (const std::string& g : meta->genres.value_or(std::vector<std::string>{})) {
            genres.append(qs(g));
        }
        m.insert(QStringLiteral("genres"), genres);
    }
    m.insert(QStringLiteral("package"), v->package ? qs(*v->package) : QString());
    m.insert(QStringLiteral("problem"), qs(v->problem));
    m.insert(QStringLiteral("unfinished"), v->unfinished);
    static constexpr std::array<const char*, 3> kStates{"none", "installing", "installed"};
    m.insert(QStringLiteral("state"), QString::fromLatin1(kStates[static_cast<std::size_t>(v->state)]));
    // Gra leży na dysku bez wpisu: "same" = wersja jak na serwerze, "other" = inna, "unknown" = nie wiadomo.
    if (const auto it = found_.find(v->details.id);
        it != found_.end() && v->state == app::PackageState::none) {
        m.insert(QStringLiteral("found"), it->second.build_id.empty() || v->server_build.empty()
                                              ? QStringLiteral("unknown")
                                          : it->second.build_id == v->server_build ? QStringLiteral("same")
                                                                                   : QStringLiteral("other"));
        m.insert(QStringLiteral("foundDir"), qs(it->second.dir));
    }
    QStringList languages;
    for (const std::string& l : v->languages) {
        languages.append(qs(l));
    }
    m.insert(QStringLiteral("languages"), languages);
    m.insert(QStringLiteral("savesUnknown"), v->package && v->state == app::PackageState::installed &&
                                                 launcher_->gog_saves_unknown(*v->package));
    m.insert(QStringLiteral("singleLanguage"), v->single_language);
    // Extras: "" = brak, "available" = na serwerze, "installed" = na dysku (`extrasUrl` otwiera folder).
    m.insert(QStringLiteral("extras"), !v->extras            ? QString()
                                       : v->extras_installed ? QStringLiteral("installed")
                                                             : QStringLiteral("available"));
    m.insert(QStringLiteral("extrasMb"), static_cast<double>((v->extras_bytes + 999'999) / 1'000'000));
    m.insert(QStringLiteral("extrasUrl"),
             v->extras_installed
                 ? QUrl::fromLocalFile(QString::fromStdWString(v->extras_dir.wstring())).toString()
                 : QString());
    // Pliki extras do wyboru: ścieżka (klucz wyboru), nazwa pliku, rozmiar w bajtach, czy wybrany.
    QVariantList files;
    for (const app::ExtrasFile& e : v->extras_files) {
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
    for (const app::DlcView& d : v->dlcs) {
        QVariantMap e;
        e.insert(QStringLiteral("id"), qs(d.product_id));
        e.insert(QStringLiteral("title"), qs(d.title));
        e.insert(QStringLiteral("bytes"), static_cast<double>(d.size));
        e.insert(QStringLiteral("selected"), d.selected);
        dlcs.append(e);
    }
    m.insert(QStringLiteral("dlcs"), dlcs);
    QVariantList tasks;
    for (const app::LaunchTask& t : v->launch_tasks) {
        QVariantMap e;
        e.insert(QStringLiteral("key"), qs(app::Launcher::task_key(t)));
        const std::string label = t.name.empty() ? t.path : t.name + " (" + t.path + ")";
        e.insert(QStringLiteral("label"), qs(label));
        tasks.append(e);
    }
    m.insert(QStringLiteral("launchTasks"), tasks);
    m.insert(QStringLiteral("selectedTask"), qs(v->selected_task));
    // Wersje gry z ROM-u: klucz wyboru, nazwa; `versionChoice` = wybór na koncie ("" = domyślna serwera).
    // Nazwa bez powtarzania tytułu („(Europe) (Rev 1)”), chyba że wersja nazywa się inaczej niż pierwsza.
    const auto tags_at = [](const std::string& name) { return name.find_first_of("(["); };
    const auto label = [&](const std::string& name) {
        const std::string& first = v->details.variants.front().name;
        const std::size_t at = tags_at(name);
        const bool same = at != std::string::npos && at > 0 && tags_at(first) == at &&
                          name.compare(0, at, first, 0, at) == 0;
        return qs(same ? name.substr(at) : name);
    };
    QVariantList versions;
    for (const api::RomVariant& r : v->details.variants) {
        QVariantMap e;
        e.insert(QStringLiteral("key"), QString::number(r.id));
        e.insert(QStringLiteral("label"), label(r.name));
        versions.append(e);
        if (v->runtime && v->runtime->variant_id == r.id) {
            m.insert(QStringLiteral("version"), label(r.name));
        }
    }
    m.insert(QStringLiteral("versions"), versions);
    if (online_ && prefs_ && v->runtime) {
        if (const auto o = app::translation_offer(v->details, prefs_->rom_languages)) {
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
    if (v->details.source == api::GameSource::emu) {
        QVariantList emulators;
        if (v->runtime) {
            for (const api::EmulatorOption& o : v->runtime->options) {
                const std::string channel(api::to_string(o.choice.channel));
                const QString key = qs(app::GameActions::emulator_key(o.choice));
                emulators.append(
                    QVariantMap{{QStringLiteral("key"), key}, {QStringLiteral("label"), qs(o.display)}});
                if (o.choice.core ? v->runtime->core == "core:" + *o.choice.core + ":" + channel
                                  : v->runtime->emulator == "emu:" + o.choice.emulator + ":" + channel) {
                    m.insert(QStringLiteral("emulator"), qs(o.display));
                    m.insert(QStringLiteral("emulatorKey"), key);
                }
            }
            m.insert(QStringLiteral("emulatorSource"),
                     qs(std::string(api::to_string(v->runtime->choice_source))));
        }
        m.insert(QStringLiteral("emulators"), emulators);
        m.insert(QStringLiteral("emulated"), true);
    }
    m.insert(QStringLiteral("versionChoice"),
             v->details.variant_choice ? QString::number(*v->details.variant_choice) : QString());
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
        job_.launcher->follow_shown(*launcher_);
    }
    job_account_ = keys_ ? app::ra_account(*keys_) : std::nullopt;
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
                [this, done = job.done, game = job.game] {
                    job_running_ = playing_ = false;
                    job_games_.remove(game);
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
    if (const auto it = job_games_.constFind(gameId); it != job_games_.cend()) {
        if (!(playing && *it)) {  // drugie naciśnięcie GRAJ: bez komunikatu
            emit jobFinished(false, QStringLiteral("Ta gra ma już zadanie. Poczekaj, aż się skończy."));
        }
        return;
    }
    job_games_.insert(gameId, playing);
    if (playerJob()) {
        emit jobFinished(true, QStringLiteral("W kolejce: %1. Zacznie się po bieżącym zadaniu.").arg(title));
    } else {
        cancel_ = false;
        emit jobProgress(title, 0, 0, QStringLiteral("bytes"));
    }
    exclusive([this, title, gameId, op = std::move(op), after = std::move(after), playing] {
        auto v = view(gameId);
        if (!v) {
            job_games_.remove(gameId);
            if (after) {
                after();
            }
            return;
        }
        struct Result {
            std::optional<app::ClientResult<void>> value;
            QString notes;
        };
        const auto result = std::make_shared<Result>();
        job_title_ = title;
        const QString game_title = qs(v->details.title);
        const auto work = [this, title, op, result, v = std::move(*v)] {
            auto last = std::chrono::steady_clock::time_point{};
            QString current = title;  // nazwa etapu zostaje przy liczbach tego etapu
            app::InstallOptions o;
            o.cancel = [this] { return cancel_.load(); };
            o.pause = [this] { return stopping_.load(); };
            o.progress = [&](std::uint64_t done, std::uint64_t total) {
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
            result->value = op(v, o);
        };
        const auto done = [this, gameId, result, after] {
            const auto& r = *result->value;
            emit jobFinished(r.has_value(), r ? result->notes : describe(r.error()));
            publishInstalled();
            if (shown_game_ == gameId) {
                openGame(gameId);  // gracz mógł w tym czasie otworzyć inną grę
            }
            if (after) {
                after();
            }
        };
        startJob({.work = work, .done = done, .playing = playing, .game = gameId, .game_title = game_title});
    });
}

void ClientCore::install(const QString& gameId, const QStringList& languages, bool withExtras,
                         const QStringList& extrasSkipped, const QVariant& dlcs) {
    const auto langs = strings(languages);
    const auto skipped = strings(extrasSkipped);
    const auto chosen = dlcs.isValid() && !dlcs.isNull()
                            ? std::optional<std::vector<std::string>>(strings(dlcs.toStringList()))
                            : std::nullopt;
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

void ClientCore::chooseTask(const QString& gameId, const QString& key) {
    const auto v = view(gameId);
    if (!v) {
        return;
    }
    if (auto r = actions_->choose_task(*v, key.toStdString()); !r) {
        emit jobFinished(false, describe(r.error()));
        return;
    }
    openGame(gameId);
}

void ClientCore::chooseVersion(const QString& gameId, const QString& key) {
    if (!actions_) {
        emit jobFinished(false, QStringLiteral("Brak połączenia z serwerem."));
        return;
    }
    const auto id = key.isEmpty() ? std::nullopt : std::optional<std::int64_t>(key.toLongLong());
    if (auto r = actions_->choose_variant(gameId.toStdString(), id); !r) {
        emit jobFinished(false, describe(r.error()));
        return;
    }
    openGame(gameId);
}

void ClientCore::chooseEmulator(const QString& gameId, const QString& key) {
    const auto v = view(gameId);
    if (!v) {
        return;
    }
    if (auto r = actions_->choose_emulator(*v, key.toStdString()); !r) {
        emit jobFinished(false, describe(r.error()));
        return;
    }
    openGame(gameId);
}

void ClientCore::openSystemEmulators() {
    system_emulators_ = {};
    const auto list = provisioner_ && online_
                          ? provisioner_->system_emulators()
                          : app::ClientResult<es::api::SystemEmulatorList>(std::unexpected(
                                app::ClientError{app::ClientErrc::network, "brak połączenia z serwerem"}));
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
    if (!provisioner_ || (!wanted.empty() && !choice)) {
        emit jobFinished(false, QStringLiteral("Tego emulatora nie ma już na liście serwera."));
    } else if (const auto r = provisioner_->choose_system_emulator(id, choice); !r) {
        emit jobFinished(false, describe(r.error()));
    }
    openSystemEmulators();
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
    if (playerJob() &&
        !job_games_.value(gameId)) {  // gra nie może wystartować sama, gdy instalacja skończy się za godzinę
        emit jobFinished(false, QStringLiteral("Trwa inne zadanie. Grę uruchomisz, gdy się skończy."));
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
    QVariantMap m{{QStringLiteral("gameId"), gameId}, {QStringLiteral("message"), message}};
    const auto v = actions_ ? actions_->view(utf8(gameId))
                            : app::ClientResult<app::GameView>(std::unexpected(
                                  app::ClientError{app::ClientErrc::network, "brak połączenia z serwerem"}));
    if (!v || !v->runtime) {
        m[QStringLiteral("message")] = v ? qs(v->problem) : describe(v.error());
        emit savesLoaded(m);
        return;
    }
    const auto saves = launcher_->saves_of(*v->runtime);
    if (!saves) {
        m[QStringLiteral("message")] = describe(saves.error());
        emit savesLoaded(m);
        return;
    }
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
    if (known == kWhat.end() || !actions_) {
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
        const auto v = actions_->view(utf8(gameId));
        const auto done = !v            ? app::ClientResult<void>(std::unexpected(v.error()))
                          : !v->runtime ? app::ClientResult<void>(std::unexpected(
                                              app::ClientError{app::ClientErrc::protocol, v->problem}))
                                        : launcher_->change_saves(*v->runtime, change);
        publishSaves(gameId, done ? QString() : describe(done.error()));
    });
}

void ClientCore::openEmuSettings() {
    static const std::map<std::string, const char*> kNames{
        {"retroarch", "RetroArch"}, {"duckstation", "DuckStation"},
        {"pcsx2", "PCSX2"},         {"dolphin", "Dolphin"},
        {"ppsspp", "PPSSPP"},       {"rpcs3", "RPCS3"},
        {"vita3k", "Vita3K"},       {"ares", "ares"},
        {"flycast", "Flycast"},     {"melonds", "melonDS"},
        {"mgba", "mGBA"},           {"snes9x", "Snes9x"},
        {"xemu", "xemu"},           {"xenia", "Xenia"}};
    QVariantMap m;
    const auto all = launcher_
                         ? launcher_->emu_settings()
                         : app::ClientResult<std::vector<app::Launcher::EmuSettings>>(std::unexpected(
                               app::ClientError{app::ClientErrc::network, "brak połączenia z serwerem"}));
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
    if (!launcher_) {
        return;
    }
    exclusive([this, family, version] {
        const auto done = launcher_->restore_emu_settings(utf8(family), version.toLongLong());
        emit jobFinished(done.has_value(),
                         done ? QStringLiteral("Poprzednie ustawienia wrócą przy następnej grze.")
                              : describe(done.error()));
    });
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
            } else if (result->shown) {
                emit jobFinished(sent.has_value(),
                                 sent ? QStringLiteral("Zapisy gier są na serwerze.")
                                      : QStringLiteral("Zapisy gier wyślę po powrocie połączenia."));
            }
        };
        startJob({.work = work, .done = done, .background = true});
    });
}

}  // namespace es::ui
