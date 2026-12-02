#include "es/ui/client_core.hpp"

#include "es/cli/app/enrollment.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/cli/infra/device_file.hpp"

#include <QDateTime>

#include <utility>

namespace es::ui {

namespace {

namespace app = cli::app;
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
        default:
            return qs(e.message);
    }
}

constexpr auto kReconnect = std::chrono::seconds(30);

}  // namespace

ClientCore::ClientCore(QObject* parent) : QObject(parent) {
    qRegisterMetaType<LibraryItems>();
}

ClientCore::~ClientCore() = default;

void ClientCore::start(const QString& root) {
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
    cache_ = std::make_unique<infra::LibraryCache>(*db_);
    publishLibrary();
    pump_ = new QTimer(this);  // NOLINT(cppcoreguidelines-owning-memory): rodzicem jest ten obiekt
    pump_->setInterval(250);
    connect(pump_, &QTimer::timeout, this, &ClientCore::pumpEvents);
    openSession();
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
    session_ = std::make_unique<app::Session>(std::move(*id));
    installer_ = std::make_unique<app::PackageInstaller>(*session_, *db_, *client_root_);
    launcher_ = std::make_unique<app::Launcher>(*session_, *installer_, *db_);
    actions_ = std::make_unique<app::GameActions>(*session_, *installer_, *launcher_);
    sync_ = std::make_unique<app::LibrarySync>(*session_, *cache_);
    (void)installer_->recover();  // dziennik aktualizacji po awarii
    if (auto synced = sync_->sync(); !synced) {
        emit phaseChanged(QStringLiteral("offline"), describe(synced.error()));
    } else {
        emit phaseChanged(QStringLiteral("ready"), {});
    }
    publishLibrary();
    pump_->start();
}

void ClientCore::publishLibrary() {
    const auto rev = cache_->rev();
    if (!rev || (published_rev_ && *rev == published_rev_)) {
        return;
    }
    auto items = cache_->all();
    if (!items) {
        return;
    }
    published_rev_ = *rev;
    emit libraryLoaded(std::make_shared<const std::vector<api::LibraryItem>>(std::move(*items)));
}

void ClientCore::pumpEvents() {
    if (!session_) {
        return;
    }
    if (!events_) {
        if (std::chrono::steady_clock::now() < next_connect_) {
            return;
        }
        next_connect_ = std::chrono::steady_clock::now() + kReconnect;
        const auto& id = session_->identity();
        std::vector<net::Endpoint> eps;
        for (const auto& e : id.endpoints) {
            eps.push_back({e.host, e.port});
        }
        auto token = session_->access_token();
        if (!token) {
            return;
        }
        auto ev = std::make_unique<net::EventsClient>(std::move(eps), id.spki_sha256, id.host);
        if (!ev->connect(*token)) {
            return;
        }
        events_ = std::move(ev);
    }
    // Kilka ramek na takt, bez czekania: wątek roboczy obsługuje też polecenia z UI.
    for (int i = 0; i < 16; ++i) {
        auto r = app::pump_event(*events_, *sync_, std::chrono::milliseconds(1));
        if (!r) {
            events_.reset();  // ponowne połączenie za `kReconnect`; `hello` dogoni bibliotekę
            if (r.error().code == app::ClientErrc::rejected) {
                emit phaseChanged(
                    QStringLiteral("enroll"),
                    QStringLiteral("Urządzenie zostało unieważnione. Zarejestruj je ponownie."));
                pump_->stop();
            }
            break;
        }
        if (*r == app::EventsState::revoked) {
            events_.reset();
            emit phaseChanged(QStringLiteral("enroll"),
                              QStringLiteral("Urządzenie zostało unieważnione. Zarejestruj je ponownie."));
            pump_->stop();
            break;
        }
    }
    publishLibrary();
}

void ClientCore::enroll(const QString& link, const QString& login, const QString& password,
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
    if (auto saved = infra::save_device(client_root_->device_file(), *id); !saved) {
        emit enrollFailed(QStringLiteral("Nie da się zapisać pliku urządzenia: ") +
                          qs(saved.error().message));
        return;
    }
    openSession();
}

std::optional<app::GameView> ClientCore::view(qint64 gameId) {
    if (!actions_) {
        emit jobFinished(false, QStringLiteral("Brak połączenia z serwerem."));
        return std::nullopt;
    }
    auto v = actions_->view(gameId);
    if (!v) {
        emit jobFinished(false, describe(v.error()));
        return std::nullopt;
    }
    return std::move(*v);
}

void ClientCore::openGame(qint64 gameId) {
    const auto v = view(gameId);
    if (!v) {
        return;
    }
    QVariantMap m;
    m.insert(QStringLiteral("gameId"), QVariant::fromValue<qint64>(v->details.id));
    m.insert(QStringLiteral("title"), qs(v->details.title));
    m.insert(QStringLiteral("description"), qs(v->description));
    m.insert(QStringLiteral("package"), v->package ? qs(*v->package) : QString());
    static constexpr std::array<const char*, 3> kStates{"none", "installing", "installed"};
    m.insert(QStringLiteral("state"), QString::fromLatin1(kStates[static_cast<std::size_t>(v->state)]));
    emit gameLoaded(m);
}

void ClientCore::runJob(
    const QString& title, qint64 gameId,
    const std::function<app::ClientResult<void>(const app::GameView&, const app::InstallOptions&)>& op) {
    const auto v = view(gameId);
    if (!v) {
        return;
    }
    cancel_ = false;
    auto last = std::chrono::steady_clock::time_point{};
    app::InstallOptions o;
    o.cancel = [this] { return cancel_.load(); };
    o.progress = [&](std::uint64_t done, std::uint64_t total) {
        const auto now = std::chrono::steady_clock::now();
        if (now - last >= std::chrono::milliseconds(250) || done == total) {
            last = now;
            emit jobProgress(title, static_cast<double>(done), static_cast<double>(total));
        }
    };
    emit jobProgress(title, 0, 0);
    const auto r = op(*v, o);
    emit jobFinished(r.has_value(), r ? QString() : describe(r.error()));
    openGame(gameId);
}

void ClientCore::install(qint64 gameId) {
    runJob(QStringLiteral("Instalacja"), gameId,
           [this](const app::GameView& v, const app::InstallOptions& o) { return actions_->install(v, o); });
}

void ClientCore::uninstall(qint64 gameId) {
    runJob(QStringLiteral("Odinstalowanie"), gameId,
           [this](const app::GameView& v, const app::InstallOptions&) { return actions_->uninstall(v); });
}

void ClientCore::play(qint64 gameId) {
    runJob(QStringLiteral("Gra uruchomiona"), gameId,
           [this](const app::GameView& v, const app::InstallOptions&) {
               auto r = actions_->play(v);
               return r ? app::ClientResult<void>{} : app::ClientResult<void>(std::unexpected(r.error()));
           });
}

}  // namespace es::ui
