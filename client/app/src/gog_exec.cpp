// Akcja `Execute` skryptów gier GOG (5c-35): port EmustartNXT `gogexec.py` (parser `.cmd`) i `gogadmin.py`
// (sprawdzanie i wykonanie kroków administratora).
#include "es/cli/app/gog_exec.hpp"

#include "es/cli/infra/process.hpp"
#include "es/common/file_ops.hpp"
#include "es/common/path.hpp"

#include <boost/json.hpp>
#ifdef _WIN32
#include <windows.h>
// po windows.h
#include <shellapi.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <system_error>

namespace es::cli::app {

namespace {

namespace json = boost::json;
namespace fs = std::filesystem;

constexpr std::size_t kMaxCmdLine = std::size_t{16} * 1024U;  // linia `.cmd` po rozwinięciu zmiennych

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string trim(std::string_view s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string_view::npos) {
        return {};
    }
    return std::string(s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1));
}

std::string unquote(std::string_view s) {
    return s.size() >= 2 && s.front() == '"' && s.back() == '"' ? std::string(s.substr(1, s.size() - 2))
                                                                : std::string(s);
}

// `"…"` albo ciąg bez spacji, jak `_TOKENS` w NXT.
std::vector<std::string> tokens(std::string_view line) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < line.size()) {
        if (std::isspace(static_cast<unsigned char>(line[i])) != 0) {
            ++i;
            continue;
        }
        std::size_t end = 0;
        if (line[i] == '"') {
            const std::size_t close = line.find('"', i + 1);
            end = close == std::string_view::npos ? i + 1 : close + 1;
            if (close == std::string_view::npos) {  // bez zamknięcia: jak `\S+`
                end = i;
                while (end < line.size() && std::isspace(static_cast<unsigned char>(line[end])) == 0) {
                    ++end;
                }
            }
        } else {
            end = i;
            while (end < line.size() && std::isspace(static_cast<unsigned char>(line[end])) == 0) {
                ++end;
            }
        }
        out.emplace_back(line.substr(i, end - i));
        i = end;
    }
    return out;
}

using Env = std::vector<std::pair<std::string, std::string>>;  // nazwa małymi literami → wartość

std::optional<std::string> env_get(const Env& env, const std::string& name) {
    for (const auto& [k, v] : env) {
        if (k == lower(name)) {
            return v;
        }
    }
    // NOLINTNEXTLINE(concurrency-mt-unsafe): tylko odczyt, wątek finalizacji
    if (const char* sys = std::getenv(name.c_str()); sys != nullptr) {
        return std::string(sys);
    }
    return std::nullopt;
}

// %~dp0, %zmienna%, %zmienna:~a,b% — jak cmd.exe dla prostych skryptów GOG (`_expand`).
std::string expand_line(std::string_view line, const Env& env) {
    std::string out;
    std::size_t i = 0;
    while (i < line.size()) {
        if (line.substr(i).starts_with("%~dp0")) {
            out += *env_get(env, "~dp0");
            i += 5;
            continue;
        }
        const std::size_t close = line[i] == '%' ? line.find('%', i + 1) : std::string_view::npos;
        if (close == std::string_view::npos) {
            out += line[i++];
            continue;
        }
        const std::string_view inner = line.substr(i + 1, close - i - 1);
        const std::size_t colon = inner.find(":~");
        const std::string name(inner.substr(0, colon));
        const bool ident =
            !name.empty() && (std::isalpha(static_cast<unsigned char>(name[0])) != 0 || name[0] == '_') &&
            std::ranges::all_of(name, [](unsigned char c) { return std::isalnum(c) != 0 || c == '_'; });
        auto val = ident ? env_get(env, name) : std::nullopt;
        if (!ident || !val) {
            out += line.substr(i, close - i + 1);
            i = close + 1;
            continue;
        }
        if (colon != std::string_view::npos) {
            const std::string rng(inner.substr(colon + 2));
            const std::size_t comma = rng.find(',');
            // 64 bity i ograniczenie do długości: `%x:~1,2147483647%` nie przepełni (5c-35e).
            const auto n = static_cast<std::int64_t>(val->size());
            const auto num = [n](const std::string& s) {
                return s.empty() ? std::int64_t{0}
                                 : std::clamp<std::int64_t>(std::strtoll(s.c_str(), nullptr, 10), -n, n);
            };
            std::int64_t a = num(rng.substr(0, comma));
            a = std::clamp<std::int64_t>(a < 0 ? n + a : a, 0, n);
            std::int64_t b = n;
            if (comma != std::string::npos) {
                const std::int64_t len = num(rng.substr(comma + 1));
                b = len < 0 ? n + len : a + len;
            }
            b = std::clamp(b, a, n);
            *val = val->substr(static_cast<std::size_t>(a), static_cast<std::size_t>(b - a));
        }
        out += *val;
        if (out.size() > kMaxCmdLine) {
            return out;  // `parse_cmd` odrzuca za długą linię
        }
        i = close + 1;
    }
    return out;
}

