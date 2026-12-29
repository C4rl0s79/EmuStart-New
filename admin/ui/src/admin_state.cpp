#include "es/admin/ui/admin_state.hpp"

#include "es/api/events.hpp"
#include "es/api/job_text.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QLocale>
#include <QMetaObject>
#include <QQuickImageProvider>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <chrono>
#include <utility>

namespace es::admin::ui {

namespace {

QString qs(const std::string& s) {
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

std::string utf8(const QString& s) {
    return s.toUtf8().toStdString();
}

// Jednostka zależy od rodzaju zadania (events.md §4.7), więc same liczby.
QString progress_text(std::int64_t done, std::int64_t total) {
    return total > 0 ? QStringLiteral("%1 z %2").arg(done).arg(total) : QStringLiteral("—");
}

QString when(std::int64_t ms) {
    return QDateTime::fromMSecsSinceEpoch(ms).toString(QStringLiteral("yyyy-MM-dd HH:mm"));
}

// Pasek pracy: co robi zadanie (rodzaj i faza z events.md §4.7) po polsku.
QString kind_label(const QString& kind) {
    const auto k = api::parse<api::ServerJobKind>(kind.toStdString());
    return k ? QString::fromUtf8(api::job_kind_text(*k)) : kind;
}

QString phase_label(const QString& phase) {
    // `client_release_check`: „serwer 0.1.9” albo „klient 0.1.9” (events.md §4.7).
    for (const auto& [key, what] : {std::pair{"serwer ", "serwer"}, {"klient ", "klienta"}}) {
        if (phase.startsWith(QLatin1String(key))) {
            return QStringLiteral("znaleziono nową wersję %1, pobieram %2")
                .arg(phase.mid(QLatin1String(key).size()), QLatin1String(what));
        }
    }
    const std::string p = phase.toStdString();
    return QString::fromUtf8(api::job_phase_text(p));
}

// Systemy korzenia ROM-ów i foldery nierozpoznane (6b-4) w jednej kolumnie panelu.
QString systems_text(const std::vector<std::string>& systems, const std::vector<std::string>& unknown) {
    QStringList s;
    for (const auto& x : systems) {
        s << QString::fromStdString(x);
    }
    QString out = s.isEmpty() ? QStringLiteral("—") : s.join(QStringLiteral(", "));
    if (!unknown.empty()) {
        out += QStringLiteral("; nierozpoznane foldery: %1").arg(unknown.size());
    }
    return out;
}

// Postęp w bajtach (events.md §4.7): pobieranie GOG w fazach `chunks` i `extras` oraz zadania liczone w
// bajtach.
bool in_bytes(const QString& kind, const QString& phase) {
    return kind == QStringLiteral("client_release_check") || phase == QStringLiteral("download") ||
           ((kind == QStringLiteral("gog_ingest") || kind == QStringLiteral("rom_index")) &&
            (phase == QStringLiteral("chunks") || phase == QStringLiteral("extras") ||
             phase == QStringLiteral("checksums")));
}

QString amount_text(qint64 v, bool bytes, const QLocale& pl) {
    if (!bytes) {
        return pl.toString(v);
    }
    constexpr double kGb = 1e9;
    constexpr double kMb = 1e6;
    const auto b = static_cast<double>(v);
    return b >= kGb ? pl.toString(b / kGb, 'f', 1) + QStringLiteral(" GB")
                    : pl.toString(b / kMb, 'f', b >= 10 * kMb ? 0 : 1) + QStringLiteral(" MB");
}

QString duration_text(qint64 ms) {
    const qint64 min = (ms + 30'000) / 60'000;
    if (min < 1) {
        return QStringLiteral("mniej niż minuta");
    }
    if (min < 90) {
        return QStringLiteral("ok. %1 min").arg(min);
    }
    return QStringLiteral("ok. %1 godz. %2 min").arg(min / 60).arg(min % 60);
}

constexpr qint64 kEtaAfterMs = 10'000;    // szacunek dopiero po 10 s fazy
constexpr qint64 kLiveRefreshMs = 2'000;  // odświeżenie sekcji w trakcie zadania najwyżej co 2 s
constexpr qint64 kGogGamesLiveMs = 10'000;
constexpr int kJobsFlushMs = 250;
constexpr int kActivityLines = 3;

// Połączenie zerwane w trakcie czynności: komunikat zostaje do następnej udanej, także po powrocie serwera.
constexpr QStringView kUnsure = u"Nie wiadomo, czy zmiana się zapisała. Sprawdź ją na liście. ";

}  // namespace

// Obiekt na wątku roboczym: jedno połączenie pipe, wywołania po kolei, wyniki sygnałami.
class AdminWorker : public QObject {
    Q_OBJECT
public:
    void connectTo(const std::wstring& pipe, const std::filesystem::path& image) {
        if (connecting_) {
            return;
        }
        connecting_ = true;
        struct Reset {
            bool& flag;
            ~Reset() { flag = false; }
        } reset{connecting_};
        pipe_ = pipe;
        image_ = image;
        auto c = AdminClient::connect(pipe, image);
        if (!c) {
            emit failed(QStringLiteral("Nie da się połączyć z serwerem: ") + qs(c.error().message), true);
            return;
        }
        client_ = std::make_unique<AdminClient>(std::move(*c));
        emit connected();
        for (const char* s :
             {"requests", "users", "codes", "web", "devices", "jobs", "settings", "secrets", "gog", "roots",
              "goggames", "gogextras", "platforms", "emulators", "bios", "backup", "unused", "update"}) {
            if (!client_) {
                break;  // połączenie zerwane w trakcie ładowania — bez rekurencji connectTo -> refresh
            }
            refresh(QString::fromLatin1(s));
        }
    }

    void refresh(const QString& section) {
        if (!client_) {
            if (!connecting_ && !pipe_.empty()) {
                connectTo(pipe_, image_);  // po udanym połączeniu odświeża wszystkie sekcje
            }
            return;
        }
        QVariantList out;
        if (section == QStringLiteral("requests")) {
            auto r = client_->enroll_requests();
            if (!report(r))
                return;
            for (const auto& x : *r) {
                out.push_back(QVariantMap{{"id", QVariant::fromValue<qint64>(x.id)},
                                          {"login", qs(x.login)},
                                          {"deviceName", qs(x.device_name)},
                                          {"expires", when(x.expires_at)}});
            }
        } else if (section == QStringLiteral("users")) {
            auto r = client_->users();
            if (!report(r))
                return;
            for (const auto& x : *r) {
                out.push_back(
                    QVariantMap{{"id", QVariant::fromValue<qint64>(x.id)},
                                {"login", qs(x.login)},
                                {"role", x.role == api::UserRole::admin ? "administrator" : "gracz"},
                                {"devices", x.devices},
                                {"disabled", x.disabled_at.has_value()},
                                {"disabledText", x.disabled_at ? "wyłączone" : "aktywne"}});
            }
        } else if (section == QStringLiteral("codes")) {
            auto r = client_->enroll_codes();
            if (!report(r))
                return;
            const auto users = client_->users();
            if (!report(users))
                return;
            for (const auto& x : *r) {
                const auto owner = std::ranges::find(*users, x.user_id, &api::AdminUser::id);
                out.push_back(QVariantMap{{"id", QVariant::fromValue<qint64>(x.id)},
                                          {"login", owner != users->end() ? qs(owner->login) : QString()},
                                          {"expires", when(x.expires_at)},
                                          {"used", x.used_at.has_value()},
                                          {"usedText", x.used_at ? "użyty" : "ważny"}});
            }
        } else if (section == QStringLiteral("web")) {
            auto r = client_->web_state();
            if (!report(r))
                return;
            emit web_loaded(r->google_ready, qs(r->redirect_uri));
            for (const auto& x : r->invites) {
                out.push_back(QVariantMap{
                    {"id", QVariant::fromValue<qint64>(x.id)},
                    {"invite", true},
                    {"email", qs(x.email)},
                    {"login", x.login ? qs(*x.login) : QStringLiteral("nowe konto")},
                    {"stateText", QStringLiteral("zaproszenie, ważne do ") + when(x.expires_at)}});
            }
            for (const auto& x : r->links) {
                out.push_back(QVariantMap{{"id", QVariant::fromValue<qint64>(x.user_id)},
                                          {"invite", false},
                                          {"email", qs(x.email)},
                                          {"login", qs(x.login)},
                                          {"stateText", QStringLiteral("połączone z Google")}});
            }
        } else if (section == QStringLiteral("devices")) {
            auto r = client_->devices();
            if (!report(r))
                return;
            for (const auto& x : *r) {
                out.push_back(
                    QVariantMap{{"id", QVariant::fromValue<qint64>(x.id)},
                                {"login", qs(x.login)},
                                {"name", qs(x.name)},
                                {"state", qs(std::string(api::to_string(x.state)))},
                                {"stateText", x.state == api::DeviceState::active    ? "ma dostęp"
                                              : x.state == api::DeviceState::pending ? "czeka na zgodę"
                                                                                     : "dostęp odebrany"},
                                {"lastSeen", x.last_seen ? when(*x.last_seen) : QString()}});
            }
        } else if (section == QStringLiteral("jobs")) {
            auto r = client_->jobs();
            if (!report(r))
                return;
            for (const auto& x : *r) {
                out.push_back(
                    QVariantMap{{"id", QVariant::fromValue<qint64>(x.id)},
                                {"kind", qs(std::string(api::to_string(x.kind)))},
                                {"state", qs(std::string(api::to_string(x.state)))},
                                {"done", QVariant::fromValue<qint64>(x.progress_done)},
                                {"total", QVariant::fromValue<qint64>(x.progress_total)},
                                {"phase", qs(x.progress_phase.value_or(std::string{}))},
                                {"target", qs(x.target.value_or(std::string{}))},
                                {"error", x.error ? qs(x.error->detail.value_or(std::string{})) : QString()},
                                {"next", QVariant::fromValue<qint64>(x.next_run_at.value_or(0))},
                                {"progress", progress_text(x.progress_done, x.progress_total)}});
            }
        } else if (section == QStringLiteral("settings")) {
            const auto l = client_->server_listen();
            if (!report(l))
                return;
            QVariantList addresses;
            for (const auto& a : l->addresses) {
                addresses.push_back(qs(a));
            }
            emit section_loaded(QStringLiteral("listen"), {QVariantMap{{"address", qs(l->address)},
                                                                       {"port", l->port},
                                                                       {"localOnly", l->local_only},
                                                                       {"addresses", addresses}}});
            auto r = client_->settings();
            if (!report(r))
                return;
            for (const auto& spec : api::kSettings) {
                const std::string key(spec.key);
                const auto v = r->values.find(key);
                const int value = v != r->values.end() ? v->second : spec.def;
                const QString unit =
                    value == 1 && spec.unit == "dni" ? QStringLiteral("dzień") : qs(std::string(spec.unit));
                out.push_back(QVariantMap{{"key", qs(key)},
                                          {"text", qs(std::string(spec.text))},
                                          {"valueText", QStringLiteral("%1 %2").arg(value).arg(unit)},
                                          {"value", value},
                                          {"min", spec.min},
                                          {"max", spec.max},
                                          {"def", spec.def},
                                          {"range", QStringLiteral("%1–%2").arg(spec.min).arg(spec.max)}});
            }
        } else if (section == QStringLiteral("update")) {
            const auto r = client_->server_update();
            if (!report(r))
                return;
            out.push_back(QVariantMap{{"version", qs(r->version)},
                                      {"available", qs(r->available.value_or(std::string{}))},
                                      {"failed", qs(r->failed.value_or(std::string{}))}});
        } else if (section == QStringLiteral("secrets")) {
            auto r = client_->secrets();
            if (!report(r))
                return;
            for (const auto& st : r->items) {
                out.push_back(
                    QVariantMap{{"name", qs(std::string(api::to_string(st.name)))}, {"set", st.set}});
            }
        } else if (section == QStringLiteral("roots")) {
            auto r = client_->library_roots();
            if (!report(r))
                return;
            for (const auto& x : *r) {
                const bool gog = x.kind == api::LibraryRootKind::gog;
                const QString state = x.files_missing > 0
                                          ? QStringLiteral("brakuje plików: %1").arg(x.files_missing)
                                          : QStringLiteral("—");
                out.push_back(QVariantMap{
                    {"id", QVariant::fromValue<qint64>(x.id)},
                    {"kind", qs(std::string(api::to_string(x.kind)))},
                    {"kindText", gog ? QStringLiteral("gry GOG") : QStringLiteral("gry na konsole")},
                    {"path", qs(x.path)},
                    {"files", x.files},
                    {"missing", x.files_missing},
                    {"games", gog ? QString() : QString::number(x.games)},
                    {"systemsText", gog ? QString() : systems_text(x.systems, x.unknown)},
                    {"stateText", state}});
            }
        } else if (section == QStringLiteral("updates")) {
            refresh(QStringLiteral("goggames"));
            refresh(QStringLiteral("gog"));
            refresh(QStringLiteral("jobs"));
            return;
        } else if (section == QStringLiteral("goggames")) {
            auto r = client_->gog_games();
            if (!report(r))
                return;
            for (const api::GogGame& g : r->items) {
                const QString state = qs(std::string(api::to_string(g.state)));
                out.push_back(QVariantMap{
                    {"title", g.title.empty() ? QStringLiteral("(bez tytułu)") : qs(g.title)},
                    {"productId", qs(g.product_id)},
                    {"build", g.build_id ? qs(*g.build_id) : QStringLiteral("—")},
                    {"size", AdminState::sizeText(g.size.value_or(-1))},
                    {"sizeRaw", QVariant::fromValue<qint64>(g.size.value_or(-1))},
                    {"downloadBytes", AdminState::sizeText(g.download_bytes.value_or(-1))},
                    {"downloadRaw", QVariant::fromValue<qint64>(g.download_bytes.value_or(-1))},
                    {"reusedBytes", AdminState::sizeText(g.reused_bytes.value_or(-1))},
                    {"reusedRaw", QVariant::fromValue<qint64>(g.reused_bytes.value_or(-1))},
                    {"state", state},
                    {"downloaded", g.build_id.has_value()},
                    {"errorText", g.error ? qs(*g.error) : QString()},
                    {"stateText", AdminState::gogGameText(state, g.error ? qs(*g.error) : QString())}});
            }
        } else if (section == QStringLiteral("gogextras")) {
            auto r = client_->gog_extras();
            if (!report(r))
                return;
            for (const api::GogExtraItem& x : r->items) {
                const bool pending = x.decision == api::ExtrasDecision::pending;
                const QString state =
                    x.unavailable ? QStringLiteral("GOG nie udostępnia pliku (ponowię przy ręcznym pobraniu)")
                    : pending     ? QStringLiteral("czeka na decyzję")
                    : x.decision == api::ExtrasDecision::include ? QStringLiteral("pobierane")
                    : x.decision == api::ExtrasDecision::include_admin
                        ? QStringLiteral("pobierane (Twoja decyzja)")
                        : QStringLiteral("pominięte (Twoja decyzja)");
                out.push_back(
                    QVariantMap{{"productId", qs(x.product_id)},
                                {"extraId", qs(x.extra_id)},
                                {"game", x.title.empty() ? QStringLiteral("(bez tytułu)") : qs(x.title)},
                                {"name", qs(x.name)},
                                {"bytes", QVariant::fromValue<qint64>(x.size)},
                                {"size", AdminState::sizeText(x.size)},
                                {"decision", qs(std::string(api::to_string(x.decision)))},
                                {"pending", pending},
                                {"stateText", state}});
            }
        } else if (section == QStringLiteral("platforms")) {
            auto r = client_->platforms();
            if (!report(r))
                return;
            const auto key = [](const api::EmulatorChoice& c) {
                return qs(c.emulator + "|" + c.core.value_or("") + "|" +
                          std::string(api::to_string(c.channel)));
            };
            for (const api::SystemEmulators& x : r->items) {
                QVariantList options;
                QString standard;
                QString chosen;
                for (const api::EmulatorOption& o : x.options) {
                    options << QVariantMap{{"key", key(o.choice)}, {"label", qs(o.display)}};
                    if (o.is_default)
                        standard = qs(o.display);
                    if (x.choice == o.choice)
                        chosen = qs(o.display);
                }
                out.push_back(QVariantMap{
                    {"id", qs(x.system_id)},
                    {"title", qs(x.title)},
                    {"options", options},
                    {"choice", x.choice ? key(*x.choice) : QString()},
                    {"emulatorText", chosen.isEmpty() ? standard : chosen},
                    {"sourceText", chosen.isEmpty() ? QStringLiteral("program") : QStringLiteral("Ty")}});
            }
        } else if (section == QStringLiteral("emulators")) {
            auto r = client_->emulators();
            if (!report(r))
                return;
            for (const api::AdminEmulatorItem& x : r->items) {
                const QString version = x.version ? qs(*x.version) : QString();
                const QString pending = x.pending_version ? qs(*x.pending_version) : QString();
                const QString hold =
                    x.hold_reason ? qs(std::string(api::to_string(*x.hold_reason))) : QString();
                const bool manual_core = x.core && x.update_policy == api::UpdatePolicy::manual;
                out.push_back(QVariantMap{
                    {"id", qs(x.id)},
                    {"title", qs(x.title)},
                    {"kind", x.core ? QStringLiteral("rdzeń") : QStringLiteral("emulator")},
                    {"version", version.isEmpty() ? QStringLiteral("—") : version},
                    {"size", AdminState::sizeText(x.size.value_or(-1))},
                    {"sizeRaw", QVariant::fromValue<qint64>(x.size.value_or(-1))},
                    {"releaseId", QVariant::fromValue<qint64>(x.release_id.value_or(0))},
                    {"previous", x.previous_version ? qs(*x.previous_version) : QString()},
                    {"pendingId", QVariant::fromValue<qint64>(x.pending_id.value_or(0))},
                    {"pendingSha", x.pending_sha256 ? qs(*x.pending_sha256) : QString()},
                    {"manualCore", manual_core && x.version.has_value()},
                    {"onTop", !pending.isEmpty()},
                    {"stateText", !pending.isEmpty()  ? QStringLiteral("czeka na zgodę: ") + pending
                                  : version.isEmpty() ? QStringLiteral("niepobrany")
                                                      : QStringLiteral("gotowy")},
                    {"note", AdminState::emulatorText(version, pending, hold, manual_core) +
                                 QStringLiteral(". Źródło: ") + qs(x.source)}});
            }
        } else if (section == QStringLiteral("bios")) {
            auto r = client_->bios();
            if (!report(r))
                return;
            // Od najważniejszych: brak wymaganego, zła suma, obecne, brak opcjonalnego.
            const auto rank = [](const api::AdminBiosItem& x) {
                return !x.state ? (x.required ? 0 : 3) : *x.state == api::BiosVerification::mismatch ? 1 : 2;
            };
            std::ranges::stable_sort(r->items, {}, rank);
            for (const api::AdminBiosItem& x : r->items) {
                QStringList used;
                for (const std::string& u : x.used_by) {
                    used << qs(u);
                }
                const QString state =
                    !x.state ? (x.required ? QStringLiteral("BRAKUJE") : QStringLiteral("brak (opcjonalny)"))
                    : *x.state == api::BiosVerification::verified ? QStringLiteral("jest, suma zgodna")
                    : *x.state == api::BiosVerification::mismatch
                        ? QStringLiteral("jest, ale inna wersja niż zalecana")
                        : QStringLiteral("jest");
                out.push_back(
                    QVariantMap{{"id", qs(x.path)},
                                {"file", qs(x.path)},
                                {"requiredText", x.required ? QStringLiteral("tak") : QString()},
                                {"usedBy", used.join(QStringLiteral(", "))},
                                {"size", x.size ? AdminState::sizeText(*x.size) : QStringLiteral("—")},
                                {"sizeRaw", QVariant::fromValue<qint64>(x.size.value_or(-1))},
                                {"stateText", state}});
            }
            emit section_loaded(QStringLiteral("biosfolder"), {r->folder ? qs(*r->folder) : QString()});
        } else if (section == QStringLiteral("unused")) {
            auto r = client_->unused();
            if (!report(r))
                return;
            for (const api::AdminUnusedItem& x : r->items) {
                out.push_back(QVariantMap{{"title", qs(x.title)},
                                          {"kindText", unused_kind(x.kind)},
                                          {"version", qs(x.label)},
                                          {"size", AdminState::sizeText(x.size)},
                                          {"sizeRaw", QVariant::fromValue<qint64>(x.size)},
                                          {"why", x.replaced ? QStringLiteral("jest nowsza wersja")
                                                             : QStringLiteral("usunięte z serwera")}});
            }
            emit section_loaded(QStringLiteral("unusedinfo"),
                                {QVariantMap{{"held", r->held},
                                             {"count", QVariant::fromValue<qint64>(r->count)},
                                             {"size", AdminState::sizeText(r->bytes)}}});
        } else if (section == QStringLiteral("backup")) {
            auto r = client_->backup();
            if (!report(r))
                return;
            for (const api::AdminBackupCopy& x : r->copies) {
                out.push_back(QVariantMap{{"id", qs(x.name)},
                                          {"when", when(x.at)},
                                          {"size", AdminState::sizeText(x.size)},
                                          {"place", x.delivered ? QStringLiteral("w wybranym folderze")
                                                                : QStringLiteral("tylko na serwerze")},
                                          {"file", qs(x.name)}});
            }
            emit section_loaded(QStringLiteral("backupinfo"),
                                {QVariantMap{{"folder", r->folder ? qs(*r->folder) : QString()},
                                             {"running", r->running},
                                             {"error", r->error ? qs(*r->error) : QString()}}});
        } else if (section == QStringLiteral("gog")) {
            auto r = client_->gog_status();
            if (!report(r))
                return;
            auto m = gog_map(*r);
            if (auto v = client_->gog_verify_status()) {
                m.insert(QStringLiteral("store"), verify_text(*v));
            } else if (v.error().status == 404) {  // brak magazynu GOG
                m.insert(QStringLiteral("store"),
                         QStringLiteral("brak — folder powstanie przy pobraniu pierwszej gry"));
            }
            if (auto e = client_->gog_extras_folder()) {
                m.insert(
                    QStringLiteral("extras"),
                    e->path ? qs(*e->path) : QStringLiteral("nie wybrano, więc dodatki nie są pobierane"));
            }
            if (auto s = client_->settings()) {
                const auto v = s->values.find("gog.auto_download");
                m.insert(QStringLiteral("autoDownload"),
                         v != s->values.end() ? v->second : api::setting_spec("gog.auto_download")->def);
            }
            out.push_back(m);
        }
        emit section_loaded(section, out);
    }

    static QString unused_kind(api::PackageKind kind) {
        using K = api::PackageKind;
        switch (kind) {
            case K::gog_game:
                return QStringLiteral("gra GOG");
            case K::gog_extras:
                return QStringLiteral("dodatki GOG");
            case K::emulator:
                return QStringLiteral("emulator");
            case K::emu_core:
                return QStringLiteral("rdzeń RetroArch");
            case K::bios_set:
                return QStringLiteral("pliki BIOS");
            case K::rom:
                return QStringLiteral("gra na konsolę");
            default:
                return QStringLiteral("pliki pomocnicze");
        }
    }

    static QString verify_text(const api::GogVerifyStatus& v) {
        QString t = QStringLiteral("sprawdzone %1 z %2, naprawione: %3, nieużywane: %4 (%5 GB)")
                        .arg(v.chunks_verified)
                        .arg(v.chunks_total)
                        .arg(v.bad_total)
                        .arg(v.orphan_files)
                        .arg(static_cast<double>(v.orphan_bytes) / 1e9, 0, 'f', 1);
        if (v.micro_deleted > 0) {
            t += QStringLiteral(", usunięte drobne resztki: %1 (%2 MB)")
                     .arg(v.micro_deleted)
                     .arg(static_cast<double>(v.micro_bytes) / 1e6, 0, 'f', 1);
        }
        if (v.job_state == api::ServerJobState::running) {
            t += QStringLiteral(" — sprawdzanie trwa");
        }
        return t;
    }

    static QVariantMap gog_map(const api::GogStatus& s) {
        const QString state = qs(std::string(api::to_string(s.state)));
        return QVariantMap{
            {"state", state},
            {"stateText", s.state == api::GogAccountState::connected ? QStringLiteral("połączone")
                          : s.state == api::GogAccountState::auth_required
                              ? QStringLiteral("wymaga logowania")
                              : QStringLiteral("niepołączone")},
            {"userId", s.gog_user_id ? qs(*s.gog_user_id) : QString()},
            {"owned", s.products_owned},
            {"ingested", s.products_ingested},
            {"refreshed", s.last_library_refresh_at ? when(*s.last_library_refresh_at) : QStringLiteral("—")},
            {"nextCheck", s.next_check_at ? when(*s.next_check_at) : QStringLiteral("—")},
            {"error", s.last_error ? qs(*s.last_error) : QStringLiteral("—")}};
    }

    template <class T>
    bool report(const AdminResult<T>& r) {
        if (!r) {
            emit failed(qs(r.error().message), r.error().status == 0);
            if (r.error().status == 0) {
                client_.reset();  // potok zerwany (np. restart serwera): następne odświeżenie łączy od nowa
            }
        }
        return r.has_value();
    }

    // Wynik zawsze widoczny (wymaganie 2026-12-10): także 0 zadań i brak konta GOG.
    void sync_gog(api::ServerJobKind kind) {
        const auto r = client_->gog_sync(kind);
        const bool check = kind == api::ServerJobKind::gog_check;
        emit failed(r ? AdminState::gogSyncText(check, static_cast<int>(r->job_ids.size()), 0, {})
                      : AdminState::gogSyncText(check, -1, r.error().status, qs(r.error().message)),
                    !r && r.error().status == 0);
        refresh(QStringLiteral("jobs"));
        refresh(QStringLiteral("gog"));
    }

    void import_google(const std::filesystem::path& file) {
        if (report(client_->import_google_client(file))) {
            emit failed(QStringLiteral("Dane Google zapisane, plik JSON usunięty."), false);
        }
        refresh(QStringLiteral("secrets"));
    }

    template <class T>
    void act(const AdminResult<T>& r, std::initializer_list<const char*> sections) {
        if (report(r)) {
            emit failed(QString(), false);  // czyści komunikat
        } else if (r.error().status == 0) {
            emit failed(kUnsure.toString() + qs(r.error().message), true);
        }
        for (const char* s : sections) {
            refresh(QString::fromLatin1(s));
        }
    }

    // Przed każdą akcją: bez połączenia (serwer nie działał przy starcie albo padł) jedna próba połączenia.
    bool ensure_connected() {
        if (!client_) {
            connectTo(pipe_, image_);
        }
        return client_ != nullptr;
    }

    std::unique_ptr<AdminClient> client_;
    std::wstring pipe_;
    std::filesystem::path image_;
    bool connecting_ = false;

    void logo(const QString& product_id) {
        QByteArray bytes;
        if (client_) {
            if (auto r = client_->gog_logo(utf8(product_id)); r && *r) {
                bytes = QByteArray((*r)->data(), static_cast<qsizetype>((*r)->size()));
            }
        }
        emit logo_loaded(product_id, bytes);
    }

signals:
    void connected();
    void failed(const QString& message, bool offline);
    void section_loaded(const QString& section, const QVariantList& items);
    void code_created(const QVariantMap& code);
    void web_loaded(bool google_ready, const QString& redirect_uri);
    void invite_created(const QVariantMap& invite);
    void gog_login_started(const QString& login_id, const QString& url);
    void logo_loaded(const QString& product_id, const QByteArray& bytes);
};

// `image://gog/<id>#n`: logo bieżącej gry z `AdminState` (jedno naraz; `n` wymusza ponowne wczytanie).
class GogLogoProvider : public QQuickImageProvider {
public:
    GogLogoProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& /*id*/, QSize* size, const QSize& requested) override {
        QImage img = AdminState::instance()->logoImage();
        if (size != nullptr) {
            *size = img.size();
        }
        return requested.isValid() && !img.isNull()
                   ? img.scaled(requested, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                   : img;
    }
};

AdminState::AdminState(QObject* parent) : QObject(parent) {
    tick_.setInterval(1000);
    connect(&tick_, &QTimer::timeout, this, &AdminState::rebuildActivity);
    // Każda sekcja na żywo: urządzenia po rejestracji klienta, kody po użyciu, konta, ustawienia — nie tylko
    // to, co zgłasza zdarzenie. Ciche (bez paska „Czekam na serwer”), pomijane, gdy trwa inne wywołanie.
    shown_tick_.setInterval(2000);
    connect(&shown_tick_, &QTimer::timeout, this, [this] {
        if (core_ != nullptr && pending_ == 0 && !shown_.isEmpty()) {
            // Zakładka Aktualizacje nie pobiera co 2 s całej listy ~1000 gier; odświeża kolejkę zadań.
            const QString target = shown_ == QStringLiteral("updates") ? QStringLiteral("jobs") : shown_;
            quietRefresh(target, false);
        }
    });
    jobs_flush_.setInterval(kJobsFlushMs);
    jobs_flush_.setSingleShot(true);
    connect(&jobs_flush_, &QTimer::timeout, this, &AdminState::flushJobs);
    busy_delay_.setInterval(400);
    busy_delay_.setSingleShot(true);
    connect(&busy_delay_, &QTimer::timeout, this, [this] {
        if (pending_ > 0 && busy_text_ != pending_busy_text_) {
            busy_text_ = pending_busy_text_;
            emit busyChanged();
        }
    });
}

void AdminState::showSection(const QString& section) {
    shown_ = section;
    if (core_ == nullptr) {  // testy QML: bez serwera
        last_action_ = QStringLiteral("show:") + section;
        emit lastActionChanged();
        return;
    }
    if (section == QStringLiteral("igdb")) {  // strona pokazuje stan klucza i zadania
        refresh(QStringLiteral("secrets"));
        shown_ = QStringLiteral("jobs");
    } else if (section == QStringLiteral("google")) {
        shown_ = QStringLiteral("secrets");
    } else if (section == QStringLiteral("intervals")) {
        shown_ = QStringLiteral("settings");
    }
    refresh(shown_);
    shown_tick_.start();
}

QString AdminState::autoDownloadText(int mode) {
    switch (mode) {
        case 0:
            return QStringLiteral("nic, gry pobierasz przyciskiem");
        case 1:
            return QStringLiteral("nowe wersje gier, które już ma");
        default:
            return QStringLiteral("wszystkie gry z konta i ich nowe wersje");
    }
}

QString AdminState::jobStateText(const QString& state) {
    static const QHash<QString, QString> kStates{{"queued", "w kolejce"},     {"running", "trwa"},
                                                 {"paused", "wstrzymane"},    {"retry_wait", "ponowi próbę"},
                                                 {"failed", "nie udało się"}, {"completed", "zakończone"},
                                                 {"cancelled", "anulowane"}};
    return kStates.value(state, state);
}

QString AdminState::jobStartText(qint64 next) {
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(next);
    if (next <= QDateTime::currentMSecsSinceEpoch() + 60'000) {
        return {};
    }
    return QLocale(QLocale::Polish)
        .toString(at, at.date() == QDate::currentDate() ? QStringLiteral("'dziś o' HH:mm")
                                                        : QStringLiteral("d MMMM, HH:mm"));
}

// Treść błędu z serwera (krótki opis techniczny, np. „GOG niedostępny: chunk <md5>”) → zdanie dla człowieka.
QString AdminState::jobNoteText(const QString& detail) {
    if (detail.isEmpty()) {
        return {};
    }
    struct Rule {
        const char* prefix;
        const char* text;
    };
    static constexpr std::array<Rule, 14> kRules{{
        {"GOG niedostępny", "GOG nie odpowiada albo odmówił pobrania pliku"},
        {"konto GOG wymaga logowania", "konto GOG wymaga ponownego logowania (dział GOG, zakładka „Konto”)"},
        {"baza", "błąd bazy danych serwera"},
        {"zapis", "nie udało się zapisać na dysku serwera"},
        {"magazyn", "nie udało się zapisać na dysku serwera"},
        {"secure_link", "GOG nie wydał adresu pobierania"},
        {"open_link", "GOG nie wydał adresu pobierania bibliotek"},
        {"niepoprawny adres meta", "GOG podał nieznany adres opisu wersji gry"},
        {"meta buildu", "nie udało się pobrać opisu wersji gry"},
        {"lista buildów", "nie udało się pobrać listy wersji gry"},
        {"build zniknął", "GOG wycofał tę wersję gry; sprawdź nowe wersje jeszcze raz"},
        {"chunk", "pobrany plik jest uszkodzony"},
        {"wycinek SFC", "pobrany plik jest uszkodzony"},
        {"extras", "nie udało się pobrać dodatków"},
    }};
    for (const Rule& r : kRules) {
        if (detail.startsWith(QString::fromUtf8(r.prefix))) {
            return QString::fromUtf8(r.text);
        }
    }
    // Nazwa pliku w GOG w postaci odrzucanej przez manifest: pokaż ją, inaczej nie wiadomo, który plik.
    if (const qsizetype at = detail.indexOf(QStringLiteral("spoza NFC: ")); at >= 0) {
        return QStringLiteral("GOG podał nazwę pliku w niedozwolonej postaci: ") + detail.mid(at + 11);
    }
    if (detail.contains(QStringLiteral("manifest")) || detail.contains(QStringLiteral("stan pobierania")) ||
        detail.contains(QStringLiteral("repozytorium")) ||
        detail.contains(QStringLiteral("repository.json")) || detail.contains(QStringLiteral("files.bin")) ||
        detail.contains(QStringLiteral("SFC"))) {
        return QStringLiteral("nie udało się odczytać listy plików gry");
    }
    // Nieznany opis: bez hashy i długich numerów.
    static const QRegularExpression kIds(QStringLiteral("\\s*\\b[0-9a-f]{16,}\\b|\\s*\\b\\d{8,}\\b"));
    return QString(detail).remove(kIds).trimmed();
}

QString AdminState::gogGameText(const QString& state, const QString& error) {
    if (state == QStringLiteral("ingested")) {
        return QStringLiteral("pobrana");
    }
    if (state == QStringLiteral("ingesting")) {
        return QStringLiteral("pobieranie");
    }
    if (state == QStringLiteral("queued")) {
        return QStringLiteral("w kolejce do pobrania");
    }
    if (state == QStringLiteral("excluded")) {
        return QStringLiteral("usunięta z serwera");
    }
    if (state == QStringLiteral("update_available")) {
        return QStringLiteral("jest nowa wersja");
    }
    if (state == QStringLiteral("failed")) {
        return QStringLiteral("błąd: ") + jobNoteText(error);
    }
    return QStringLiteral("niepobrana");
}

QString AdminState::sizeText(qint64 bytes) {
    if (bytes < 0) {
        return QStringLiteral("—");
    }
    if (bytes == 0) {
        return QStringLiteral("0 B");
    }
    constexpr double kGb = 1e9;
    constexpr double kMb = 1e6;
    const auto b = static_cast<double>(bytes);
    return b >= kGb ? QString::number(b / kGb, 'f', 1) + QStringLiteral(" GB")
                    : QString::number(std::max(1.0, b / kMb), 'f', 0) + QStringLiteral(" MB");
}

QString AdminState::gogSyncText(bool check, int jobs, int status, const QString& error) {
    if (jobs < 0) {
        return status == 409 ? QStringLiteral("Najpierw zaloguj konto GOG (ZALOGUJ)") : error;
    }
    if (!check) {
        return QStringLiteral("Pobieram listę gier GOG");
    }
    return jobs == 0 ? QStringLiteral("Brak gier GOG do sprawdzenia — najpierw SPRAWDŹ NOWE WERSJE")
                     : QStringLiteral("Sprawdzam gry GOG: %1").arg(jobs);
}

QString AdminState::etaText(qint64 done0, qint64 done, qint64 total, qint64 elapsedMs) {
    if (total <= 0) {
        return elapsedMs >= kEtaAfterMs
                   ? QStringLiteral("trwa %1, czas nieznany").arg(duration_text(elapsedMs))
                   : QString();
    }
    if (elapsedMs < kEtaAfterMs || done <= done0) {
        return QStringLiteral("szacuję czas…");
    }
    const double rest = static_cast<double>(total - done) * static_cast<double>(elapsedMs) /
                        static_cast<double>(done - done0);
    return QStringLiteral("zostało ") + duration_text(static_cast<qint64>(rest));
}

QStringList AdminState::sectionsFor(const QString& kind) {
    QStringList out;
    if (kind.startsWith(QStringLiteral("gog_"))) {
        out << QStringLiteral("gog") << QStringLiteral("goggames") << QStringLiteral("gogextras");
    }
    static const QStringList kLibrary{"gog_ingest",  "rom_index",      "dat_load",
                                      "media_fetch", "launchbox_sync", "description_resolve"};
    if (kLibrary.contains(kind)) {
        out << QStringLiteral("roots") << QStringLiteral("platforms");
    }
    if (kind.startsWith(QStringLiteral("emu_"))) {
        out << QStringLiteral("emulators") << QStringLiteral("platforms") << QStringLiteral("bios");
    }
    if (kind == QStringLiteral("client_release_check")) {
        out << QStringLiteral("update");
    }
    return out;
}

// Dolna belka (5c-27): po prawej bieżące zadanie (trwające; pobieranie gry przed innymi), po lewej reszta
// aktywnych — trwające, wstrzymane i ponawiane, potem w kolejce. Nowe zadania nie wypychają trwającego.
void AdminState::rebuildActivity() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QLocale pl(QLocale::Polish);
    struct Line {
        int rank = 0;  // 0 trwa, 1 wstrzymane/ponawiane, 2 w kolejce
        QString what, detail;
        QVariantMap row;
        bool due = false;  // termin minął: czeka tylko na trwające zadanie
    };
    std::vector<Line> active;
    std::map<qint64, Track> seen;
    for (const QVariant& v : jobs_) {
        const QVariantMap j = v.toMap();
        const QString state = j.value(QStringLiteral("state")).toString();
        if (state != QStringLiteral("queued") && state != QStringLiteral("running") &&
            state != QStringLiteral("paused") && state != QStringLiteral("retry_wait")) {
            continue;
        }
        const qint64 id = j.value(QStringLiteral("id")).toLongLong();
        const qint64 done = j.value(QStringLiteral("done")).toLongLong();
        const qint64 total = j.value(QStringLiteral("total")).toLongLong();
        const QString phase = j.value(QStringLiteral("phase")).toString();
        // Czas liczy się od uruchomienia. Między krokami zadanie bywa na chwilę „w kolejce”: to dalej ta sama
        // praca.
        const bool working = state == QStringLiteral("running") ||
                             (state == QStringLiteral("queued") &&
                              jobStartText(j.value(QStringLiteral("next")).toLongLong()).isEmpty());
        Track t = track_.contains(id) ? track_.at(id) : Track{now, done, phase};
        if (!working || t.phase != phase) {
            t = Track{now, done, phase};
        }
        seen[id] = t;
        Line line;
        line.what = j.value(QStringLiteral("what")).toString();
        line.rank = state == QStringLiteral("running") ? 0 : state == QStringLiteral("queued") ? 2 : 1;
        QVariantMap row{
            {"fraction", j.value(QStringLiteral("fraction"), -1.0)},
            {"title", line.what},
            {"gameTitle", j.value(QStringLiteral("gameTitle"), line.what)},
            {"kind", j.value(QStringLiteral("kind"))},
            {"productId", j.value(QStringLiteral("kind")).toString() == QStringLiteral("gog_ingest")
                              ? j.value(QStringLiteral("target")).toString()
                              : QString()}};
        const QString start = jobStartText(j.value(QStringLiteral("next")).toLongLong());
        if (state == QStringLiteral("queued") && !start.isEmpty()) {
            line.detail = QStringLiteral("zaplanowane: ") + start;
        } else if (state == QStringLiteral("queued")) {
            line.due = true;
            line.detail = QStringLiteral("w kolejce, ruszy za chwilę");
        } else if (state == QStringLiteral("paused")) {
            line.detail = QStringLiteral("wstrzymane");
        } else if (state == QStringLiteral("retry_wait")) {
            const QString note = j.value(QStringLiteral("note")).toString();
            line.detail =
                (note.isEmpty() ? QStringLiteral("błąd, ponowię ") : note + QStringLiteral("; ponowię ")) +
                (start.isEmpty() ? QStringLiteral("za chwilę") : start);
        } else {
            const bool bytes = in_bytes(j.value(QStringLiteral("kind")).toString(), phase);
            QString amount = phase.isEmpty() ? QString() : phase_label(phase);
            if (total > 0) {
                amount += (amount.isEmpty() ? QString() : QStringLiteral(": ")) +
                          QStringLiteral("%1 z %2").arg(amount_text(done, bytes, pl),
                                                        amount_text(total, bytes, pl));
            } else if (done > 0 && !bytes) {  // liczba bez sumy (np. skan katalogów ROM-ów: pliki znalezione)
                amount += (amount.isEmpty() ? QString() : QStringLiteral(": ")) + pl.toString(done);
            }
            const qint64 elapsed = now - t.since;
            QString speed;
            if (bytes && elapsed >= kEtaAfterMs && done > t.done0) {  // średnia od początku fazy
                speed = amount_text((done - t.done0) * 1000 / elapsed, true, pl) + QStringLiteral("/s");
            }
            const QString eta = etaText(t.done0, done, total, elapsed);
            row.insert(QStringLiteral("amount"), amount);
            row.insert(QStringLiteral("speed"), speed);
            row.insert(QStringLiteral("eta"), eta);
            QStringList parts;
            for (const QString& s : {amount, speed, eta}) {
                if (!s.isEmpty()) {
                    parts << s;
                }
            }
            line.detail = parts.join(QStringLiteral(", "));
        }
        line.row = row;
        active.push_back(std::move(line));
    }
    track_ = std::move(seen);
    std::ranges::stable_sort(active, {}, &Line::rank);
    // Bieżące: pierwsze trwające pobieranie gry, inaczej pierwsze trwające.
    auto cur = std::ranges::find_if(active, [](const Line& l) {
        return l.rank == 0 && l.row.value(QStringLiteral("kind")).toString() == QStringLiteral("gog_ingest");
    });
    if (cur == active.end()) {
        cur = std::ranges::find_if(active, [](const Line& l) { return l.rank == 0; });
    }
    QVariantMap current;
    if (cur != active.end()) {
        current = cur->row;
        current.insert(QStringLiteral("detail"), cur->detail);
        active.erase(cur);
        const QString eta = current.value(QStringLiteral("eta")).toString();
        for (Line& l : active) {
            if (l.due) {
                l.detail = QStringLiteral("w kolejce, ruszy po trwającym zadaniu") +
                           (eta.startsWith(QStringLiteral("zostało")) ? QStringLiteral(" (%1)").arg(eta)
                                                                      : QString());
            }
        }
    }
    QVariantList lines;
    for (const Line& l : active) {
        if (lines.size() == kActivityLines) {
            break;
        }
        lines.push_back(
            QVariantMap{{"text", l.detail.isEmpty() ? l.what : l.what + QStringLiteral(" — ") + l.detail},
                        {"fraction", l.row.value(QStringLiteral("fraction"))}});
    }
    if (const auto more = static_cast<qsizetype>(active.size()) - lines.size(); more > 0) {
        lines.push_back(QVariantMap{{"text", QStringLiteral("i %1 innych").arg(more)}, {"fraction", -1.0}});
    }
    if (lines.isEmpty() && current.isEmpty()) {
        tick_.stop();
    } else if (!tick_.isActive()) {
        tick_.start();
    }
    if (lines != activity_) {
        activity_ = lines;
        emit activityChanged();
    }
    // Gra bez logo (grafiki jeszcze się pobierają): ponowna prośba co 30 s.
    constexpr qint64 kLogoRetryMs = 30'000;
    if (current == current_ && current_logo_.isEmpty() && now - logo_asked_ >= kLogoRetryMs &&
        !current_.value(QStringLiteral("productId")).toString().isEmpty()) {
        loadLogo(current_.value(QStringLiteral("productId")).toString());
    }
    if (current != current_) {
        const bool logo =
            current.value(QStringLiteral("productId")) != current_.value(QStringLiteral("productId"));
        current_ = current;
        emit currentChanged();
        if (logo) {
            loadLogo(current_.value(QStringLiteral("productId")).toString());
        }
    }
}

// Sekcje zależne od zadania: w trakcie najwyżej co 2 s, po końcu zawsze; bez paska „Czekam na serwer”.
void AdminState::liveRefresh(const QString& kind, bool finished) {
    if (core_ == nullptr) {
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool bulk_check = kind == QStringLiteral("gog_check");
    for (const QString& s : sectionsFor(kind)) {
        qint64& last = refreshed_[s];
        const bool heavy = s == QStringLiteral("goggames") || s == QStringLiteral("gogextras") ||
                           s == QStringLiteral("bios");  // serwer czyta pliki BIOS z dysku
        const qint64 interval = heavy ? kGogGamesLiveMs : kLiveRefreshMs;
        if ((!finished || (bulk_check && heavy)) && now - last < interval) {
            continue;
        }
        last = now;
        quietRefresh(s, finished);
    }
}

void AdminState::quietRefresh(const QString& section, bool again) {
    if (!quiet_.start(section.toStdString(), again)) {
        return;
    }
    QMetaObject::invokeMethod(
        core_,
        [this, c = core_, section] {
            c->refresh(section);
            QMetaObject::invokeMethod(
                this,
                [this, section] {
                    if (quiet_.done(section.toStdString())) {
                        quietRefresh(section, false);
                    }
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

AdminState::~AdminState() {
    stop();
}

void AdminState::stop() {
    stopping_ = true;
    // Zawieszony serwer nie odpowiada na potoku: wątki kończy wtedy koniec procesu.
    constexpr int kStopMs = 5000;
    if (events_.joinable()) {
        if (events_end_.wait_for(std::chrono::milliseconds(kStopMs)) == std::future_status::ready) {
            events_.join();
        } else {
            events_.detach();
        }
    }
    if (core_ != nullptr) {
        worker_.quit();
        if (worker_.wait(kStopMs)) {
            core_ = nullptr;
        }
    }
}

QImage AdminState::logoImage() const {
    const QMutexLocker lock(&logo_mu_);
    return logo_;
}

// Logo bieżącej gry: w tle z serwera; do czasu wczytania (i gdy gra nie ma grafik) QML pokazuje tytuł.
void AdminState::loadLogo(const QString& product_id) {
    if (!current_logo_.isEmpty()) {
        current_logo_.clear();
        emit currentLogoChanged();
    }
    if (product_id.isEmpty() || core_ == nullptr) {
        return;
    }
    logo_asked_ = QDateTime::currentMSecsSinceEpoch();
    QMetaObject::invokeMethod(core_, [c = core_, product_id] { c->logo(product_id); }, Qt::QueuedConnection);
}

void AdminState::setLogo(const QString& product_id, const QByteArray& bytes) {
    if (product_id != current_.value(QStringLiteral("productId")).toString()) {
        return;  // bieżąca gra zmieniła się w trakcie wczytywania
    }
    QImage img = QImage::fromData(bytes);
    if (img.isNull()) {
        return;
    }
    {
        const QMutexLocker lock(&logo_mu_);
        logo_ = std::move(img);
    }
    current_logo_ = QStringLiteral("image://gog/%1#%2").arg(product_id).arg(++logo_seq_);
    emit currentLogoChanged();
}

AdminState* AdminState::instance() {
    static auto* state = new AdminState();  // żyje do końca procesu, właściciel: C++
    return state;
}

AdminState* AdminState::create(QQmlEngine* qml, QJSEngine* /*js*/) {
    AdminState* s = instance();
    QQmlEngine::setObjectOwnership(s, QQmlEngine::CppOwnership);
    if (qml != nullptr && qml->imageProvider(QStringLiteral("gog")) == nullptr) {
        qml->addImageProvider(QStringLiteral("gog"), new GogLogoProvider);  // NOLINT(*-owning-memory): silnik
    }
    return s;
}

void AdminState::setMessage(const QString& m) {
    if (m != message_) {
        message_ = m;
        emit messageChanged();
    }
}

namespace {

void decorateOneJob(QVariantMap& j, const QHash<QString, QString>& titles) {
    QString what = kind_label(j.value(QStringLiteral("kind")).toString());
    QString target = j.value(QStringLiteral("target")).toString();
    if (target.startsWith(QStringLiteral("system:"))) {
        target = target.mid(7);  // skan jednej platformy
    } else if (target.startsWith(QStringLiteral("variant:"))) {
        target = QStringLiteral("jednej gry");
    } else if (j.value(QStringLiteral("kind")).toString() == QStringLiteral("rom_index") ||
               j.value(QStringLiteral("kind")).toString() == QStringLiteral("description_resolve")) {
        target.clear();  // numer folderu albo „checksums”: nazwa zadania i faza mówią wszystko
    }
    if (!target.isEmpty()) {
        const QString title = titles.value(target);
        what += title.isEmpty() ? QStringLiteral(" ") + target : QStringLiteral(": ") + title;
        j.insert(QStringLiteral("gameTitle"), title.isEmpty() ? target : title);
    }
    const QString phase = j.value(QStringLiteral("phase")).toString();
    const qint64 total = j.value(QStringLiteral("total")).toLongLong();
    const qint64 done = j.value(QStringLiteral("done")).toLongLong();
    const bool bytes = in_bytes(j.value(QStringLiteral("kind")).toString(), phase);
    const QLocale pl(QLocale::Polish);
    QString progress =
        total > 0 ? QStringLiteral("%1 z %2").arg(amount_text(done, bytes, pl), amount_text(total, bytes, pl))
                  : QStringLiteral("—");
    if (!phase.isEmpty() && total > 0) {
        progress = phase_label(phase) + QStringLiteral(": ") + progress;
    }
    const QString state = j.value(QStringLiteral("state")).toString();
    const bool live = state == QStringLiteral("running") || state == QStringLiteral("paused") ||
                      state == QStringLiteral("retry_wait");
    j.insert(QStringLiteral("fraction"),
             live && total > 0 ? static_cast<double>(done) / static_cast<double>(total) : -1.0);
    QString state_text = AdminState::jobStateText(state);
    if (state == QStringLiteral("queued") || state == QStringLiteral("retry_wait")) {
        const QString start = AdminState::jobStartText(j.value(QStringLiteral("next")).toLongLong());
        if (state == QStringLiteral("queued") && !start.isEmpty()) {
            state_text = QStringLiteral("zaplanowane");
        }
        j.insert(QStringLiteral("waiting"), !start.isEmpty());
        progress = start.isEmpty() ? QStringLiteral("ruszy za chwilę") : QStringLiteral("ruszy ") + start;
    }
    j.insert(QStringLiteral("what"), what);
    j.insert(QStringLiteral("phaseText"), phase_label(phase));
    j.insert(QStringLiteral("stateText"), state_text);
    j.insert(QStringLiteral("progressText"), progress);
    j.insert(QStringLiteral("note"), AdminState::jobNoteText(j.value(QStringLiteral("error")).toString()));
}

QHash<QString, QString> gameTitles(const QVariantList& games) {
    QHash<QString, QString> titles;
    for (const QVariant& g : games) {
        const QVariantMap m = g.toMap();
        titles.insert(m.value(QStringLiteral("productId")).toString(),
                      m.value(QStringLiteral("title")).toString());
    }
    return titles;
}

}  // namespace

void AdminState::decorateJobs() {
    const QHash<QString, QString> titles = gameTitles(goggames_);
    for (QVariant& v : jobs_) {
        QVariantMap j = v.toMap();
        decorateOneJob(j, titles);
        v = j;
    }
    emit jobsChanged();
    rebuildActivity();
}

void AdminState::flushJobs() {
    emit jobsChanged();
    if (pending_jobs_activity_) {
        pending_jobs_activity_ = false;
        rebuildActivity();
    }
}

void AdminState::applyJobEvent(qint64 id, const QString& state, qint64 done, qint64 total,
                               const QString& kind, const QString& phase, const QString& target, qint64 next,
                               bool finished) {
    if (locally_cancelled_jobs_.contains(id)) {
        return;
    }
    QHash<QString, QString> one_title;
    if (!target.isEmpty()) {
        for (const QVariant& g : goggames_) {
            const QVariantMap m = g.toMap();
            if (m.value(QStringLiteral("productId")).toString() == target) {
                one_title.insert(target, m.value(QStringLiteral("title")).toString());
                break;
            }
        }
    }
    bool found = false;
    for (QVariant& v : jobs_) {
        QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toLongLong() == id) {
            m.insert(QStringLiteral("state"), state);
            m.insert(QStringLiteral("done"), done);
            m.insert(QStringLiteral("total"), total);
            m.insert(QStringLiteral("phase"), phase);
            m.insert(QStringLiteral("next"), next);
            m.insert(QStringLiteral("progress"), progress_text(done, total));
            decorateOneJob(m, one_title);
            v = m;
            found = true;
            break;
        }
    }
    if (!found) {
        QVariantMap m{{"id", id},         {"kind", kind},   {"state", state},
                      {"done", done},     {"total", total}, {"phase", phase},
                      {"target", target}, {"next", next},   {"progress", progress_text(done, total)}};
        decorateOneJob(m, one_title);
        jobs_.push_front(std::move(m));
    }
    if (finished || !jobs_flush_.isActive()) {
        pending_jobs_activity_ = true;
        if (finished) {
            jobs_flush_.stop();
            flushJobs();
        } else {
            jobs_flush_.start();
        }
    } else {
        pending_jobs_activity_ = true;
    }
    liveRefresh(kind, finished);
}

void AdminState::applySection(const QString& name, const QVariantList& items) {
    if (name == QStringLiteral("requests")) {
        requests_ = items;
        emit requestsChanged();
    } else if (name == QStringLiteral("users")) {
        users_ = items;
        emit usersChanged();
    } else if (name == QStringLiteral("codes")) {
        codes_ = items;
        emit codesChanged();
    } else if (name == QStringLiteral("web")) {
        web_rows_ = items;
        emit webChanged();
    } else if (name == QStringLiteral("devices")) {
        devices_ = items;
        emit devicesChanged();
    } else if (name == QStringLiteral("jobs")) {
        jobs_flush_.stop();
        pending_jobs_activity_ = false;
        locally_cancelled_jobs_.clear();
        jobs_ = items;
        decorateJobs();
    } else if (name == QStringLiteral("settings")) {
        settings_ = items;
        emit settingsChanged();
    } else if (name == QStringLiteral("secrets")) {
        QVariantMap map;
        for (const QVariant& v : items) {
            const QVariantMap row = v.toMap();
            map.insert(row.value(QStringLiteral("name")).toString(),
                       row.value(QStringLiteral("set")).toBool());
        }
        secrets_ = std::move(map);
        emit secretsChanged();
    } else if (name == QStringLiteral("roots")) {
        roots_ = items;
        emit rootsChanged();
    } else if (name == QStringLiteral("goggames")) {
        goggames_ = items;
        emit goggamesChanged();
        decorateJobs();  // tytuły gier w zadaniach
    } else if (name == QStringLiteral("gogextras")) {
        gogextras_ = items;
        emit gogextrasChanged();
    } else if (name == QStringLiteral("platforms")) {
        platforms_ = items;
        emit platformsChanged();
    } else if (name == QStringLiteral("emulators")) {
        emulators_ = items;
        emit emulatorsChanged();
    } else if (name == QStringLiteral("bios")) {
        bios_ = items;
        emit biosChanged();
    } else if (name == QStringLiteral("biosfolder")) {
        bios_folder_ = items.value(0).toString();
        emit biosChanged();
    } else if (name == QStringLiteral("unused")) {
        unused_ = items;
        emit unusedChanged();
    } else if (name == QStringLiteral("unusedinfo")) {
        unused_info_ = items.value(0).toMap();
        emit unusedChanged();
    } else if (name == QStringLiteral("backup")) {
        backup_ = items;
        emit backupChanged();
    } else if (name == QStringLiteral("listen")) {
        // Odświeżane co 2 s: bez zmiany nie ma sygnału, bo formularz adresu wróciłby do obecnych wartości.
        if (const QVariantMap now = items.value(0).toMap(); now != listen_) {
            listen_ = now;
            emit listenChanged();
        }
    } else if (name == QStringLiteral("update")) {
        update_ = items.value(0).toMap();
        emit updateChanged();
    } else if (name == QStringLiteral("backupinfo")) {
        backup_info_ = items.value(0).toMap();
        emit backupChanged();
    } else if (name == QStringLiteral("gog")) {
        gog_ = items.value(0).toMap();
        emit gogChanged();
        if (gog_.value(QStringLiteral("state")) == QStringLiteral("connected") && !gog_login_url_.isEmpty()) {
            gog_login_id_.clear();
            gog_login_url_.clear();
            emit gogLoginUrlChanged();
        }
    }
}

void AdminState::setSection(const QString& name, const QVariantList& items) {
    applySection(name, items);
    if (connection_ != QStringLiteral("ready")) {
        connection_ = QStringLiteral("ready");
        emit connectionChanged();
    }
}

template <class F>
void AdminState::post(F&& f, const QString& testAction, const QString& busyText) {
    if (core_ == nullptr) {  // testy QML: bez serwera
        last_action_ = testAction;
        emit lastActionChanged();
        return;
    }
    ++pending_;
    pending_busy_text_ = busyText;
    if (busy_text_.isEmpty() && !busy_delay_.isActive()) {
        busy_delay_.start();
    }
    QMetaObject::invokeMethod(
        core_,
        [this, c = core_, f = std::forward<F>(f)]() mutable {
            try {
                if (c->ensure_connected()) {
                    f();
                }
            } catch (const std::exception& e) {
                QMetaObject::invokeMethod(
                    this, [this, msg = QString::fromUtf8(e.what())] { setMessage(msg); },
                    Qt::QueuedConnection);
            } catch (...) {
                QMetaObject::invokeMethod(
                    this, [this] { setMessage(QStringLiteral("Nieznany błąd wątku panelu.")); },
                    Qt::QueuedConnection);
            }
            QMetaObject::invokeMethod(
                this,
                [this] {
                    if (--pending_ == 0) {
                        busy_delay_.stop();
                        pending_busy_text_.clear();
                        if (!busy_text_.isEmpty()) {
                            busy_text_.clear();
                            emit busyChanged();
                        }
                    }
                },
                Qt::QueuedConnection);
        },
        Qt::QueuedConnection);
}

void AdminState::start(std::wstring pipe, std::filesystem::path server_image) {
    pipe_ = std::move(pipe);
    image_ = std::move(server_image);
    core_ = new AdminWorker();  // NOLINT(cppcoreguidelines-owning-memory): usuwany przez deleteLater wątku
    core_->moveToThread(&worker_);
    connect(&worker_, &QThread::finished, core_, &QObject::deleteLater);
    connect(core_, &AdminWorker::connected, this, [this] {
        connection_ = QStringLiteral("ready");
        emit connectionChanged();
        if (!message_.startsWith(kUnsure)) {
            setMessage({});
        }
        if (!events_.joinable()) {
            std::packaged_task<void()> loop([this] { eventsLoop(); });
            events_end_ = loop.get_future();
            events_ = std::thread(std::move(loop));
        }
    });
    connect(core_, &AdminWorker::failed, this, [this](const QString& m, bool offline) {
        if (!offline || m.startsWith(kUnsure) || !message_.startsWith(kUnsure)) {
            setMessage(m);
        }
        if (offline) {
            connection_ = QStringLiteral("offline");
            emit connectionChanged();
        }
    });
    connect(core_, &AdminWorker::section_loaded, this, &AdminState::applySection);
    connect(core_, &AdminWorker::code_created, this, [this](const QVariantMap& code) {
        new_code_ = code;
        emit newCodeChanged();
    });
    connect(core_, &AdminWorker::web_loaded, this, [this](bool ready, const QString& uri) {
        web_ = QVariantMap{{"googleReady", ready}, {"redirectUri", uri}};
        emit webChanged();
    });
    connect(core_, &AdminWorker::invite_created, this, [this](const QVariantMap& invite) {
        new_invite_ = invite;
        emit newInviteChanged();
    });
    connect(core_, &AdminWorker::logo_loaded, this, &AdminState::setLogo);
    connect(core_, &AdminWorker::gog_login_started, this, [this](const QString& id, const QString& url) {
        gog_login_id_ = id;
        gog_login_url_ = url;
        emit gogLoginUrlChanged();
    });
    worker_.start();
    QMetaObject::invokeMethod(
        core_, [c = core_, p = pipe_, i = image_] { c->connectTo(p, i); }, Qt::QueuedConnection);
}

// Kanał zdarzeń: zgłoszenie → odśwież zgłoszenia; postęp → zaktualizuj wiersz zadania na wątku UI.
void AdminState::eventsLoop() {
    while (!stopping_) {
        try {
            auto c = AdminClient::connect(pipe_, image_);
            auto ev = c ? c->open_events()
                        : AdminResult<srv::admin_ipc::PipeClient::Events>(std::unexpected(c.error()));
            while (ev && !stopping_) {
                auto text = ev->read(std::chrono::milliseconds(250));
                if (!text) {
                    break;  // rozłączony: ponowne połączenie niżej
                }
                if (!*text) {
                    continue;
                }
                const auto frame = api::parse_event_frame(**text, api::kMaxServerFrame);
                if (!frame) {
                    continue;
                }
                if (std::holds_alternative<api::GogAuthRequiredEvent>(frame->data)) {
                    QMetaObject::invokeMethod(
                        this,
                        [this] {
                            setMessage(QStringLiteral(
                                "GOG wymaga ponownego logowania (dział GOG, zakładka „Konto”)"));
                            refresh(QStringLiteral("gog"));
                        },
                        Qt::QueuedConnection);
                } else if (std::holds_alternative<api::EnrollRequestedEvent>(frame->data)) {
                    QMetaObject::invokeMethod(
                        this, [this] { refresh(QStringLiteral("requests")); }, Qt::QueuedConnection);
                } else if (const auto* j = std::get_if<api::JobProgressEvent>(&frame->data)) {
                    const qint64 id = j->job_id;
                    const QString state = qs(std::string(api::to_string(j->state)));
                    const qint64 done = j->done;
                    const qint64 total = j->total;
                    const QString kind = qs(std::string(api::to_string(j->kind)));
                    const QString phase = qs(j->phase.value_or(std::string{}));
                    const QString target = qs(j->target.value_or(std::string{}));
                    const qint64 next = j->next_run_at;
                    const bool finished = j->state == api::ServerJobState::completed ||
                                          j->state == api::ServerJobState::failed ||
                                          j->state == api::ServerJobState::cancelled;
                    QMetaObject::invokeMethod(
                        this,
                        [this, id, state, done, total, kind, phase, target, next, finished] {
                            applyJobEvent(id, state, done, total, kind, phase, target, next, finished);
                        },
                        Qt::QueuedConnection);
                }
            }
        } catch (...) {
            // Nie dopuść do wyjścia wyjątku z wątku `std::thread` (brak `std::terminate`).
        }
        for (int i = 0; i < 20 && !stopping_; ++i) {  // 5 s przed ponownym połączeniem
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }
}

void AdminState::refresh(const QString& section) {
    post([c = core_, section] { c->refresh(section); }, QStringLiteral("refresh:") + section);
}

void AdminState::decide(qint64 requestId, bool allow) {
    post([c = core_, requestId,
          allow] { c->act(c->client_->decide(requestId, allow), {"requests", "devices"}); },
         QStringLiteral("decide:%1:%2").arg(requestId).arg(allow ? 1 : 0));
}

void AdminState::createUser(const QString& login, const QString& password, bool admin) {
    const api::AdminUserCreate u{utf8(login), utf8(password),
                                 admin ? api::UserRole::admin : api::UserRole::user, std::nullopt};
    post([c = core_, u] { c->act(c->client_->create_user(u), {"users"}); },
         QStringLiteral("createUser:") + login);
}

void AdminState::setDisabled(qint64 userId, bool disabled) {
    post([c = core_, userId, disabled] { c->act(c->client_->set_disabled(userId, disabled), {"users"}); },
         QStringLiteral("setDisabled:%1:%2").arg(userId).arg(disabled ? 1 : 0));
}

void AdminState::createCode(qint64 userId) {
    post(
        [c = core_, userId] {
            auto r = c->client_->create_enroll_code(userId);
            if (r) {
                emit c->code_created(QVariantMap{
                    {"code", qs(r->code)}, {"link", qs(r->enroll_uri)}, {"expires", when(r->expires_at)}});
            }
            c->act(r, {"codes"});
        },
        QStringLiteral("createCode:%1").arg(userId));
}

void AdminState::revokeCode(qint64 codeId) {
    post([c = core_, codeId] { c->act(c->client_->revoke_enroll_code(codeId), {"codes"}); },
         QStringLiteral("revokeCode:%1").arg(codeId));
}

void AdminState::createInvite(const QString& email, const QString& login) {
    api::WebInviteCreate i{email.trimmed().toStdString(), std::nullopt};
    if (!login.trimmed().isEmpty()) {
        i.login = login.trimmed().toLower().toStdString();
    }
    post(
        [c = core_, i] {
            auto r = c->client_->create_web_invite(i);
            if (r) {
                emit c->invite_created(QVariantMap{{"email", qs(i.email)}, {"url", qs(r->url)}});
            }
            c->act(r, {"web"});
        },
        QStringLiteral("createInvite:") + email + QLatin1Char(':') + login);
}

void AdminState::removeWeb(qint64 id, bool invite) {
    post(
        [c = core_, id, invite] {
            c->act(invite ? c->client_->delete_web_invite(id) : c->client_->unlink_google(id), {"web"});
        },
        QStringLiteral("removeWeb:%1:%2").arg(id).arg(invite ? 1 : 0));
}

void AdminState::revokeDevice(qint64 deviceId) {
    post([c = core_, deviceId] { c->act(c->client_->revoke_device(deviceId), {"devices"}); },
         QStringLiteral("revokeDevice:%1").arg(deviceId));
}

void AdminState::deleteUnused() {
    post([c = core_] { c->act(c->client_->delete_unused(), {"unused", "jobs"}); },
         QStringLiteral("deleteUnused"));
}

void AdminState::checkEmulators() {
    post([c = core_] { c->act(c->client_->start_job(api::ServerJobKind::emu_check), {"jobs"}); },
         QStringLiteral("checkEmulators"));
}

void AdminState::approveEmulator(const QString& id, qint64 releaseId, const QString& sha256) {
    post([c = core_, i = utf8(id), releaseId,
          s = utf8(sha256)] { c->act(c->client_->approve_emulator(i, releaseId, s), {"emulators", "jobs"}); },
         QStringLiteral("approveEmulator:%1:%2:%3").arg(id).arg(releaseId).arg(sha256));
}

void AdminState::emulatorAction(const QString& id, qint64 releaseId, const QString& action) {
    post([c = core_, i = utf8(id), releaseId,
          a = utf8(action)] { c->act(c->client_->emulator_action(i, releaseId, a), {"emulators"}); },
         QStringLiteral("emulatorAction:%1:%2:%3").arg(id).arg(releaseId).arg(action));
}

void AdminState::updateCore(const QString& core) {
    post([c = core_, n = utf8(core)] { c->act(c->client_->update_core(n), {"jobs"}); },
         QStringLiteral("updateCore:") + core);
}

void AdminState::setPlatformEmulator(const QString& id, const QString& key) {
    std::optional<api::EmulatorChoice> choice;
    if (const QStringList p = key.split(u'|'); p.size() == 3) {
        const auto channel = api::parse<api::ReleaseChannel>(utf8(p[2]));
        if (!channel) {
            return;
        }
        choice = api::EmulatorChoice{
            utf8(p[0]), p[1].isEmpty() ? std::nullopt : std::optional<std::string>(utf8(p[1])), *channel};
    }
    post([c = core_, i = utf8(id),
          choice] { c->act(c->client_->set_platform_emulator(i, choice), {"platforms", "jobs"}); },
         QStringLiteral("setPlatformEmulator:%1:%2").arg(id, key));
}

void AdminState::scanPlatform(const QString& id) {
    post([c = core_, i = utf8(id)] { c->act(c->client_->scan_platform(i), {"jobs"}); },
         QStringLiteral("scanPlatform:") + id);
}

void AdminState::setBiosFolder(const QString& path) {
    post([c = core_, p = utf8(path)] { c->act(c->client_->set_bios_folder(p), {"bios", "jobs"}); },
         QStringLiteral("setBiosFolder:") + path);
}

void AdminState::setBackupFolder(const QString& path) {
    post([c = core_, p = utf8(path)] { c->act(c->client_->set_backup_folder(p), {"backup"}); },
         QStringLiteral("setBackupFolder:") + path);
}

void AdminState::runBackup() {
    post([c = core_] { c->act(c->client_->run_backup(), {"backup"}); }, QStringLiteral("runBackup"));
}

void AdminState::refreshBios() {
    post([c = core_] { c->act(c->client_->start_job(api::ServerJobKind::emu_ingest), {"bios", "jobs"}); },
         QStringLiteral("refreshBios"));
}

QString AdminState::emulatorText(const QString& version, const QString& pending, const QString& hold,
                                 bool manualCore) {
    if (!pending.isEmpty()) {
        const QString why = hold == QStringLiteral("savestate_incompatible")
                                ? QStringLiteral("UWAGA: stare szybkie zapisy przestaną działać")
                            : hold == QStringLiteral("savestate_unknown")
                                ? QStringLiteral("nie wiadomo, czy stare szybkie zapisy zadziałają")
                            : hold == QStringLiteral("version_jump")
                                ? QStringLiteral("duży skok wersji")
                                : QStringLiteral("aktualizacje zatwierdzasz ręcznie");
        return QStringLiteral("czeka na zgodę: %1 (%2)").arg(pending, why);
    }
    if (version.isEmpty()) {
        return QStringLiteral("jeszcze niepobrany");
    }
    return manualCore ? QStringLiteral("gotowy, aktualizacja tylko na żądanie") : QStringLiteral("gotowy");
}

void AdminState::reloadServer() {
    post(
        [c = core_] {
            auto r = c->client_->reload_server();
            if (!r) {
                emit c->failed(qs(r.error().message), r.error().status == 0);
                return;
            }
            emit c->failed(qs(*r), false);
        },
        QStringLiteral("reloadServer"));
}

void AdminState::saveListen(const QString& address, int port) {
    post(
        [c = core_, change = api::ServerListenChange{utf8(address), port}] {
            c->act(c->client_->set_server_listen(change), {"settings"});
        },
        QStringLiteral("saveListen:%1:%2").arg(address).arg(port));
}

void AdminState::restartServer() {
    post(
        [c = core_] {
            auto r = c->client_->restart_server();
            if (!r) {
                emit c->failed(qs(r.error().message), r.error().status == 0);
                return;
            }
            emit c->failed(QStringLiteral("Restartowanie serwera…"), false);
        },
        QStringLiteral("restartServer"));
}

void AdminState::checkServerUpdate() {
    post([c = core_] { c->act(c->client_->start_job(api::ServerJobKind::client_release_check), {"jobs"}); },
         QStringLiteral("checkServerUpdate"));
}

void AdminState::installServerUpdate() {
    post(
        [c = core_] {
            if (auto r = c->client_->install_server_update(); !r) {
                emit c->failed(qs(r.error().message), r.error().status == 0);
                return;
            }
            // Osobne okno panelu działa z tych samych plików, więc musi je zwolnić.
            QMetaObject::invokeMethod(QCoreApplication::instance(), "quit", Qt::QueuedConnection);
        },
        QStringLiteral("installServerUpdate"), QStringLiteral("Przygotowuję nową wersję serwera"));
}

void AdminState::jobAction(qint64 jobId, const QString& action) {
    const auto a = api::parse<api::ServerJobAction>(utf8(action));
    if (!a) {
        return;
    }
    if (core_ != nullptr && *a == api::ServerJobAction::cancel) {
        locally_cancelled_jobs_.insert(jobId);
        // Optymistycznie oznaczamy jako anulowane, żeby wiersz natychmiast zniknął z aktywnej kolejki.
        for (QVariant& v : jobs_) {
            QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toLongLong() == jobId) {
                m.insert(QStringLiteral("state"), QStringLiteral("cancelled"));
                v = m;
                break;
            }
        }
        decorateJobs();
    }
    post([c = core_, jobId, act = *a] { c->act(c->client_->job_action(jobId, act), {"jobs"}); },
         QStringLiteral("jobAction:%1:").arg(jobId) + action);
}

void AdminState::purgeJobs(bool cancelQueued) {
    if (core_ != nullptr) {
        QVariantList kept;
        for (const QVariant& v : jobs_) {
            const QVariantMap m = v.toMap();
            const qint64 id = m.value(QStringLiteral("id")).toLongLong();
            const QString st = m.value(QStringLiteral("state")).toString();
            const bool fin = st == QStringLiteral("completed") || st == QStringLiteral("cancelled") ||
                             st == QStringLiteral("failed");
            const bool queued = st == QStringLiteral("queued") || st == QStringLiteral("paused") ||
                                st == QStringLiteral("retry_wait");
            if (fin || (cancelQueued && queued)) {
                locally_cancelled_jobs_.insert(id);
            } else {
                kept.push_back(v);
            }
        }
        jobs_ = std::move(kept);
        decorateJobs();
    }
    post([c = core_, cancelQueued] { c->act(c->client_->purge_jobs(cancelQueued), {"jobs"}); },
         QStringLiteral("purgeJobs:%1").arg(cancelQueued ? 1 : 0));
}

void AdminState::cancelGogChecks() {
    if (core_ != nullptr) {
        QVariantList kept;
        for (const QVariant& v : jobs_) {
            const QVariantMap m = v.toMap();
            const QString kind = m.value(QStringLiteral("kind")).toString();
            if (kind == QStringLiteral("gog_check") || kind == QStringLiteral("gog_library_refresh")) {
                locally_cancelled_jobs_.insert(m.value(QStringLiteral("id")).toLongLong());
                continue;
            }
            kept.push_back(v);
        }
        jobs_ = std::move(kept);
        decorateJobs();
    }
    post(
        [c = core_] {
            if (const auto list = c->client_->jobs()) {
                for (const api::Job& j : *list) {
                    if ((j.kind == api::ServerJobKind::gog_check ||
                         j.kind == api::ServerJobKind::gog_library_refresh) &&
                        j.state == api::ServerJobState::running) {
                        std::ignore = c->client_->job_action(j.id, api::ServerJobAction::cancel);
                    }
                }
            }
            std::ignore = c->client_->purge_jobs(true, api::ServerJobKind::gog_library_refresh);
            c->act(c->client_->purge_jobs(true, api::ServerJobKind::gog_check), {"jobs", "goggames", "gog"});
        },
        QStringLiteral("cancelGogChecks"));
}

void AdminState::setSetting(const QString& key, int value) {
    post([c = core_, k = utf8(key), value] { c->act(c->client_->set_setting(k, value), {"settings"}); },
         QStringLiteral("setSetting:") + key + QStringLiteral(":%1").arg(value));
}

void AdminState::saveSecret(const QString& name, const QString& value) {
    const auto parsed = api::parse<api::SecretName>(utf8(name));
    if (!parsed || value.trimmed().isEmpty()) {
        setMessage(QStringLiteral("Podaj niepustą wartość sekretu."));
        return;
    }
    post([c = core_, n = *parsed,
          val = utf8(value.trimmed())] { c->act(c->client_->set_secret(n, val), {"secrets"}); },
         QStringLiteral("saveSecret:") + name);
}

void AdminState::deleteSecret(const QString& name) {
    const auto parsed = api::parse<api::SecretName>(utf8(name));
    if (!parsed) {
        return;
    }
    post([c = core_, n = *parsed] { c->act(c->client_->delete_secret(n), {"secrets"}); },
         QStringLiteral("deleteSecret:") + name);
}

void AdminState::saveIgdbKey(const QString& id, const QString& secret) {
    if (id.trimmed().isEmpty() || secret.trimmed().isEmpty()) {
        setMessage(QStringLiteral("Wpisz obie części klucza IGDB: Client ID i Client Secret."));
        return;
    }
    post(
        [c = core_, i = utf8(id.trimmed()), s = utf8(secret.trimmed())] {
            auto r = c->client_->set_secret(api::SecretName::igdb_client_id, i);
            if (r) {
                r = c->client_->set_secret(api::SecretName::igdb_client_secret, s);
            }
            c->act(r, {"secrets", "jobs"});
        },
        QStringLiteral("saveIgdbKey"));
}

void AdminState::deleteIgdbKey() {
    using N = api::SecretName;
    std::vector<N> set;
    for (const N n : {N::igdb_client_id, N::igdb_client_secret}) {
        if (secrets_.value(QString::fromStdString(std::string(api::to_string(n)))).toBool()) {
            set.push_back(n);
        }
    }
    post(
        [c = core_, set] {
            AdminResult<void> r{};
            for (const N n : set) {
                if (r = c->client_->delete_secret(n); !r) {
                    break;  // błąd zostaje na ekranie, a po zerwanym połączeniu nie ma już klienta
                }
            }
            c->act(r, {"secrets"});
        },
        QStringLiteral("deleteIgdbKey"));
}

void AdminState::checkIgdb() {
    post(
        [c = core_] {
            c->act(c->client_->start_job(api::ServerJobKind::description_resolve, "igdb"), {"jobs"});
        },
        QStringLiteral("checkIgdb"));
}

void AdminState::importGoogleJson(const QUrl& file) {
    if (!file.isLocalFile()) {
        return;
    }
    post([c = core_, p = std::filesystem::path(file.toLocalFile().toStdWString())] { c->import_google(p); },
         QStringLiteral("importGoogleJson"));
}

void AdminState::gogLoginStart() {
    post(
        [c = core_] {
            auto r = c->client_->gog_login_start();
            if (r) {
                emit c->gog_login_started(qs(r->login_id), qs(r->auth_url));
            }
            c->act(r, {});
        },
        QStringLiteral("gogLoginStart"));
}

void AdminState::gogLoginFinish(const QString& url) {
    post([c = core_, id = utf8(gog_login_id_),
          u = utf8(url.trimmed())] { c->act(c->client_->gog_login_finish(id, u), {"gog"}); },
         QStringLiteral("gogLoginFinish"), QStringLiteral("Łączę z GOG"));
}

void AdminState::gogVerify() {
    post([c = core_] { c->act(c->client_->start_job(api::ServerJobKind::gog_verify), {"jobs", "gog"}); },
         QStringLiteral("gogVerify"));
}

void AdminState::setAutoDownload(int mode) {
    post([c = core_,
          mode] { c->act(c->client_->set_setting("gog.auto_download", mode), {"gog", "jobs", "settings"}); },
         QStringLiteral("setAutoDownload:%1").arg(mode));
}

void AdminState::gogGameAction(const QString& productId, const QString& action) {
    post([c = core_, id = utf8(productId),
          a = utf8(action)] { c->act(c->client_->gog_game_action(id, a), {"goggames", "jobs", "gog"}); },
         QStringLiteral("gogGameAction:") + productId + QStringLiteral(":") + action);
}

void AdminState::gogDownloadBatch(const QStringList& productIds) {
    if (productIds.isEmpty()) {
        return;
    }
    const QString action =
        productIds.size() == 1
            ? QStringLiteral("gogGameAction:") + productIds.front() + QStringLiteral(":download")
            : QStringLiteral("gogDownloadBatch:%1").arg(productIds.size());
    std::vector<std::string> ids;
    ids.reserve(static_cast<std::size_t>(productIds.size()));
    for (const QString& id : productIds) {
        ids.push_back(utf8(id));
    }
    post(
        [c = core_, ids = std::move(ids)] {
            AdminResult<void> failed;
            for (const std::string& id : ids) {
                if (auto r = c->client_->gog_game_action(id, "download"); !r) {
                    failed = std::move(r);
                    if (failed.error().status != 404) {
                        break;  // brak magazynu, konta albo serwera dotyczy wszystkich gier; 404 tylko tej
                                // jednej
                    }
                }
            }
            c->act(failed, {"goggames", "jobs", "gog"});
        },
        action);
}

void AdminState::gogExtraDecision(const QString& productId, const QString& extraId, bool download) {
    post([c = core_, id = utf8(productId), x = utf8(extraId),
          download] { c->act(c->client_->set_gog_extra_decision(id, x, download), {"gogextras", "jobs"}); },
         QStringLiteral("gogExtraDecision:%1:%2:%3").arg(productId, extraId).arg(download ? 1 : 0));
}

void AdminState::setExtrasFolder(const QString& path) {
    post([c = core_, p = utf8(path)] { c->act(c->client_->set_gog_extras_folder(p), {"gog"}); },
         QStringLiteral("setExtrasFolder:") + path);
}

void AdminState::gogSync(const QString& job) {
    const auto kind = api::parse<api::ServerJobKind>(utf8(job));
    if (!kind ||
        (*kind != api::ServerJobKind::gog_library_refresh && *kind != api::ServerJobKind::gog_check)) {
        return;
    }
    post([c = core_, k = *kind] { c->sync_gog(k); }, QStringLiteral("gogSync:") + job);
}

void AdminState::gogDisconnect() {
    post([c = core_] { c->act(c->client_->gog_disconnect(), {"gog", "jobs"}); },
         QStringLiteral("gogDisconnect"));
}

void AdminState::addRoot(const QString& kind, const QString& path) {
    const auto k = api::parse<api::LibraryRootKind>(utf8(kind));
    if (!k) {
        return;
    }
    post([c = core_, k = *k, p = utf8(path)] { c->act(c->client_->create_library_root(k, p), {"roots"}); },
         QStringLiteral("addRoot:%1:%2").arg(kind, path));
}

void AdminState::scanRoot(qint64 rootId) {
    post([c = core_, rootId] { c->act(c->client_->scan_library_root(rootId), {"jobs"}); },
         QStringLiteral("scanRoot:%1").arg(rootId));
}

void AdminState::forgetMissing(qint64 rootId) {
    post([c = core_, rootId] { c->act(c->client_->forget_missing(rootId), {"jobs"}); },
         QStringLiteral("forgetMissing:%1").arg(rootId));
}

void AdminState::deleteRoot(qint64 rootId) {
    post([c = core_, rootId] { c->act(c->client_->delete_library_root(rootId), {"roots"}); },
         QStringLiteral("deleteRoot:%1").arg(rootId));
}

}  // namespace es::admin::ui

#include "admin_state.moc"
