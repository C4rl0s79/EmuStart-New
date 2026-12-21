#include "es/admin/cli.hpp"

#include "es/api/dto.hpp"
#include "es/common/path.hpp"

#include <boost/beast/http/field.hpp>

#include <charconv>
#include <chrono>
#include <format>
#include <map>
#include <utility>

namespace es::admin {

namespace {

namespace bhttp = boost::beast::http;

constexpr std::string_view kBase = "/api/v1/admin/";

constexpr std::string_view kUsageText =
    "użycie: es-admin [--pipe <nazwa>] [--server <ścieżka es-server.exe>] [--json] <polecenie>\n"
    "  users list | users add <login> --role admin|user [--steam <id>]\n"
    "  users set <id> [--role admin|user] [--password] [--steam <id>|--no-steam] [--disable|--enable]\n"
    "  users delete <id>\n"
    "  codes list | codes create <user_id> [--ttl <60-600 s>] | codes revoke <id>\n"
    "  requests list | requests approve <id> | requests deny <id>\n"
    "  devices list [--user <id>] [--state pending|active|revoked] | devices revoke <id>\n"
    "  secrets list | secrets set <nazwa> | secrets delete <nazwa>\n"
    "Hasła i sekrety są czytane z konsoli bez echa, nigdy z argumentów.\n";

struct Usage {
    std::string message;
};

[[noreturn]] void usage(std::string message) {
    throw Usage{std::move(message)};
}

std::int64_t parse_id(std::string_view s) {
    std::int64_t v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);  // NOLINT(*-pointer-arithmetic)
    if (ec != std::errc{} || ptr != s.data() + s.size() || v < 1) {            // NOLINT(*-pointer-arithmetic)
        usage("niepoprawny identyfikator: " + std::string(s));
    }
    return v;
}

std::string when(std::int64_t unix_ms) {
    const auto tp = std::chrono::sys_time<std::chrono::milliseconds>(std::chrono::milliseconds(unix_ms));
    return std::format("{:%Y-%m-%d %H:%M} UTC", std::chrono::floor<std::chrono::minutes>(tp));
}

std::string when(const std::optional<std::int64_t>& unix_ms) {
    return unix_ms ? when(*unix_ms) : "-";
}

// Argumenty polecenia: pozycyjne i opcje `--x [wartość]`.
class Args {
public:
    Args(const std::vector<std::string>& all, std::size_t from) {
        for (std::size_t i = from; i < all.size(); ++i) {
            if (all[i].starts_with("--")) {
                const std::string& key = all[i];
                const bool flag = i + 1 >= all.size() || all[i + 1].starts_with("--");
                options_[key] = flag ? std::nullopt : std::optional<std::string>(all[i + 1]);
                i += flag ? 0 : 1;
            } else {
                positional_.push_back(all[i]);
            }
        }
    }
    [[nodiscard]] const std::string& at(std::size_t i, std::string_view what) const {
        if (i >= positional_.size()) {
            usage("brak argumentu: " + std::string(what));
        }
        return positional_[i];
    }
    [[nodiscard]] const std::string* positional(std::size_t i) const {
        return i < positional_.size() ? &positional_[i] : nullptr;
    }
    [[nodiscard]] bool flag(const std::string& name) {
        const auto it = options_.find(name);
        if (it == options_.end()) {
            return false;
        }
        if (it->second) {
            usage(name + " nie przyjmuje wartości");
        }
        options_.erase(it);
        return true;
    }
    [[nodiscard]] std::optional<std::string> value(const std::string& name) {
        const auto it = options_.find(name);
        if (it == options_.end()) {
            return std::nullopt;
        }
        if (!it->second) {
            usage(name + " wymaga wartości");
        }
        auto v = std::move(it->second);
        options_.erase(it);
        return v;
    }
    void done(std::size_t max_positional) const {
        if (!options_.empty()) {
            usage("nieznana opcja: " + options_.begin()->first);
        }
        if (positional_.size() > max_positional) {
            usage("nadmiarowy argument: " + positional_[max_positional]);
        }
    }

private:
    std::vector<std::string> positional_;
    std::map<std::string, std::optional<std::string>> options_;
};

api::UserRole role_of(const std::string& s) {
    const auto r = api::parse<api::UserRole>(s);
    if (!r) {
        usage("rola musi być admin albo user");
    }
    return *r;
}

Request make(bhttp::verb verb, const std::string& path, std::string body = {}) {
    Request req{verb, std::string(kBase) + path, 11};
    req.set(bhttp::field::host, "localpipe");
    if (!body.empty()) {
        req.set(bhttp::field::content_type, "application/json");
        req.body() = std::move(body);
    }
    req.prepare_payload();
    return req;
}

// Sposób pokazania udanej odpowiedzi (bez `std::function`, jedna funkcja `print`).
enum class Show {
    message,
    user_page,
    user_created,
    user,
    code_list,
    code_created,
    request_list,
    device_page,
    secret_list,
    job_page,
    job,
    settings_view,
};

// Jedno polecenie: żądanie, sposób pokazania wyniku i komunikat dla `Show::message`.
struct Command {
    Request request;
    Show show = Show::message;
    std::string message;
};

void print_user(const api::AdminUser& u, std::ostream& out) {
    out << std::format("{:>6}  {:<32}  {:<5}  {:<8}  {:>3}  {}\n", u.id, u.login, api::to_string(u.role),
                       u.disabled_at ? "wyłączone" : "aktywne", u.devices, u.steam_id64.value_or("-"));
}

Command users(const std::vector<std::string>& all, std::size_t at, Io& io) {
    Args a(all, at + 1);
    const std::string& sub = a.at(0, "users list|add|set|delete");
    if (sub == "list") {
        a.done(1);
        return {make(bhttp::verb::get, "users"), Show::user_page};
    }
    if (sub == "add") {
        api::AdminUserCreate req;
        req.login = a.at(1, "login");
        const auto role = a.value("--role");
        if (!role) {
            usage("users add wymaga --role admin|user");
        }
        req.role = role_of(*role);
        req.steam_id64 = a.value("--steam");
        a.done(2);
        auto password = io.read_secret("Hasło nowego konta: ", true);
        if (!password) {
            usage("hasła są różne albo przerwano");
        }
        req.password = std::move(*password);
        return {make(bhttp::verb::post, "users", api::to_json(req)), Show::user_created};
    }
    if (sub == "set") {
        const std::int64_t id = parse_id(a.at(1, "id konta"));
        api::AdminUserPatch req;
        if (const auto role = a.value("--role")) {
            req.role = role_of(*role);
        }
        if (const auto steam = a.value("--steam")) {
            req.steam_id64 = std::optional<std::string>(*steam);
        }
        if (a.flag("--no-steam")) {
            req.steam_id64 = std::optional<std::string>{};
        }
        const bool disable = a.flag("--disable");
        const bool enable = a.flag("--enable");
        if (disable && enable) {
            usage("--disable i --enable naraz");
        }
        if (disable || enable) {
            req.disabled = disable;
        }
        const bool password = a.flag("--password");
        a.done(2);
        if (password) {
            req.password = io.read_secret("Nowe hasło: ", true);
            if (!req.password) {
                usage("hasła są różne albo przerwano");
            }
        }
        if (!req.role && !req.password && !req.steam_id64 && !req.disabled) {
            usage("users set wymaga co najmniej jednej zmiany");
        }
        return {make(bhttp::verb::patch, "users/" + std::to_string(id), api::to_json(req)), Show::user};
    }
    if (sub == "delete") {
        const std::int64_t id = parse_id(a.at(1, "id konta"));
        a.done(2);
        return {make(bhttp::verb::delete_, "users/" + std::to_string(id)), Show::message,
                "Usunięto konto " + std::to_string(id)};
    }
    usage("nieznane polecenie users " + sub);
}

Command codes(const std::vector<std::string>& all, std::size_t at) {
    Args a(all, at + 1);
    const std::string& sub = a.at(0, "codes list|create|revoke");
    if (sub == "list") {
        a.done(1);
        return {make(bhttp::verb::get, "enroll-codes"), Show::code_list};
    }
    if (sub == "create") {
        api::EnrollCodeCreate req;
        req.user_id = parse_id(a.at(1, "id konta"));
        if (const auto ttl = a.value("--ttl")) {
            int v = 0;
            const auto [ptr, ec] = std::from_chars(ttl->data(), ttl->data() + ttl->size(), v);  // NOLINT
            if (ec != std::errc{} || ptr != ttl->data() + ttl->size() || v < 60 || v > 600) {   // NOLINT
                usage("--ttl: 60–600 sekund");
            }
            req.ttl_s = v;
        }
        a.done(2);
        return {make(bhttp::verb::post, "enroll-codes", api::to_json(req)), Show::code_created};
    }
    if (sub == "revoke") {
        const std::int64_t id = parse_id(a.at(1, "id kodu"));
        a.done(2);
        return {make(bhttp::verb::delete_, "enroll-codes/" + std::to_string(id)), Show::message,
                "Unieważniono kod " + std::to_string(id)};
    }
    usage("nieznane polecenie codes " + sub);
}

Command requests(const std::vector<std::string>& all, std::size_t at) {
    Args a(all, at + 1);
    const std::string& sub = a.at(0, "requests list|approve|deny");
    if (sub == "list") {
        a.done(1);
        return {make(bhttp::verb::get, "enroll-requests"), Show::request_list};
    }
    if (sub == "approve" || sub == "deny") {
        const std::int64_t id = parse_id(a.at(1, "id zgłoszenia"));
        a.done(2);
        const bool allow = sub == "approve";
        return {make(bhttp::verb::post, "enroll-requests/" + std::to_string(id) + "/decision",
                     api::to_json(api::EnrollDecision{allow})),
                Show::message,
                std::string(allow ? "Zatwierdzono" : "Odrzucono") + " zgłoszenie " + std::to_string(id)};
    }
    usage("nieznane polecenie requests " + sub);
}

Command devices(const std::vector<std::string>& all, std::size_t at) {
    Args a(all, at + 1);
    const std::string& sub = a.at(0, "devices list|revoke");
    if (sub == "list") {
        std::string query;
        if (const auto user = a.value("--user")) {
            query = "user_id=" + std::to_string(parse_id(*user));
        }
        if (const auto state = a.value("--state")) {
            if (!api::parse<api::DeviceState>(*state)) {
                usage("--state: pending, active albo revoked");
            }
            query += (query.empty() ? "" : "&") + std::string("state=") + *state;
        }
        a.done(1);
        return {make(bhttp::verb::get, query.empty() ? "devices" : "devices?" + query), Show::device_page};
    }
    if (sub == "revoke") {
        const std::int64_t id = parse_id(a.at(1, "id urządzenia"));
        a.done(2);
        return {make(bhttp::verb::delete_, "devices/" + std::to_string(id)), Show::message,
                "Unieważniono urządzenie " + std::to_string(id)};
    }
    usage("nieznane polecenie devices " + sub);
}

Command secrets(const std::vector<std::string>& all, std::size_t at, Io& io) {
    Args a(all, at + 1);
    const std::string& sub = a.at(0, "secrets list|set|delete");
    if (sub == "list") {
        a.done(1);
        return {make(bhttp::verb::get, "secrets"), Show::secret_list};
    }
    if (sub == "set" || sub == "delete") {
        const std::string& name = a.at(1, "nazwa sekretu");
        if (!api::parse<api::SecretName>(name)) {
            usage("nieznana nazwa sekretu: " + name);
        }
        a.done(2);
        if (sub == "delete") {
            return {make(bhttp::verb::delete_, "secrets/" + name), Show::message, "Usunięto sekret " + name};
        }
        auto value = io.read_secret("Wartość sekretu " + name + ": ", false);
        if (!value || value->empty()) {
            usage("pusta wartość albo przerwano");
        }
        return {make(bhttp::verb::put, "secrets/" + name, api::to_json(api::SecretPut{std::move(*value)})),
                Show::message, "Zapisano sekret " + name};
    }
    usage("nieznane polecenie secrets " + sub);
}

Command jobs(const std::vector<std::string>& all, std::size_t at) {
    Args a(all, at + 1);
    const std::string& sub = a.at(0, "jobs list|show|run|pause|resume|cancel|retry");
    if (sub == "list") {
        std::string query;
        if (const auto state = a.value("--state")) {
            if (!api::parse<api::ServerJobState>(*state)) {
                usage("nieznany stan zadania: " + *state);
            }
            query = "state=" + *state;
        }
        if (const auto kind = a.value("--kind")) {
            if (!api::parse<api::ServerJobKind>(*kind)) {
                usage("nieznany rodzaj zadania: " + *kind);
            }
            query += (query.empty() ? "" : "&") + std::string("kind=") + *kind;
        }
        a.done(1);
        return {make(bhttp::verb::get, query.empty() ? "jobs" : "jobs?" + query), Show::job_page};
    }
    if (sub == "show") {
        const std::int64_t id = parse_id(a.at(1, "id zadania"));
        a.done(2);
        return {make(bhttp::verb::get, "jobs/" + std::to_string(id)), Show::job};
    }
    if (sub == "run") {
        api::JobCreate req;
        const std::string& kind = a.at(1, "rodzaj zadania");
        const auto parsed = api::parse<api::ServerJobKind>(kind);
        if (!parsed) {
            usage("nieznany rodzaj zadania: " + kind);
        }
        req.kind = *parsed;
        a.done(3);
        if (const std::string* target = a.positional(2)) {
            req.target = *target;
        }
        return {make(bhttp::verb::post, "jobs", api::to_json(req)), Show::job};
    }
    if (const auto action = api::parse<api::ServerJobAction>(sub)) {
        const std::int64_t id = parse_id(a.at(1, "id zadania"));
        a.done(2);
        return {make(bhttp::verb::post, "jobs/" + std::to_string(id) + "/" + sub), Show::job};
    }
    usage("nieznane polecenie jobs " + sub);
}

Command settings(const std::vector<std::string>& all, std::size_t at) {
    Args a(all, at + 1);
    const std::string& sub = a.at(0, "settings show|set");
    if (sub == "show") {
        a.done(1);
        return {make(bhttp::verb::get, "settings"), Show::settings_view};
    }
    if (sub == "set") {
        const std::string& key = a.at(1, "klucz");
        const std::string& value = a.at(2, "wartość");
        a.done(3);
        const api::SettingSpec* spec = api::setting_spec(key);
        if (spec == nullptr) {
            usage("nieznany klucz ustawienia: " + key);
        }
        api::SettingsPatch patch;
        if (value == "default") {
            patch.changes[key] = std::nullopt;
        } else {
            int v = 0;
            const auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), v);  // NOLINT
            if (ec != std::errc{} || ptr != value.data() + value.size() || v < spec->min ||
                v > spec->max) {  // NOLINT
                usage(std::format("{}: liczba {}–{} albo default", key, spec->min, spec->max));
            }
            patch.changes[key] = v;
        }
        return {make(bhttp::verb::patch, "settings", api::to_json(patch)), Show::settings_view};
    }
    usage("nieznane polecenie settings " + sub);
}