fs::path in_dir(const fs::path& dir, const std::string& f) {
    std::string t = f;
    std::ranges::replace(t, '/', '\\');
    const fs::path p = common::path_of(t);
    return (p.is_absolute() ? p : dir / p).lexically_normal();
}

// REG ADD "klucz" /v nazwa /t typ /d dane /f [/reg:32] → wartość; nullopt = nieobsługiwana.
std::optional<RegValue> reg_add(const std::vector<std::string>& toks) {
    const std::string key = toks.size() > 2 ? unquote(toks[2]) : "";
    const std::size_t slash = key.find('\\');
    const std::string root = lower(key.substr(0, slash));
    const std::string sub = slash == std::string::npos ? "" : key.substr(slash + 1);
    RegValue v;
    if (root == "hkey_local_machine" || root == "hklm") {
        v.hive = RegHive::hklm;
    } else if (root == "hkey_current_user" || root == "hkcu") {
        v.hive = RegHive::hkcu;
    } else {
        return std::nullopt;
    }
    if (!lower(sub).starts_with("software\\")) {
        return std::nullopt;
    }
    v.subkey = sub;
    std::string type = "reg_sz";
    std::string data;
    bool ve = false;
    for (std::size_t i = 3; i < toks.size();) {
        const std::string t = lower(toks[i]);
        if ((t == "/v" || t == "/t" || t == "/d") && i + 1 < toks.size()) {
            (t == "/v" ? v.name : t == "/t" ? type : data) = unquote(toks[i + 1]);
            i += 2;
        } else if (t == "/f" || t == "/reg:32" || t == "/reg:64" || t == "/ve") {
            v.wow64 = v.wow64 || (t == "/reg:32" && v.hive == RegHive::hklm);
            ve = ve || t == "/ve";
            ++i;
        } else {
            return std::nullopt;
        }
    }
    if (ve) {
        v.name.clear();
    }
    for (std::size_t p = data.find("\\\\"); p != std::string::npos; p = data.find("\\\\", p + 1)) {
        data.erase(p, 1);  // "%locpath%\\" → jeden ukośnik, jak REG.exe
    }
    type = lower(type);
    if (type == "reg_sz") {
        v.type = RegType::sz;
    } else if (type == "reg_expand_sz") {
        v.type = RegType::expand_sz;
    } else if (type == "reg_dword") {
        v.type = RegType::dword;
        const bool hex = lower(data).starts_with("0x");
        const std::string digits = hex ? data.substr(2) : data;
        if (digits.size() > 10 || !std::ranges::all_of(digits, [&](unsigned char c) {
                return hex ? std::isxdigit(c) != 0 : std::isdigit(c) != 0;
            })) {
            return std::nullopt;  // np. %NIEZNANA% — skrypt uruchamiany bez zmian
        }
        const unsigned long long n =
            digits.empty() ? 0ULL : std::strtoull(digits.c_str(), nullptr, hex ? 16 : 10);
        if (n > 0xFFFFFFFFULL) {
            return std::nullopt;
        }
        data = std::to_string(n);
    } else if (type == "reg_binary") {
        v.type = RegType::binary;
        std::string raw;
        if (data.size() % 2 != 0) {
            return std::nullopt;
        }
        for (std::size_t i = 0; i < data.size(); i += 2) {
            const std::string byte = data.substr(i, 2);
            if (!std::ranges::all_of(byte, [](unsigned char c) { return std::isxdigit(c) != 0; })) {
                return std::nullopt;
            }
            raw += static_cast<char>(std::strtoul(byte.c_str(), nullptr, 16));
        }
        data = raw;
    } else {
        return std::nullopt;
    }
    v.data = data;
    return v;
}

constexpr std::array kKinds{"firewall_add", "firewall_remove", "regsvr", "unregsvr",
                            "feature",      "sdb_remove_file", "exec"};

bool absolute_file(const fs::path& p, std::initializer_list<std::string_view> exts) {
    std::error_code ec;
    const std::string ext = lower(common::utf8_of(p.extension()));
    return p.is_absolute() && std::ranges::find(exts, ext) != exts.end() && fs::is_regular_file(p, ec);
}

bool has_any(std::string_view s, std::string_view chars) {
    return s.find_first_of(chars) != std::string_view::npos;
}

// Skrypt i jego argumenty tak, jak program dostałby je z wiersza (`CommandLineToArgvW`).
std::vector<std::wstring> script_argv(const AdminOp& op) {
    std::vector<std::wstring> argv{op.file.wstring()};
    const std::wstring args = common::path_of(op.args).wstring();
    if (args.find_first_not_of(L" \t") == std::wstring::npos) {
        return argv;
    }
#ifdef _WIN32
    int n = 0;
    LPWSTR* parts = CommandLineToArgvW((L"x " + args).c_str(), &n);
    if (parts != nullptr) {
        argv.insert(argv.end(), parts + 1, parts + n);  // NOLINT(*-pointer-arithmetic)
        LocalFree(static_cast<HLOCAL>(parts));
    }
#endif
    return argv;
}

}  // namespace