void print_job(const api::Job& j, std::ostream& out) {
    out << std::format("{:>6}  {:<22}  {:<10}  {:<12}  {:>3}  {}/{}  {}\n", j.id, api::to_string(j.kind),
                       j.target.value_or("-"), api::to_string(j.state), j.attempts, j.progress_done,
                       j.progress_total, j.error ? j.error->detail.value_or("błąd") : "");
}

template <class Parse, class Print>
void print_as(const std::string& body, std::ostream& out, Parse parse, Print print) {
    const auto v = parse(body);
    if (!v) {
        out << body << '\n';  // odpowiedź spoza kontraktu: pokazana bez interpretacji
        return;
    }
    print(*v);
}

void print(const Command& cmd, const std::string& body, std::ostream& out) {
    switch (cmd.show) {
        case Show::message:
            out << cmd.message << '\n';
            return;
        case Show::user_page:
            return print_as(body, out, api::parse_admin_user_page, [&out](const api::AdminUserPage& p) {
                out << std::format("{:>6}  {:<32}  {:<5}  {:<8}  {:>3}  {}\n", "id", "login", "rola", "stan",
                                   "urz", "steam_id64");
                for (const api::AdminUser& u : p.items) {
                    print_user(u, out);
                }
            });
        case Show::user_created:
        case Show::user:
            return print_as(body, out, api::parse_admin_user, [&out, &cmd](const api::AdminUser& u) {
                if (cmd.show == Show::user_created) {
                    out << "Utworzono konto:\n";
                }
                print_user(u, out);
            });
        case Show::code_list:
            return print_as(body, out, api::parse_enroll_code_list, [&out](const api::EnrollCodeList& l) {
                out << std::format("{:>6}  {:>6}  {:<20}  {}\n", "id", "konto", "utworzony", "ważny do");
                for (const api::EnrollCodeInfo& c : l.items) {
                    out << std::format("{:>6}  {:>6}  {:<20}  {}\n", c.id, c.user_id, when(c.created_at),
                                       when(c.expires_at));
                }
            });
        case Show::code_created:
            return print_as(body, out, api::parse_enroll_code_created,
                            [&out](const api::EnrollCodeCreated& c) {
                                out << "Kod rejestracji (pokazywany tylko raz): " << c.code << '\n'
                                    << "Ważny do: " << when(c.expires_at) << '\n'
                                    << "Treść kodu QR: " << c.enroll_uri << '\n';
                            });
        case Show::request_list:
            return print_as(body, out, api::parse_enroll_request_list,
                            [&out](const api::EnrollRequestList& l) {
                                out << std::format("{:>6}  {:<32}  {:<32}  {}\n", "id", "login", "urządzenie",
                                                   "ważne do");
                                for (const api::EnrollRequestInfo& r : l.items) {
                                    out << std::format("{:>6}  {:<32}  {:<32}  {}\n", r.id, r.login,
                                                       r.device_name, when(r.expires_at));
                                }
                            });
        case Show::device_page:
            return print_as(body, out, api::parse_admin_device_page, [&out](const api::AdminDevicePage& p) {
                out << std::format("{:>6}  {:<24}  {:<24}  {:<8}  {}\n", "id", "login", "nazwa", "stan",
                                   "ostatnio");
                for (const api::AdminDevice& d : p.items) {
                    out << std::format("{:>6}  {:<24}  {:<24}  {:<8}  {}\n", d.id, d.login, d.name,
                                       api::to_string(d.state), when(d.last_seen));
                }
            });
        case Show::job_page:
            return print_as(body, out, api::parse_job_page, [&out](const api::JobPage& p) {
                out << std::format("{:>6}  {:<22}  {:<10}  {:<12}  {:>3}  {}  {}\n", "id", "rodzaj", "cel",
                                   "stan", "pr", "postęp", "błąd");
                for (const api::Job& j : p.items) {
                    print_job(j, out);
                }
            });
        case Show::job:
            return print_as(body, out, api::parse_job, [&out](const api::Job& j) { print_job(j, out); });
        case Show::settings_view:
            return print_as(body, out, api::parse_settings_view, [&out](const api::SettingsView& v) {
                for (const auto& [key, value] : v.values) {
                    const auto def = v.defaults.find(key);
                    const bool is_default = def != v.defaults.end() && def->second == value;
                    const api::SettingSpec* spec = api::setting_spec(key);
                    out << std::format("{:<30}  {:>4} {:<8}{}\n", key, value,
                                       spec != nullptr ? spec->unit : "", is_default ? "" : "  (zmienione)");
                }
            });
        case Show::secret_list:
            return print_as(body, out, api::parse_secret_status_list, [&out](const api::SecretStatusList& l) {
                for (const api::SecretStatus& s : l.items) {
                    out << std::format("{:<24}  {}\n", api::to_string(s.name), s.set ? "ustawiony" : "-");
                }
            });
    }
}

}  // namespace