std::optional<std::vector<CmdStep>> parse_cmd(std::string_view text, const fs::path& script_dir) {
    std::vector<CmdStep> out;
    const std::string all = lower(text);
    // directplay.cmd: IF … ELSE z DISM — cały skrypt to jeden składnik Windows.
    if (all.find("/enable-feature") != std::string::npos &&
        (all.find("/featurename:\"directplay\"") != std::string::npos ||
         all.find("/featurename:directplay") != std::string::npos)) {
        out.push_back({.op = AdminOp{.kind = AdminOp::Kind::feature, .name = "DirectPlay"}});
        return out;
    }
    std::string dir = common::utf8_of(script_dir);
    if (!dir.ends_with('\\')) {
        dir += '\\';
    }
    Env env{{"~dp0", dir}};
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = std::min(text.find('\n', start), text.size());
        std::string line = trim(text.substr(start, end - start));
        start = end + 1;
        const std::string low = lower(line);
        if (line.empty() || low.starts_with("::") || low.starts_with("rem ") || low.starts_with("echo ") ||
            low.starts_with("@echo") || low == "exit" || low == "exit /b" || low == "exit /b 0") {
            continue;
        }
        line = expand_line(line, env);
        if (line.size() > kMaxCmdLine) {  // `SET a=%a%%a%…` rośnie wykładniczo (5c-35e)
            return std::nullopt;
        }
        if (lower(line).starts_with("set ")) {
            const std::string rest = trim(std::string_view(line).substr(4));
            const std::size_t eq = rest.find('=');
            const std::string name = rest.substr(0, eq);
            if (eq != std::string::npos && !name.empty() &&
                std::ranges::all_of(name, [](unsigned char c) { return std::isalnum(c) != 0 || c == '_'; })) {
                std::erase_if(env, [&](const auto& kv) { return kv.first == lower(name); });
                env.emplace_back(lower(name), rest.substr(eq + 1));
                continue;
            }
            return std::nullopt;
        }
        const auto toks = tokens(line);
        if (toks.empty()) {  // pusta dopiero po rozwinięciu (`%X%` z `set X=`)
            continue;
        }
        std::string cmd = lower(toks.front());
        cmd = cmd.substr(cmd.rfind('\\') == std::string::npos ? 0 : cmd.rfind('\\') + 1);
        if ((cmd == "reg" || cmd == "reg.exe") && toks.size() > 2 && lower(toks[1]) == "add") {
            auto v = reg_add(toks);
            if (!v) {
                return std::nullopt;
            }
            out.push_back({.reg = std::move(*v)});
        } else if ((cmd == "netsh" || cmd == "netsh.exe") &&
                   lower(line).find(" add rule ") != std::string::npos) {
            // `klucz="wartość ze spacjami"` albo `klucz=wartość`, jak `(\w+)=("[^"]*"|\S+)` w NXT.
            const auto field = [&](std::string_view key) -> std::string {
                const std::string low = lower(line);
                for (std::size_t p = low.find(std::string(key) + "="); p != std::string::npos;
                     p = low.find(std::string(key) + "=", p + 1)) {
                    if (p > 0 && std::isspace(static_cast<unsigned char>(line[p - 1])) == 0) {
                        continue;
                    }
                    std::size_t v = p + key.size() + 1;
                    if (v < line.size() && line[v] == '"') {
                        const std::size_t close = line.find('"', v + 1);
                        return close == std::string::npos ? std::string{} : line.substr(v + 1, close - v - 1);
                    }
                    const std::size_t e = std::min(line.find_first_of(" \t", v), line.size());
                    return line.substr(v, e - v);
                }
                return {};
            };
            const std::string name = field("name");
            const std::string program = field("program");
            if (name.empty() || program.empty()) {
                return std::nullopt;
            }
            out.push_back({.op = AdminOp{.kind = AdminOp::Kind::firewall_add,
                                         .name = name,
                                         .file = in_dir(script_dir, program)}});
        } else if (cmd == "regsvr32" || cmd == "regsvr32.exe") {
            std::vector<std::string> files;
            for (std::size_t i = 1; i < toks.size(); ++i) {
                if (lower(toks[i]) == "/u") {
                    return std::nullopt;  // wyrejestrowanie przy instalacji: skrypt bez zmian
                }
                if (!toks[i].starts_with('/')) {
                    files.push_back(unquote(toks[i]));
                }
            }
            if (files.size() != 1) {
                return std::nullopt;
            }
            out.push_back(
                {.op = AdminOp{.kind = AdminOp::Kind::regsvr, .file = in_dir(script_dir, files[0])}});
        } else if ((cmd == "sdbinst" || cmd == "sdbinst.exe") &&
                   std::ranges::any_of(toks, [](const std::string& t) { return lower(t) == "-u"; })) {
            std::vector<std::string> files;
            for (std::size_t i = 1; i < toks.size(); ++i) {
                if (!toks[i].starts_with('-')) {
                    files.push_back(unquote(toks[i]));
                }
            }
            if (files.size() != 1) {
                return std::nullopt;
            }
            out.push_back({.op = AdminOp{.kind = AdminOp::Kind::sdb_remove_file,
                                         .file = in_dir(script_dir, files[0])}});
        } else {
            return std::nullopt;
        }
    }
    return out;
}

std::string admin_op_json(const AdminOp& op) {
    return json::serialize(json::object{{"kind", kKinds.at(static_cast<std::size_t>(op.kind))},
                                        {"name", op.name},
                                        {"file", common::utf8_of(op.file)},
                                        {"args", op.args},
                                        {"cwd", common::utf8_of(op.cwd)},
                                        {"root", common::utf8_of(op.root)},
                                        {"admin", op.admin}});
}

std::optional<AdminOp> admin_op_from(std::string_view json_text) {
    boost::system::error_code ec;
    const json::value v = json::parse(json_text, ec);
    const json::object* o = ec ? nullptr : v.if_object();
    if (o == nullptr) {
        return std::nullopt;
    }
    const auto str = [&](std::string_view k) -> const json::string* {
        const json::value* x = o->if_contains(k);
        return x != nullptr ? x->if_string() : nullptr;
    };
    const json::string* kind = str("kind");
    const json::value* admin = o->if_contains("admin");
    if (kind == nullptr || str("name") == nullptr || str("file") == nullptr || str("args") == nullptr ||
        str("cwd") == nullptr || str("root") == nullptr || admin == nullptr || !admin->is_bool()) {
        return std::nullopt;
    }
    const auto k = std::ranges::find(kKinds, std::string_view(*kind));
    if (k == kKinds.end()) {
        return std::nullopt;
    }
    return AdminOp{.kind = static_cast<AdminOp::Kind>(k - kKinds.begin()),
                   .name = std::string(*str("name")),
                   .file = common::path_of(std::string(*str("file"))),
                   .args = std::string(*str("args")),
                   .cwd = common::path_of(std::string(*str("cwd"))),
                   .root = common::path_of(std::string(*str("root"))),
                   .admin = admin->as_bool()};
}

std::optional<AdminOp> undo_of(const AdminOp& op) {
    if (op.kind == AdminOp::Kind::firewall_add) {
        return AdminOp{
            .kind = AdminOp::Kind::firewall_remove, .name = op.name, .file = op.file, .root = op.root};
    }
    // Biblioteka spoza katalogu gry (np. systemowa) zostaje zarejestrowana po odinstalowaniu (5c-35e).
    if (op.kind == AdminOp::Kind::regsvr && !op.root.empty() && path_inside(op.file, op.root)) {
        return AdminOp{.kind = AdminOp::Kind::unregsvr, .file = op.file, .root = op.root};
    }
    return std::nullopt;
}

namespace {

// Plik w katalogu gry (folder z `goggame-*.info`), bez dowiązań między nim a plikiem (`canonical` zawodzi na
// ramdyskach, więc sprawdzenie po składnikach). Ścieżki UNC i spoza gry odrzucone (5c-35e, jak NXT
// `_check_op`).
std::string game_file(const AdminOp& op, const fs::path& p) {
    std::error_code ec;
    bool info = false;
    if (op.root.is_absolute()) {
        for (const auto& e : fs::directory_iterator(op.root, ec)) {
            const std::string n = lower(common::utf8_of(e.path().filename()));
            info = info || (n.starts_with("goggame-") && n.ends_with(".info"));
        }
    }
    if (!info) {
        return "zły katalog gry";
    }
    if (!path_inside(p, op.root)) {
        return "plik poza katalogiem gry";
    }
    fs::path at = op.root.lexically_normal();
    for (const auto& part : p.lexically_normal().lexically_relative(at)) {
        at /= part;
        if (common::link_state(at) != false) {
            return "plik poza katalogiem gry";
        }
    }
    return {};
}

}  // namespace

std::string check_admin_op(const AdminOp& op) {
    switch (op.kind) {
        case AdminOp::Kind::firewall_add:
        case AdminOp::Kind::firewall_remove:
            if (op.name.empty() || op.name.size() > 200 || has_any(op.name, "\"\\\r\n%")) {
                return "zła nazwa reguły zapory";
            }
            if (!absolute_file(op.file, {".exe"})) {
                return "reguła zapory: program nie jest plikiem .exe";
            }
            return game_file(op, op.file);
        case AdminOp::Kind::regsvr:
        case AdminOp::Kind::unregsvr:
            return absolute_file(op.file, {".ax", ".dll", ".ocx"}) ? game_file(op, op.file)
                                                                   : "regsvr32: zły plik";
        case AdminOp::Kind::feature:
            return op.name == "DirectPlay" ? "" : "nieznany składnik Windows";
        case AdminOp::Kind::sdb_remove_file:
            return absolute_file(op.file, {".sdb"}) ? game_file(op, op.file) : "sdbinst -u: zły plik";
        case AdminOp::Kind::exec: {
            if (!absolute_file(op.file, {".exe", ".cmd", ".bat"})) {
                return "program nie jest plikiem .exe, .cmd ani .bat";
            }
            if (auto why = game_file(op, op.file); !why.empty()) {
                return why;
            }
            // Katalog roboczy też z gry: inaczej podłożona tam DLL ładuje się z prawami administratora.
            if (!op.cwd.empty()) {
                if (auto why = game_file(op, op.cwd); !why.empty()) {
                    return "katalog roboczy: " + why;
                }
            }
            if (has_any(op.args, "\r\n") || op.args.size() > 1024) {
                return "argumenty z końcem linii albo za długie";
            }
            const std::string ext = lower(common::utf8_of(op.file.extension()));
            if ((ext == ".cmd" || ext == ".bat") && !infra::script_args(script_argv(op))) {
                return "skrypt z \" albo % w ścieżce lub argumentach";
            }
            return {};
        }
    }
    return "nieznany krok";
}