int run(const std::vector<std::string>& args, const Connect& connect, Io& io) {
    Options opt;
    std::size_t i = 0;
    try {
        for (; i < args.size() && args[i].starts_with("--"); ++i) {
            if (args[i] == "--json") {
                opt.json = true;
            } else if ((args[i] == "--pipe" || args[i] == "--server") && i + 1 < args.size()) {
                const std::string& v = args[++i];
                if (args[i - 1] == "--pipe") {
                    opt.pipe = std::wstring(v.begin(), v.end());
                } else {
                    opt.server = common::path_of(v);
                }
            } else if (args[i] == "--help") {
                io.out << kUsageText;
                return kOk;
            } else {
                usage("nieznana opcja: " + args[i]);
            }
        }
        if (i >= args.size()) {
            usage("brak polecenia");
        }
        const std::string& group = args[i];
        Command cmd = group == "users"      ? users(args, i, io)
                      : group == "codes"    ? codes(args, i)
                      : group == "requests" ? requests(args, i)
                      : group == "devices"  ? devices(args, i)
                      : group == "secrets"  ? secrets(args, i, io)
                      : group == "jobs"     ? jobs(args, i)
                      : group == "settings" ? settings(args, i)
                                            : (usage("nieznane polecenie: " + group), Command{});
        auto send = connect(opt);
        if (!send) {
            io.err << "es-admin: brak połączenia z serwerem: " << send.error() << '\n';
            return kNoServer;
        }
        const auto res = (*send)(std::move(cmd.request));
        if (!res) {
            io.err << "es-admin: " << res.error() << '\n';
            return kNoServer;
        }
        if (res->result_int() >= 400) {
            const auto problem = api::parse_problem(res->body());
            io.err << "es-admin: błąd " << res->result_int();
            if (problem) {
                io.err << " (" << api::to_string(problem->code) << ")";
                if (problem->detail) {
                    io.err << ": " << *problem->detail;
                }
            }
            io.err << '\n';
            return kServerError;
        }
        if (opt.json) {
            io.out << res->body() << '\n';
        } else {
            print(cmd, res->body(), io.out);
        }
        return kOk;
    } catch (const Usage& u) {
        io.err << "es-admin: " << u.message << "\n\n" << kUsageText;
        return kUsage;
    }
}

}  // namespace es::admin