bool admin_exit_ok(const AdminOp& op, std::uint32_t code) {
    switch (op.kind) {
        case AdminOp::Kind::firewall_remove:
            return code == 0 || code == 1;  // reguły już nie ma
        case AdminOp::Kind::unregsvr:
            return code == 0 || code == 3 || code == 4 || code == 5;  // brak pliku albo rejestracji
        case AdminOp::Kind::feature:
            return code == 0 || code == 3010;  // 3010 = wymaga ponownego uruchomienia
        case AdminOp::Kind::exec:
            return true;  // program instalatora kończy się różnie — jak GOG Galaxy: dalej
        default:
            return code == 0;
    }
}

ClientResult<ElevatedRun> run_admin_op(const AdminOp& op, const RunIn& run) {
    if (const std::string why = check_admin_op(op); !why.empty()) {
        return std::unexpected(ClientError{ClientErrc::protocol, why});
    }
#ifndef _WIN32
    (void)run;
    return std::unexpected(ClientError{ClientErrc::disk, "gry dla Windows nie działają na tym urządzeniu"});
#else
    std::array<wchar_t, MAX_PATH> buf{};
    const UINT len = GetSystemDirectoryW(buf.data(), MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return std::unexpected(ClientError{ClientErrc::disk, "katalog systemowy Windows"});
    }
    const fs::path sys(std::wstring(buf.data(), len));
    const std::wstring file = op.file.wstring();
    const std::wstring name = common::path_of(op.name).wstring();
    switch (op.kind) {  // sql-lint-allow: wiersze poleceń netsh/regsvr32/dism, nie SQL
        case AdminOp::Kind::firewall_add:
            return run(sys / "netsh.exe",
                       L"advfirewall firewall add rule name=\"" + name +
                           L"\" dir=in action=allow program=\"" + file + L"\" enable=yes",
                       sys);
        case AdminOp::Kind::firewall_remove:
            // Tylko reguła tej gry: inne o tej samej nazwie (inna gra, GOG Galaxy) zostają (5c-35e).
            return run(sys / "netsh.exe",
                       L"advfirewall firewall delete rule name=\"" + name + L"\" program=\"" + file + L"\"",
                       sys);
        case AdminOp::Kind::regsvr:
            return run(sys / "regsvr32.exe", L"/s \"" + file + L"\"", sys);
        case AdminOp::Kind::unregsvr:
            return run(sys / "regsvr32.exe", L"/s /u \"" + file + L"\"", sys);
        case AdminOp::Kind::feature:
            return run(sys / "dism.exe",
                       L"/Online /Enable-Feature /FeatureName:" + name + L" /All /NoRestart", sys);
        case AdminOp::Kind::sdb_remove_file:
            return run(sys / "sdbinst.exe", L"-q -u \"" + file + L"\"", sys);
        case AdminOp::Kind::exec: {
            std::error_code ec;
            const fs::path cwd =
                !op.cwd.empty() && fs::is_directory(op.cwd, ec) ? op.cwd : op.file.parent_path();
            const std::wstring args = common::path_of(op.args).wstring();
            const std::string ext = lower(common::utf8_of(op.file.extension()));
            if (ext == ".cmd" || ext == ".bat") {
                const auto tail = infra::script_args(script_argv(op));
                if (!tail) {
                    return std::unexpected(ClientError{ClientErrc::protocol, "skrypt ze znakami cmd.exe"});
                }
                return run(sys / "cmd.exe", *tail, cwd);
            }
            return run(op.file, args, cwd);
        }
    }
    return std::unexpected(ClientError{ClientErrc::protocol, "nieznany krok"});
#endif
}

}  // namespace es::cli::app
