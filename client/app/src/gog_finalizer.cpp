#include "es/cli/app/gog_finalizer.hpp"

#include "es/cli/app/gog_exec.hpp"
#include "es/cli/app/gog_inno.hpp"
#include "es/cli/infra/package_files.hpp"
#include "es/common/error_text.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/crypto/random.hpp"

#include <boost/json.hpp>
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <system_error>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace json = boost::json;

constexpr std::int64_t kHklmIdx = 900'000;
constexpr std::int64_t kHklmDelIdx = 900'001;  // `delRegistry` HKLM po zapisach, w tej samej sesji UAC
constexpr std::int64_t kRedistIdx = 900'001;   // w wierszach zależności `gogr:<id>`
constexpr std::int64_t kDoneIdx = 1'000'000;
constexpr std::int64_t kSdbIdx = 900'100;    // + numer bazy w skrypcie
constexpr std::int64_t kAdminIdx = 900'200;  // + numer kroku administratora `Execute`
constexpr std::int64_t kRequiresIdx = 2'000'000;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

std::unexpected<ClientError> from_db(const db::DbError& e) {
    return fail(ClientErrc::storage, "baza klienta: " + e.message);
}

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Ścieżka w bazie bez części zależnej od komputera (ADR 0014): `{app}/…` albo folder użytkownika.
std::vector<std::pair<std::string, fs::path>> bases(const ScriptFolders& f) {
    return {{"{app}", f.app},
            {"{userdocs}", f.documents},
            {"{userappdata}", f.app_data},
            {"{localappdata}", f.local_app_data},
            {"{savedgames}", f.saved_games}};
}

std::optional<std::string> token_of(const fs::path& p, const ScriptFolders& f) {
    for (const auto& [name, base] : bases(f)) {
        if (path_inside(p, base)) {
            return name + "/" +
                   common::utf8_of(p.lexically_normal().lexically_relative(base.lexically_normal()));
        }
    }
    return std::nullopt;
}

std::optional<fs::path> path_of_token(std::string_view token, const ScriptFolders& f) {
    const std::size_t slash = token.find('/');
    if (slash == std::string_view::npos) {
        return std::nullopt;
    }
    for (const auto& [name, base] : bases(f)) {
        if (token.substr(0, slash) == name && !base.empty()) {
            fs::path p = (base / common::path_of(token.substr(slash + 1))).lexically_normal();
            return path_inside(p, base) ? std::optional(p) : std::nullopt;
        }
    }
    return std::nullopt;
}

// Żaden składnik od folderu bazowego do `p` nie jest punktem ponownej analizy (T-38).
bool reparse_free(const fs::path& p, const ScriptFolders& f) {
    for (const auto& [name, base] : bases(f)) {
        if (!path_inside(p, base)) {
            continue;
        }
        fs::path cur = base.lexically_normal();
        for (const fs::path& part : p.lexically_normal().lexically_relative(cur)) {
            cur /= part;
            const DWORD a = GetFileAttributesW(cur.c_str());
            if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                return false;
            }
        }
        return true;
    }
    return false;
}

std::optional<std::string> read_all(const fs::path& p, std::uintmax_t limit) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    const auto size = in.tellg();
    if (!in || size < 0 || static_cast<std::uintmax_t>(size) > limit) {
        return std::nullopt;
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    in.seekg(0);
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    return in ? std::optional(std::move(out)) : std::nullopt;
}

bool same_content(const fs::path& a, const fs::path& b) {
    constexpr std::uintmax_t kLimit = 64U << 20U;  // większe pliki: zawsze kopia
    const auto x = read_all(a, kLimit);
    const auto y = read_all(b, kLimit);
    return x && y && *x == *y;
}

bool write_all(const fs::path& p, std::string_view bytes) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return out.good();
}

json::value reg_json(const RegValue& v) {
    std::string hex;
    if (v.type == RegType::binary) {
        static constexpr std::string_view kHex = "0123456789abcdef";
        for (const unsigned char c : v.data) {
            hex += kHex[c >> 4U];
            hex += kHex[c & 0xFU];
        }
    }
    return json::object{{"hive", v.hive == RegHive::hklm ? "hklm" : "hkcu"},
                        {"subkey", v.subkey},
                        {"name", v.name},
                        {"type", static_cast<int>(v.type)},
                        {"data", v.type == RegType::binary ? hex : v.data},
                        {"wow64", v.wow64}};
}

// Lista kluczy utworzonych i poprzednich wartości sprzed importu HKLM (`undo_json` kroku `hklm`).
std::string hklm_undo_json(const std::vector<RegValue>& keys, const std::vector<RegValue>& prev) {
    json::array a;
    for (const RegValue& k : keys) {
        a.push_back(reg_json(k));
    }
    json::array p;
    for (const RegValue& v : prev) {
        p.push_back(reg_json(v));
    }
    return json::serialize(json::object{{"new_keys", std::move(a)}, {"prev", std::move(p)}});
}

std::optional<RegValue> reg_of(const json::value& j) {
    if (!j.is_object()) {
        return std::nullopt;
    }
    const auto& o = j.as_object();
    const auto str = [&](const char* k) -> std::string {
        const auto* v = o.if_contains(k);
        return v != nullptr && v->is_string() ? std::string(v->as_string()) : std::string{};
    };
    RegValue r;
    r.hive = str("hive") == "hklm" ? RegHive::hklm : RegHive::hkcu;
    r.subkey = str("subkey");
    r.name = str("name");
    const auto* t = o.if_contains("type");
    const std::int64_t type = t != nullptr && t->is_int64() ? t->as_int64() : 0;
    if (type < 0 || type > 3) {
        return std::nullopt;
    }
    r.type = static_cast<RegType>(type);
    r.data = str("data");
    if (r.type == RegType::binary) {
        if (r.data.size() % 2 != 0) {
            return std::nullopt;
        }
        std::string bytes;
        bytes.reserve(r.data.size() / 2);
        for (std::size_t i = 0; i < r.data.size(); i += 2) {
            unsigned int b = 0;
            const char* p = r.data.data() + i;
            const auto [end, ec] = std::from_chars(p, p + 2, b, 16);
            if (ec != std::errc{} || end != p + 2) {
                return std::nullopt;
            }
            bytes += static_cast<char>(b);
        }
        r.data = std::move(bytes);
    }
    const auto* w = o.if_contains("wow64");
    r.wow64 = w != nullptr && w->is_bool() && w->as_bool();
    return check_reg_value(r) ? std::optional(std::move(r)) : std::nullopt;
}

std::string now_text() {
    const auto t = std::chrono::current_zone()->to_local(std::chrono::system_clock::now());
    return std::format("{:%Y-%m-%d %H:%M:%S}", std::chrono::floor<std::chrono::seconds>(t));
}

std::wstring wide(std::string_view s) {
    if (s.empty()) {
        return {};
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

// Skąd naprawdę kopiuje krok `copy`.
fs::path copy_source(const ScriptStep& st, const ScriptFolders& f) {
    fs::path src = st.source;
    std::error_code ec;
    const fs::path support_app = f.support() / "app";
    if (!fs::exists(src, ec) && path_inside(src, support_app)) {
        // {supportDir}/app/… — te pliki mogą leżeć w katalogu gry
        src = f.app / src.lexically_normal().lexically_relative(support_app.lexically_normal());
    }
    if (!st.folder && !fs::is_regular_file(src, ec)) {
        // skrypt wskazuje miejsce sprzed przebudowy paczki: ten sam plik gdzie indziej w grze
        std::vector<fs::path> hits;
        ec.clear();
        for (auto it = fs::recursive_directory_iterator(f.app, ec); !ec && it != fs::end(it);
             it.increment(ec)) {
            if (it->is_regular_file(ec) &&
                lower(common::utf8_of(it->path().filename())) == lower(common::utf8_of(src.filename()))) {
                hits.push_back(it->path());
            }
        }
        std::ranges::sort(hits);
        if (!hits.empty()) {
            src = hits.front();
        }
    }
    return src;
}

// Suma pliku; pusta = nie ma go albo nie da się go odczytać.
std::string sum_of(const fs::path& p) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) {
        return {};
    }
    const auto sha = infra::sha256_file(p);
    return sha ? crypto::to_hex(*sha) : std::string{};
}

std::string file_key(const fs::path& p) {
    return lower(common::utf8_of(p.lexically_normal()));
}

std::string signature(const ScriptStep& st) {
    return json::serialize(json::array{static_cast<int>(st.kind), common::utf8_of(st.source),
                                       common::utf8_of(st.target), st.folder, st.keep, st.section, st.key,
                                       st.value, st.admin, reg_json(st.reg)});
}

std::string signature(const AdminOp& op) {
    return "admin " + admin_op_json(op);
}

std::string values_json(const std::vector<RegValue>& values) {
    json::array out;
    for (const RegValue& v : values) {
        out.push_back(reg_json(v));
    }
    return json::serialize(out);
}

}  // namespace

ClientResult<std::vector<GogFinalizer::Step>> GogFinalizer::steps(const std::string& package_id) {
    auto s = db_->prepare(
        "SELECT idx, kind, args_json, undo_json, needs_uac, state FROM finalize_steps WHERE package_id = ?1 "
        "ORDER BY idx");
    if (!s || !s->bind_text(1, package_id)) {
        return fail(ClientErrc::storage, "baza klienta: odczyt kroków finalizacji");
    }
    std::vector<Step> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            return out;
        }
        out.push_back({s->column_int(0), s->column_text(1), s->column_text(2), s->column_text(3),
                       s->column_int(4) != 0, s->column_text(5)});
    }
}

ClientResult<void> GogFinalizer::put(const std::string& package_id, const Step& st) {
    auto s = db_->prepare(
        "INSERT OR REPLACE INTO finalize_steps(package_id, idx, kind, args_json, undo_json, needs_uac, "
        "state) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7)");
    if (!s || !s->bind_text(1, package_id) || !s->bind_int(2, st.idx) || !s->bind_text(3, st.kind) ||
        !s->bind_text(4, st.args_json) || !s->bind_text(5, st.undo_json) ||
        !s->bind_int(6, st.needs_uac ? 1 : 0) || !s->bind_text(7, st.state)) {
        return fail(ClientErrc::storage, "baza klienta: zapis kroku finalizacji");
    }
    if (auto r = s->step(); !r) {
        return from_db(r.error());
    }
    return {};
}

ClientResult<void> GogFinalizer::drop(const std::string& package_id) {
    auto s = db_->prepare("DELETE FROM finalize_steps WHERE package_id = ?1 AND kind <> 'requires'");
    if (!s || !s->bind_text(1, package_id)) {
        return fail(ClientErrc::storage, "baza klienta: usuwanie kroków finalizacji");
    }
    if (auto r = s->step(); !r) {
        return from_db(r.error());
    }
    return {};
}

ClientResult<void> GogFinalizer::add_requires(const std::string& package_id,
                                              const std::vector<std::string>& requires_) {
    auto all = steps(package_id);
    if (!all) {
        return std::unexpected(std::move(all.error()));
    }
    std::int64_t idx = kRequiresIdx;
    std::set<std::string> have;
    for (const Step& st : *all) {
        if (st.kind == "requires") {
            have.insert(st.args_json);
            idx = std::max(idx, st.idx + 1);
        }
    }
    for (const std::string& dep : requires_) {
        if (have.contains(json::serialize(json::object{{"package", dep}}))) {
            continue;
        }
        if (auto r = put(package_id, {idx++, "requires", json::serialize(json::object{{"package", dep}}),
                                      "{}", false, "done"});
            !r) {
            return r;
        }
    }
    return {};
}

ClientResult<void> GogFinalizer::forget(const std::string& package_id) {
    auto s = db_->prepare("DELETE FROM finalize_steps WHERE package_id = ?1");
    if (!s || !s->bind_text(1, package_id)) {
        return fail(ClientErrc::storage, "baza klienta: usuwanie kroków finalizacji");
    }
    if (auto r = s->step(); !r) {
        return from_db(r.error());
    }
    return {};
}

ClientResult<std::int64_t> GogFinalizer::users_of(const std::string& dependency, const std::string& except) {
    auto s = db_->prepare(
        "SELECT COUNT(DISTINCT package_id) FROM finalize_steps WHERE kind = 'requires' AND args_json = ?1 "
        "AND package_id <> ?2");
    if (!s || !s->bind_text(1, json::serialize(json::object{{"package", dependency}})) ||
        !s->bind_text(2, except)) {
        return fail(ClientErrc::storage, "baza klienta: licznik zależności");
    }
    auto row = s->step();
    if (!row) {
        return from_db(row.error());
    }
    return *row ? s->column_int(0) : 0;
}

ClientResult<RedistResult> GogFinalizer::run_redist(const std::string& dependency, const fs::path& dir) {
    RedistResult res;
    auto all = steps(dependency);
    if (!all) {
        return std::unexpected(std::move(all.error()));
    }
    const std::string id = dependency.substr(dependency.find(':') + 1);
    if (std::ranges::any_of(*all, [](const Step& s) { return s.kind == "redist" && s.state == "done"; })) {
        return res;  // raz na komputer
    }
    const auto args = redist_arguments(id);
    const auto exe = args ? redist_installer(dir) : std::nullopt;
    if (!args || !exe || !run_redist_) {
        res.log.push_back(id + ": pominięty — " +
                          (!args  ? std::string("nieznany redist")
                           : !exe ? "brak jednego instalatora .exe"
                                  : "brak uruchamiania"));
        write_log(dependency, res.log);
        if (!args || !exe) {  // rozstrzygnięte: gra nie czeka na tę bibliotekę
            if (auto r = put(dependency, {kRedistIdx, "redist", "{}", "{}", true, "rejected"}); !r) {
                return std::unexpected(std::move(r.error()));
            }
        }
        return res;
    }
    Step st{kRedistIdx, "redist", json::serialize(json::object{{"exe", common::utf8_of(exe->filename())}}),
            "{}",       true,     "pending"};
    if (auto r = put(dependency, st); !r) {
        return std::unexpected(std::move(r.error()));
    }
    const RedistOutcome out = run_redist_(*exe, *args, id);
    switch (out.kind) {
        case RedistOutcome::Kind::done:
            st.state = "done";
            res.log.push_back(id + ": zainstalowany (kod " + std::to_string(out.exit_code) + "), " +
                              out.note);
            break;
        case RedistOutcome::Kind::declined:
            res.pending = true;
            res.log.push_back(id + ": czeka na zgodę w oknie UAC, " + out.note);
            break;
        case RedistOutcome::Kind::rejected:
            st.state = "rejected";
            res.log.push_back(id + ": pominięty — instalator spoza allowlisty, " + out.note);
            break;
        case RedistOutcome::Kind::failed:
            st.state = "failed";
            res.failure = out.exit_code != 0
                              ? "instalator zakończył się kodem " + std::to_string(out.exit_code)
                              : out.note;
            res.log.push_back(id + ": błąd instalatora (kod " + std::to_string(out.exit_code) + "), " +
                              out.note);
            break;
    }
    if (auto r = put(dependency, st); !r) {
        return std::unexpected(std::move(r.error()));
    }
    write_log(dependency, res.log);
    return res;
}

ClientResult<std::optional<bool>> GogFinalizer::state(const std::string& package_id) {
    auto all = steps(package_id);
    if (!all) {
        return std::unexpected(std::move(all.error()));
    }
    if (std::ranges::none_of(*all, [](const Step& s) { return s.kind == "done"; })) {
        return std::optional<bool>{};
    }
    return std::optional<bool>(std::ranges::any_of(*all, [](const Step& s) {
        return ((s.kind == "hklm" || s.kind == "hklm_del" || s.kind == "sdb" || s.kind == "admin") &&
                s.state == "pending") ||
               (s.kind == "done" && s.args_json != "{}");
    }));
}

bool GogFinalizer::unfinished(const std::string& package_id) {
    if (const auto own = state(package_id); own && own->value_or(false)) {
        return true;
    }
    const auto all = steps(package_id);
    return all && std::ranges::any_of(*all, [this](const Step& s) {
               if (s.kind != "requires") {
                   return false;
               }
               boost::system::error_code ec;
               const json::value v = json::parse(s.args_json, ec);
               const auto* dep = !ec && v.is_object() ? v.get_object().if_contains("package") : nullptr;
               if (dep == nullptr || !dep->is_string()) {
                   return false;
               }
               const auto needed = steps(std::string(dep->get_string()));
               // Bez wiersza: pobrana, ale jeszcze nieuruchomiona (8-109).
               return needed && std::ranges::none_of(*needed, [](const Step& r) {
                          return r.kind == "redist" && r.state != "pending";
                      });
           });
}

void GogFinalizer::write_log(const std::string& package_id, const std::vector<std::string>& lines) const {
    std::error_code ec;
    const fs::path dir = root_.data() / "logs";
    fs::create_directories(dir, ec);
    std::string name = package_id;
    std::ranges::replace(name, ':', '-');
    std::ofstream out(dir / ("finalize-" + name + ".log"), std::ios::binary | std::ios::app);
    for (const std::string& l : lines) {
        out << now_text() << ' ' << l << "\r\n";
    }
}

std::vector<RegValue> GogFinalizer::missing_keys(const std::vector<RegValue>& values) const {
    std::vector<RegValue> out;
    for (const RegValue& v : values) {
        for (const bool view : {true, false}) {
            if (!view && v.wow64) {
                continue;  // tylko widok WOW6432Node
            }
            RegValue k{.hive = RegHive::hklm, .subkey = v.subkey, .wow64 = view};
            const bool listed = std::ranges::any_of(out, [&](const RegValue& o) {
                return o.wow64 == view && lower(o.subkey) == lower(v.subkey);
            });
            if (!listed && !registry_->key_exists(k)) {
                out.push_back(std::move(k));
            }
        }
    }
    return out;
}

std::vector<RegValue> GogFinalizer::previous_hklm(const std::vector<RegValue>& values) const {
    std::vector<RegValue> out;
    for (const RegValue& v : values) {
        if (const auto before = registry_->read(v)) {
            out.push_back(*before);
        }
    }
    return out;
}

namespace {

// Usuwa puste klucze HKLM bez rekurencji (RegDeleteKeyExW), od najgłębszych podkluczy.
void drop_empty_hklm_keys(const std::vector<RegValue>& drop_keys) {
    std::vector<RegValue> keys;
    for (const RegValue& k : drop_keys) {
        if (k.hive == RegHive::hklm && allowed_subkey(k.subkey)) {
            keys.push_back(k);
        }
    }
    std::ranges::sort(keys,
                      [](const RegValue& a, const RegValue& b) { return a.subkey.size() > b.subkey.size(); });
    for (const RegValue& k : keys) {
        const REGSAM view = k.wow64 ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
        const std::wstring sub = wide(k.subkey);
        HKEY h = nullptr;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, sub.c_str(), 0, KEY_QUERY_VALUE | view, &h) != ERROR_SUCCESS) {
            continue;
        }
        DWORD subkeys = 0;
        DWORD values_count = 0;
        const LSTATUS q = RegQueryInfoKeyW(h, nullptr, nullptr, nullptr, &subkeys, nullptr, nullptr,
                                           &values_count, nullptr, nullptr, nullptr, nullptr);
        RegCloseKey(h);
        if (q == ERROR_SUCCESS && subkeys == 0 && values_count == 0) {
            RegDeleteKeyExW(HKEY_LOCAL_MACHINE, sub.c_str(), view, 0);
        }
    }
}

}  // namespace

ClientResult<ElevatedRun> import_reg_file(const fs::path& tmp, const std::vector<RegValue>& values,
                                          bool remove, const std::vector<RegValue>& drop_keys,
                                          const Elevate& elevate) {
    const std::wstring text = wide(reg_file(values, remove));
    std::string bytes = "\xFF\xFE";  // BOM UTF-16LE: format `reg.exe import`
    for (const wchar_t c : text) {
        bytes += static_cast<char>(static_cast<unsigned>(c) & 0xFFU);
        bytes += static_cast<char>((static_cast<unsigned>(c) >> 8U) & 0xFFU);
    }
    auto token = crypto::random_token(16);
    if (!token) {
        return fail(ClientErrc::disk, "losowa nazwa katalogu tymczasowego");
    }
    std::error_code ec;
    fs::create_directories(tmp, ec);
    const fs::path dir = tmp / *token;
    if (!fs::create_directory(dir, ec) || ec) {
        return fail(ClientErrc::disk, "katalog tymczasowy już istnieje albo nie powstał");
    }
    const fs::path file = dir / "es-finalize.reg";
    // CREATE_NEW bez współdzielenia na czas zapisu; potem uchwyt tylko do odczytu z FILE_SHARE_READ trzymany
    // do końca `reg.exe` (zapisu i usunięcia nie ma nikt, `reg.exe` nie otwiera pliku z otwartym zapisem) i
    // porównanie treści przez ten uchwyt: `reg.exe` czyta dokładnie porównane bajty.
    HANDLE w =
        CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (w == INVALID_HANDLE_VALUE) {
        fs::remove(dir, ec);
        return fail(ClientErrc::disk, "plik .reg nie powstał");
    }
    DWORD n = 0;
    const bool written = WriteFile(w, bytes.data(), static_cast<DWORD>(bytes.size()), &n, nullptr) != 0 &&
                         n == bytes.size() && FlushFileBuffers(w) != 0;
    CloseHandle(w);
    HANDLE h = written ? CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL, nullptr)
                       : INVALID_HANDLE_VALUE;
    const auto cleanup = [&] {
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
        fs::remove(file, ec);
        fs::remove(dir, ec);
    };
    std::string back(bytes.size() + 1, '\0');  // +1: dopisany koniec też jest zmianą
    DWORD got = 0;
    if (h == INVALID_HANDLE_VALUE ||
        ReadFile(h, back.data(), static_cast<DWORD>(back.size()), &got, nullptr) == 0 ||
        got != bytes.size() || back.compare(0, got, bytes) != 0) {
        cleanup();
        return fail(ClientErrc::disk, "plik .reg zmieniony przed importem");
    }
    wchar_t sys[MAX_PATH] = {};
    const UINT len = GetSystemDirectoryW(sys, MAX_PATH);                // NOLINT(*-array-to-pointer-decay)
    const fs::path reg = fs::path(std::wstring(sys, len)) / "reg.exe";  // NOLINT(*-array-to-pointer-decay)
    const ElevatedRun run = elevate(reg, L"import \"" + file.wstring() + L"\"");
    cleanup();
    if (remove && run.launched && run.exit_code == 0 && !drop_keys.empty()) {
        drop_empty_hklm_keys(drop_keys);
    }
    return run;
}

ClientResult<ElevatedRun> run_sdbinst(const fs::path& sdb, const std::string& guid, bool remove,
                                      const Elevate& elevate) {
    const auto id = sdb_guid(guid);
    if (!id) {
        return fail(ClientErrc::protocol, "installSDB: zły GUID");
    }
    std::array<wchar_t, MAX_PATH> sys{};
    const UINT len = GetSystemDirectoryW(sys.data(), MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return fail(ClientErrc::disk, "katalog systemowy Windows");
    }
    const fs::path exe = fs::path(std::wstring(sys.data(), len)) / "sdbinst.exe";
    if (remove) {
        return elevate(exe, L"-q -u -g " + common::path_of(*id).wstring());
    }
    // Uchwyt bez współdzielenia zapisu i usuwania do końca `sdbinst`: pliku nie da się podmienić po
    // sprawdzeniu.
    HANDLE h = CreateFileW(sdb.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return fail(ClientErrc::disk, "installSDB: brak pliku " + common::utf8_of(sdb.filename()));
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const bool plain =
        GetFileInformationByHandle(h, &info) != 0 &&
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) == 0 &&
        info.nFileSizeHigh == 0 && info.nFileSizeLow <= kMaxSdbBytes;
    if (!plain || lower(common::utf8_of(sdb.extension())) != ".sdb" || !sdb.is_absolute()) {
        CloseHandle(h);
        return fail(ClientErrc::protocol, "installSDB: plik nie jest zwykłym plikiem .sdb do 1 MiB");
    }
    const ElevatedRun run = elevate(exe, L"-q \"" + sdb.wstring() + L"\"");
    CloseHandle(h);
    return run;
}

ClientResult<std::optional<bool>> GogFinalizer::sdb(const fs::path& file, const std::string& guid,
                                                    bool remove, std::vector<std::string>& log) {
    std::optional<ClientResult<ElevatedRun>> via_session;
    if (sdb_runner_) {
        via_session = sdb_runner_(file, guid, remove);
    }
    auto ran = via_session ? std::move(*via_session) : run_sdbinst(file, guid, remove, elevate_);
    const std::string what = std::string(remove ? "usunięcie" : "instalacja") + " bazy zgodności " + guid;
    if (!ran) {
        log.push_back(what + ": " + ran.error().message);
        return std::optional<bool>(false);
    }
    if (!ran->launched) {
        log.push_back(what + (ran->error == kUacCancelled ? ": odmowa w oknie UAC, do ponowienia"
                                                          : ": Windows nie uruchomił sdbinst"));
        return ran->error == kUacCancelled ? std::optional<bool>{} : std::optional<bool>(false);
    }
    if (ran->exit_code != 0) {
        log.push_back(what + ": sdbinst zakończył się kodem " + std::to_string(ran->exit_code));
        return std::optional<bool>(false);
    }
    log.push_back(what);
    return std::optional<bool>(true);
}

std::optional<bool> GogFinalizer::run_op(const AdminOp& op, std::vector<std::string>& log) {
    const std::string what = "Execute " + common::utf8_of(op.file.filename()) +
                             (op.kind == AdminOp::Kind::exec ? "" : " (" + admin_op_json(op) + ")");
    if (!op_runner_) {
        log.push_back(what + ": pominięte (brak wykonawcy)");
        return std::optional<bool>(false);
    }
    auto ran = op_runner_(op);
    if (!ran) {
        log.push_back(what + ": " + ran.error().message);
        return std::optional<bool>(false);
    }
    if (!ran->launched) {
        log.push_back(what + (ran->error == kUacCancelled
                                  ? ": odmowa w oknie UAC, do ponowienia"
                                  : ": Windows nie uruchomił programu, kod " + std::to_string(ran->error)));
        return ran->error == kUacCancelled ? std::optional<bool>{} : std::optional<bool>(false);
    }
    const bool ok = admin_exit_ok(op, ran->exit_code);
    log.push_back(what + (ok ? "" : ": kod wyjścia ") + (ok ? "" : std::to_string(ran->exit_code)));
    return std::optional<bool>(ok);
}

ClientResult<void> GogFinalizer::admin_step(const std::string& package_id, Step& st, FinalizeResult& res) {
    if (auto r = put(package_id, st); !r) {  // `pending` przed oknem UAC
        return r;
    }
    const auto op = admin_op_from(st.args_json);
    const std::optional<bool> done = op ? run_op(*op, res.log) : std::optional<bool>(false);
    st.state = !done ? "pending" : (*done ? "done" : "failed");
    res.hklm_pending = res.hklm_pending || !done;
    return put(package_id, st);
}

ClientResult<void> GogFinalizer::sdb_step(const std::string& package_id, Step& st, FinalizeResult& res) {
    if (auto r = put(package_id, st);
        !r) {  // `pending` przed oknem UAC: przerwanie zostawia krok do ponowienia
        return r;
    }
    boost::system::error_code ec;
    const json::value args = json::parse(st.args_json, ec);
    const json::value* file = !ec && args.is_object() ? args.as_object().if_contains("file") : nullptr;
    const json::value* guid = !ec && args.is_object() ? args.as_object().if_contains("guid") : nullptr;
    std::optional<bool> done(false);
    if (file != nullptr && file->is_string() && guid != nullptr && guid->is_string()) {
        auto r = sdb(common::path_of(std::string(file->as_string())), std::string(guid->as_string()), false,
                     res.log);
        if (!r) {
            return std::unexpected(std::move(r.error()));
        }
        done = *r;
    }
    st.state = !done ? "pending" : (*done ? "done" : "failed");
    res.hklm_pending = res.hklm_pending || !done;
    return put(package_id, st);
}

ClientResult<bool> GogFinalizer::import_hklm(const std::vector<RegValue>& values, bool remove,
                                             const std::vector<RegValue>& drop_keys,
                                             std::vector<std::string>& log) {
    std::optional<ClientResult<ElevatedRun>> via_session;
    if (reg_importer_) {
        via_session = reg_importer_(values, remove, drop_keys);
    }
    auto ran = via_session ? std::move(*via_session)
                           : import_reg_file(root_.data() / "tmp", values, remove, drop_keys, elevate_);
    if (!ran) {
        return std::unexpected(std::move(ran.error()));
    }
    const ElevatedRun run = *ran;
    if (!run.launched && run.error != kUacCancelled) {
        return fail(ClientErrc::disk, "Windows nie uruchomił reg.exe jako administrator: " +
                                          common::system_error_text(static_cast<int>(run.error)));
    }
    if (!run.launched) {
        log.emplace_back("HKLM: odmowa w oknie UAC, wpisy do ponowienia");
        return false;
    }
    if (run.exit_code != 0) {
        return fail(ClientErrc::disk, "reg.exe import zakończył się kodem " + std::to_string(run.exit_code));
    }
    if (!remove) {
        for (const RegValue& v : values) {
            const auto now = registry_->read(v);
            if (!now || now->data != v.data || now->type != v.type) {
                log.push_back("HKLM: po imporcie inna wartość " + v.subkey + "\\" + v.name);
            }
        }
    }
    return true;
}

ClientResult<FinalizeResult> GogFinalizer::finalize(const std::string& package_id,
                                                    const GogInstallInfo& info) {
    FinalizeResult res;
    if (auto r = finalize_into(package_id, info, res); !r) {
        res.log.push_back("błąd: " + r.error().message);  // dziennik także przy błędzie
        write_log(package_id, res.log);
        return std::unexpected(std::move(r.error()));
    }
    return res;
}

// Stan sprzed podmiany plików gry (8-109), w `args_json` kroku `done`: wykonane kroki i sumy ich plików.
struct GogFinalizer::Before {
    std::set<std::string> known;
    std::map<std::string, std::string> files;  // pusta suma = pliku nie było
    std::set<std::string> ready;  // kroki plików rozstrzygnięte w próbie, która się nie dokończyła

    [[nodiscard]] std::string was(const fs::path& p) const {
        const auto it = files.find(file_key(p));
        return it == files.end() ? std::string{} : it->second;
    }
    // Czy wykonać krok: nowy albo taki, którego plik podmieniła lub skasowała aktualizacja.
    [[nodiscard]] bool again(const ScriptStep& st, bool done, const fs::path& app) const {
        if (ready.contains(signature(st))) {
            return false;
        }
        switch (st.kind) {
            case ScriptStep::Kind::skipped:
                return false;
            case ScriptStep::Kind::copy:
                return true;  // rozstrzyga każdy plik osobno
            case ScriptStep::Kind::set_ini:
            case ScriptStep::Kind::save_to_file:
            case ScriptStep::Kind::read_only: {
                const std::string old = was(st.target);
                // Poza folderem gry aktualizacja niczego nie podmienia: tam inna treść to zmiana gracza.
                return !done || (!old.empty() && path_inside(st.target, app) && old != sum_of(st.target));
            }
            default:
                return !done;
        }
    }
    [[nodiscard]] bool copy(const fs::path& from, const fs::path& to, bool done, const fs::path& app) const {
        const std::string old = was(to);
        const std::string now = sum_of(to);
        const bool inside = path_inside(to, app);
        if (now.empty()) {  // nie wraca plik, którego pozbył się gracz
            return !done || (inside && !old.empty()) || was(from).empty();
        }
        if (old.empty()) {
            return !done && inside;
        }
        // Podmieniony przez aktualizację (tylko w folderze gry) albo niezmieniony przez gracza.
        return old != now ? inside : old == was(from);
    }
};

ClientResult<std::vector<ScriptStep>> GogFinalizer::make_plan(const GogInstallInfo& info,
                                                              std::vector<AdminOp>& admins,
                                                              std::vector<std::string>& log) {
    ScriptFolders f = folders_(info.app);
    f.app = info.app;
    std::vector<ScriptStep> plan;
    const fs::path script = info.app / ("goggame-" + info.product_id + ".script");
    std::error_code ec;
    if (fs::is_regular_file(script, ec) && !fs::is_symlink(script, ec)) {
        const auto text = read_all(script, kMaxScriptBytes);
        if (!text) {
            return fail(ClientErrc::disk, "odczyt skryptu gry");
        }
        auto planned = plan_script(*text, f, info.product_id, info.language);
        if (!planned) {
            return std::unexpected(std::move(planned.error()));
        }
        plan = std::move(*planned);
    }

    // Flagi zgodności z zadań `.info`, jak instalator GOG (5c-35): wpisy `Layers` w HKCU i HKLM.
    const fs::path info_file = info.app / ("goggame-" + info.product_id + ".info");
    if (fs::is_regular_file(info_file, ec) && !fs::is_symlink(info_file, ec)) {
        if (const auto text = read_all(info_file, kMaxScriptBytes)) {
            std::ranges::move(compat_layer_steps(*text, info.app), std::back_inserter(plan));
        }
    }

    // `Execute` (5c-35): skrypt `.cmd` ze znanymi poleceniami → wpisy rejestru i kroki administratora; reszta
    // jako program (z `runAsAdmin` po HKLM w sesji UAC, bez — w kolejności skryptu).
    {
        std::vector<ScriptStep> expanded;
        for (ScriptStep& st : plan) {
            if (st.kind == ScriptStep::Kind::galaxy) {
                // Instalator Galaxy nie jest uruchamiany: jego wpisy rejestru z nagłówka Inno (jak NXT).
                const std::string name = common::utf8_of(st.target.filename());
                auto header = reparse_free(st.target, f)
                                  ? inno_header(st.target)
                                  : ClientResult<std::string>(std::unexpected(
                                        ClientError{ClientErrc::disk, "dowiązanie w ścieżce"}));
                if (!header) {
                    expanded.push_back({.kind = ScriptStep::Kind::skipped,
                                        .note = "Execute " + name + ": " + header.error().message});
                    continue;
                }
                auto steps = galaxy_steps(inno_registry(*header), f, info.product_id, info.language);
                log.push_back("Execute " + name + ": " + std::to_string(steps.size()) +
                              " wpisów rejestru z nagłówka Inno (bez uruchamiania)");
                std::ranges::move(steps, std::back_inserter(expanded));
                continue;
            }
            if (st.kind != ScriptStep::Kind::execute) {
                expanded.push_back(std::move(st));
                continue;
            }
            const std::string name = common::utf8_of(st.target.filename());
            const std::string ext = lower(common::utf8_of(st.target.extension()));
            std::optional<std::vector<CmdStep>> cmd;
            if ((ext == ".cmd" || ext == ".bat") && fs::is_regular_file(st.target, ec) &&
                reparse_free(st.target, f)) {
                if (const auto text = read_all(st.target, std::uintmax_t{64} * 1024U)) {
                    cmd = parse_cmd(*text, st.target.parent_path());
                }
            }
            if (!cmd) {
                AdminOp op{.kind = AdminOp::Kind::exec,
                           .file = st.target,
                           .args = st.value,
                           .cwd = st.source,
                           .root = info.app,
                           .admin = st.admin};
                if (op.admin) {
                    admins.push_back(std::move(op));
                } else {
                    expanded.push_back(std::move(st));
                }
                continue;
            }
            for (CmdStep& c : *cmd) {
                if (c.op) {
                    c.op->root = info.app;
                    // Plik spoza katalogu gry (systemowa DLL, UNC) nie dostaje praw administratora (5c-35e,
                    // NXT).
                    if (const std::string why = check_admin_op(*c.op); !why.empty()) {
                        std::string note = "Execute " + name;
                        note.append(": krok pominięty — ").append(why);
                        expanded.push_back({.kind = ScriptStep::Kind::skipped, .note = std::move(note)});
                    } else {
                        admins.push_back(std::move(*c.op));
                    }
                } else if (!c.reg) {
                    continue;
                } else if (check_reg_value(*c.reg)) {
                    expanded.push_back({.kind = ScriptStep::Kind::registry, .reg = std::move(*c.reg)});
                } else {
                    expanded.push_back(
                        {.kind = ScriptStep::Kind::skipped,
                         .note = "Execute " + name + ": wpis rejestru spoza allowlisty " + c.reg->subkey});
                }
            }
            log.push_back("Execute " + name + " (" + std::to_string(cmd->size()) + " kroków)");
        }
        plan = std::move(expanded);
    }
    return plan;
}

ClientResult<void> GogFinalizer::run_files(const std::string& package_id, const GogInstallInfo& info,
                                           const std::vector<ScriptStep>& plan, std::int64_t& idx,
                                           Before* updated, std::vector<RegValue>& hklm,
                                           std::vector<RegValue>& hklm_del, std::vector<Step>& sdbs,
                                           FinalizeResult& res) {
    const auto same_value = [](const RegValue& a, const RegValue& b) {
        return a.hive == b.hive && a.wow64 == b.wow64 && lower(a.subkey) == lower(b.subkey) &&
               lower(a.name) == lower(b.name);
    };
    ScriptFolders f = folders_(info.app);
    f.app = info.app;
    std::error_code ec;
    const auto settled = [&](const ScriptStep& st) {
        using K = ScriptStep::Kind;
        if (updated != nullptr && (st.kind == K::copy || st.kind == K::set_ini ||
                                   st.kind == K::save_to_file || st.kind == K::read_only)) {
            updated->ready.insert(signature(st));
        }
    };
    // Atrybuty wracają po zapisie; przy instalacji ustawia je skrypt (attrib +r z poprzedniej gry znika).
    const auto unlock = [](const fs::path& p) {
        const DWORD attrs = GetFileAttributesW(p.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES) {
            SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
        }
        return attrs;
    };
    const auto relock = [&](const fs::path& p, DWORD attrs) {
        if (updated != nullptr && attrs != INVALID_FILE_ATTRIBUTES) {
            SetFileAttributesW(p.c_str(), attrs);
        }
    };
    for (const ScriptStep& st : plan) {
        const bool known = updated != nullptr && updated->known.contains(signature(st));
        if (updated != nullptr && !updated->again(st, known, info.app)) {
            settled(st);
            continue;
        }
        Step row{++idx, "", "{}", "{}", false, "done"};
        json::array created;
        const auto created_file = [&](const fs::path& p) {
            if (auto t = token_of(p, f)) {
                created.emplace_back(*t);
            }
        };
        const auto safe = [&](const fs::path& p) -> ClientResult<void> {
            if (!reparse_free(p, f)) {
                return fail(ClientErrc::disk, "punkt ponownej analizy w ścieżce: " + common::utf8_of(p));
            }
            return {};
        };
        switch (st.kind) {
            case ScriptStep::Kind::copy: {
                row.kind = "copy";
                const fs::path src = copy_source(st, f);
                std::vector<std::pair<fs::path, fs::path>> pairs;
                if (st.folder && fs::is_directory(src, ec)) {
                    std::error_code same;
                    if (fs::equivalent(src, st.target, same)) {
                        res.log.emplace_back("supportData: pliki już w katalogu gry");
                    } else {
                        ec.clear();
                        for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::end(it);
                             it.increment(ec)) {
                            if (it->is_regular_file(ec)) {
                                pairs.emplace_back(it->path(),
                                                   st.target / it->path().lexically_relative(src));
                            }
                        }
                    }
                } else if (!st.folder && fs::is_regular_file(src, ec)) {
                    const bool into = fs::is_directory(st.target, ec) || !st.target.has_extension();
                    pairs.emplace_back(src, into ? st.target / src.filename() : st.target);
                } else {
                    if (known) {
                        continue;  // ten krok jest już wykonany, a nowa wersja nie ma jego źródła
                    }
                    return fail(ClientErrc::disk, "supportData: brak źródła " + common::utf8_of(st.source));
                }
                for (const auto& [from, to] : pairs) {
                    if (updated != nullptr && !updated->copy(from, to, known, info.app)) {
                        continue;
                    }
                    if ((st.keep && fs::exists(to, ec)) || same_content(from, to)) {
                        continue;
                    }
                    if (auto s = safe(to); !s) {
                        return std::unexpected(std::move(s.error()));
                    }
                    const bool fresh = !fs::exists(to, ec);
                    fs::create_directories(to.parent_path(), ec);
                    const DWORD attrs = unlock(to);
                    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
                    relock(to, attrs);
                    if (ec) {
                        return fail(ClientErrc::disk,
                                    "kopia " + common::utf8_of(to) + ": " + common::error_text(ec));
                    }
                    if (fresh) {
                        created_file(to);
                    }
                }
                res.log.push_back("supportData " + common::utf8_of(src.filename()));
                break;
            }
            case ScriptStep::Kind::make_folder: {
                row.kind = "folder";
                if (auto s = safe(st.target); !s) {
                    return std::unexpected(std::move(s.error()));
                }
                std::vector<fs::path> made;
                for (fs::path p = st.target; !fs::exists(p, ec) && p.has_relative_path();
                     p = p.parent_path()) {
                    made.push_back(p);
                }
                fs::create_directories(st.target, ec);
                if (ec) {
                    return fail(ClientErrc::disk,
                                "folder " + common::utf8_of(st.target) + ": " + common::error_text(ec));
                }
                for (const fs::path& p : made) {
                    created_file(p);
                }
                res.log.push_back("folder " + common::utf8_of(st.target.filename()));
                break;
            }
            case ScriptStep::Kind::set_ini:
            case ScriptStep::Kind::save_to_file: {
                const bool ini = st.kind == ScriptStep::Kind::set_ini;
                row.kind = ini ? "ini" : "file";
                if (auto s = safe(st.target); !s) {
                    return std::unexpected(std::move(s.error()));
                }
                const bool fresh = !fs::exists(st.target, ec);
                std::string content = st.value;
                if (ini) {
                    const auto old = fresh ? std::optional<std::string>("") : read_all(st.target, 16U << 20U);
                    if (!old) {
                        return fail(ClientErrc::disk, "odczyt " + common::utf8_of(st.target));
                    }
                    content = ini_set(*old, st.section, st.key, st.value);
                }
                fs::create_directories(st.target.parent_path(), ec);
                const DWORD attrs = unlock(st.target);
                const bool written = write_all(st.target, content);
                relock(st.target, attrs);
                if (!written) {
                    return fail(ClientErrc::disk, "zapis " + common::utf8_of(st.target));
                }
                if (fresh) {
                    created_file(st.target);
                }
                res.log.push_back(row.kind + " " + common::utf8_of(st.target.filename()));
                break;
            }
            case ScriptStep::Kind::del_registry: {
                if (st.reg.hive == RegHive::hklm) {  // w kolejności skryptu: późniejszy zapis wygrywa
                    std::erase_if(hklm, [&](const RegValue& v) { return same_value(v, st.reg); });
                    hklm_del.push_back(st.reg);
                    --idx;
                    continue;
                }
                row.kind = "hkcu_del";
                const auto before = registry_->read(st.reg);
                row.args_json = json::serialize(reg_json(st.reg));
                row.undo_json = json::serialize(
                    json::object{{"prev", before ? reg_json(*before) : json::value(nullptr)}});
                if (before && !registry_->remove_user(st.reg)) {
                    return fail(ClientErrc::disk, "usunięcie HKCU\\" + st.reg.subkey + "\\" + st.reg.name);
                }
                res.log.push_back("delRegistry HKCU\\" + st.reg.subkey + " " + st.reg.name);
                if (auto r = put(package_id, row); !r) {
                    return std::unexpected(std::move(r.error()));
                }
                continue;
            }
            case ScriptStep::Kind::registry: {
                if (st.reg.hive == RegHive::hklm) {
                    std::erase_if(hklm_del, [&](const RegValue& v) { return same_value(v, st.reg); });
                    hklm.push_back(st.reg);
                    --idx;
                    continue;
                }
                row.kind = "hkcu";
                const bool new_key = !registry_->key_exists(st.reg);
                const auto before = registry_->read(st.reg);
                row.args_json = json::serialize(reg_json(st.reg));
                row.undo_json = json::serialize(json::object{
                    {"prev", before ? reg_json(*before) : json::value(nullptr)}, {"new_key", new_key}});
                if (auto r = put(package_id, row); !r) {
                    return std::unexpected(std::move(r.error()));
                }
                if (!registry_->write_user(st.reg)) {
                    return fail(ClientErrc::disk, "zapis HKCU\\" + st.reg.subkey + "\\" + st.reg.name);
                }
                res.log.push_back("HKCU\\" + st.reg.subkey + " " + st.reg.name);
                continue;
            }
            case ScriptStep::Kind::save_path:
                row.kind = "save_path";
                row.args_json = json::serialize(json::object{{"path", token_of(st.target, f).value_or("")}});
                break;
            case ScriptStep::Kind::execute: {
                // Bez `runAsAdmin` (np. `clean.bat`): od razu, bez UAC, bez cofania.
                const AdminOp op{.kind = AdminOp::Kind::exec,
                                 .file = st.target,
                                 .args = st.value,
                                 .cwd = st.source,
                                 .root = info.app,
                                 .admin = false};
                row.kind = "exec";
                row.args_json = admin_op_json(op);
                row.state = run_op(op, res.log) == std::optional<bool>(true) ? "done" : "failed";
                break;
            }
            case ScriptStep::Kind::read_only: {
                row.kind = "attrib";
                row.args_json = json::serialize(json::object{{"file", token_of(st.target, f).value_or("")}});
                const DWORD attrs = GetFileAttributesW(st.target.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 ||
                    !reparse_free(st.target, f) ||
                    SetFileAttributesW(st.target.c_str(), attrs | FILE_ATTRIBUTE_READONLY) == 0) {
                    row.state = "failed";
                    res.log.push_back("attrib +r: brak pliku " + common::utf8_of(st.target.filename()));
                } else {
                    res.log.push_back("attrib +r " + common::utf8_of(st.target.filename()));
                }
                break;
            }
            case ScriptStep::Kind::install_sdb:
                // Po imporcie HKLM, w tej samej sesji UAC; ścieżka bezwzględna, bo GRAJ ponawia bez katalogu
                // gry.
                sdbs.push_back(
                    {kSdbIdx + static_cast<std::int64_t>(sdbs.size()), "sdb",
                     json::serialize(json::object{{"file", common::utf8_of(st.target)}, {"guid", st.value}}),
                     "{}", true, "pending"});
                --idx;
                continue;
            case ScriptStep::Kind::galaxy:  // rozwinięte wyżej
            case ScriptStep::Kind::skipped:
                row.kind = "skipped";
                row.args_json = json::serialize(json::object{{"note", st.note}});
                res.log.push_back("pominięte: " + st.note);
                break;
        }
        if (row.kind != "save_path" && row.kind != "skipped") {
            row.undo_json = json::serialize(json::object{{"created", std::move(created)}});
        }
        if (auto r = put(package_id, row); !r) {
            return std::unexpected(std::move(r.error()));
        }
        settled(st);
    }
    return {};
}

ClientResult<void> GogFinalizer::before_update(const std::string& package_id, const GogInstallInfo& info) {
    auto all = steps(package_id);
    if (!all) {
        return std::unexpected(std::move(all.error()));
    }
    const auto done = std::ranges::find(*all, "done", &Step::kind);
    if (done == all->end()) {
        return {};  // niedokończona zacznie się od nowa
    }
    if (done->args_json !=
        "{}") {  // zapamiętany stan starszej wersji zostaje, ale kroki nowej są do zrobienia
        boost::system::error_code ec;
        json::value saved = json::parse(done->args_json, ec);
        if (!ec && saved.is_object() && saved.get_object().erase("ready") != 0) {
            Step st = *done;
            st.args_json = json::serialize(saved);
            return put(package_id, st);
        }
        return {};
    }
    std::vector<AdminOp> admins;
    std::vector<std::string> log;
    auto plan = make_plan(info, admins, log);
    if (!plan) {
        write_log(package_id, {"stan przed aktualizacją: " + plan.error().message});
        return {};
    }
    ScriptFolders f = folders_(info.app);
    f.app = info.app;
    json::array known;
    json::object files;
    const auto remember = [&](const fs::path& p) { files[file_key(p)] = sum_of(p); };
    for (const ScriptStep& st : *plan) {
        known.emplace_back(signature(st));
        if (st.kind == ScriptStep::Kind::set_ini || st.kind == ScriptStep::Kind::save_to_file ||
            st.kind == ScriptStep::Kind::read_only) {
            remember(st.target);
        } else if (st.kind == ScriptStep::Kind::copy) {
            const fs::path src = copy_source(st, f);
            std::error_code ec;
            if (!st.folder) {
                const bool into = fs::is_directory(st.target, ec) || !st.target.has_extension();
                remember(src);
                remember(into ? st.target / src.filename() : st.target);
            } else if (fs::is_directory(src, ec)) {
                for (auto it = fs::recursive_directory_iterator(src, ec); !ec && it != fs::end(it);
                     it.increment(ec)) {
                    if (it->is_regular_file(ec)) {
                        remember(it->path());
                        remember(st.target / it->path().lexically_relative(src));
                    }
                }
            }
        }
    }
    for (const AdminOp& op : admins) {
        known.emplace_back(signature(op));
    }
    Step st = *done;
    st.args_json = json::serialize(json::object{{"known", std::move(known)}, {"files", std::move(files)}});
    return put(package_id, st);
}

ClientResult<void> GogFinalizer::after_update(const std::string& package_id, const GogInstallInfo& info) {
    FinalizeResult res;
    auto r = catch_up(package_id, info, res);
    if (!r) {
        res.log.push_back("błąd po aktualizacji: " + r.error().message);
    }
    if (!res.log.empty()) {
        write_log(package_id, res.log);
    }
    return r;
}

ClientResult<void> GogFinalizer::catch_up(const std::string& package_id, const GogInstallInfo& info,
                                          FinalizeResult& res) {
    auto all = steps(package_id);
    if (!all) {
        return std::unexpected(std::move(all.error()));
    }
    const auto done = std::ranges::find(*all, "done", &Step::kind);
    if (done == all->end() || done->args_json == "{}" || info.app.empty()) {
        return {};
    }
    Before before;
    boost::system::error_code jec;
    const json::value saved = json::parse(done->args_json, jec);
    const auto* o = jec ? nullptr : saved.if_object();
    const auto* known = o != nullptr ? o->if_contains("known") : nullptr;
    const auto* files = o != nullptr ? o->if_contains("files") : nullptr;
    if (known != nullptr && known->is_array() && files != nullptr && files->is_object()) {
        for (const json::value& v : known->get_array()) {
            if (v.is_string()) {
                before.known.emplace(v.get_string());
            }
        }
        for (const auto& [path, sum] : files->get_object()) {
            if (sum.is_string()) {
                before.files.emplace(path, sum.get_string());
            }
        }
        if (const auto* ready = o->if_contains("ready"); ready != nullptr && ready->is_array()) {
            for (const json::value& v : ready->get_array()) {
                if (v.is_string()) {
                    before.ready.emplace(v.get_string());
                }
            }
        }
        std::vector<AdminOp> admins;
        auto plan = make_plan(info, admins, res.log);
        if (!plan) {
            return std::unexpected(std::move(plan.error()));
        }
        // Numery po wszystkich dotychczasowych: cofanie idzie od końca, więc najpierw nowe kroki.
        std::int64_t idx = 0;
        for (const Step& st : *all) {
            idx = st.idx < kDoneIdx ? std::max(idx, st.idx) : idx;
        }
        std::vector<RegValue> hklm;
        std::vector<RegValue> hklm_del;
        std::vector<Step> sdbs;
        if (auto r = run_files(package_id, info, *plan, idx, &before, hklm, hklm_del, sdbs, res); !r) {
            json::object rest = *o;  // następna próba nie powtarza zrobionych kroków
            rest["ready"] = json::array(before.ready.begin(), before.ready.end());
            Step st = *done;
            st.args_json = json::serialize(rest);
            if (auto saved_state = put(package_id, st); !saved_state) {
                return saved_state;
            }
            return r;
        }
        std::vector<Step> waiting;  // za zgodą Windows: wykona je `finalize`
        if (!hklm.empty()) {
            waiting.push_back(hklm_row(++idx, hklm));
        }
        if (!hklm_del.empty()) {
            waiting.push_back(hklm_del_row(++idx, hklm_del));
        }
        for (const AdminOp& op : admins) {
            if (!before.known.contains(signature(op))) {
                waiting.push_back(admin_row(++idx, op));
            }
        }
        for (Step& st : sdbs) {
            st.idx = ++idx;
            waiting.push_back(std::move(st));
        }
        for (const Step& st : waiting) {
            if (auto r = put(package_id, st); !r) {
                return r;
            }
        }
    }
    Step st = *done;
    st.args_json = "{}";
    return put(package_id, st);
}

GogFinalizer::Step GogFinalizer::hklm_row(std::int64_t idx, const std::vector<RegValue>& values) const {
    return {idx,  "hklm",   values_json(values), hklm_undo_json(missing_keys(values), previous_hklm(values)),
            true, "pending"};
}

GogFinalizer::Step GogFinalizer::hklm_del_row(std::int64_t idx, const std::vector<RegValue>& values) const {
    std::vector<RegValue> prev;
    for (const RegValue& v : values) {
        if (auto was = registry_->read(v)) {
            prev.push_back(std::move(*was));
        }
    }
    return {idx,
            "hklm_del",
            values_json(values),
            json::serialize(json::object{{"prev", json::parse(values_json(prev))}}),
            true,
            "pending"};
}

GogFinalizer::Step GogFinalizer::admin_row(std::int64_t idx, const AdminOp& op) {
    Step st{idx, "admin", admin_op_json(op), "{}", true, "pending"};
    if (const auto u = undo_of(op)) {
        st.undo_json = admin_op_json(*u);
    }
    return st;
}

ClientResult<void> GogFinalizer::finalize_into(const std::string& package_id, const GogInstallInfo& info,
                                               FinalizeResult& res) {
    auto prev = steps(package_id);
    if (!prev) {
        return std::unexpected(std::move(prev.error()));
    }
    if (std::ranges::any_of(*prev, [](const Step& s) { return s.kind == "done"; })) {
        if (auto r = catch_up(package_id, info, res); !r) {
            return r;
        }
        prev = steps(package_id);
        if (!prev) {
            return std::unexpected(std::move(prev.error()));
        }
        // Jak przy instalacji: kroki administratora przed bazami zgodności (5c-43).
        std::ranges::stable_partition(*prev, [](const Step& s) { return s.kind != "sdb"; });
        for (Step st : *prev) {
            if (st.kind == "sdb" && st.state == "pending") {
                if (auto r = sdb_step(package_id, st, res); !r) {
                    return r;
                }
                continue;
            }
            if (st.kind == "admin" && st.state == "pending") {
                if (auto r = admin_step(package_id, st, res); !r) {
                    return r;
                }
                continue;
            }
            if ((st.kind != "hklm" && st.kind != "hklm_del") || st.state != "pending") {
                continue;
            }
            boost::system::error_code ec;
            const json::value parsed = json::parse(st.args_json, ec);
            if (ec || !parsed.is_array()) {
                res.log.emplace_back("HKLM: uszkodzony wpis kroku w bazie");
                continue;
            }
            std::vector<RegValue> values;
            for (const auto& j : parsed.as_array()) {
                if (auto v = reg_of(j)) {
                    values.push_back(std::move(*v));
                }
            }
            if (st.kind == "hklm_del") {
                auto ok = import_hklm(values, true, {}, res.log);
                if (!ok) {
                    return std::unexpected(std::move(ok.error()));
                }
                res.hklm_pending = res.hklm_pending || !*ok;
                if (*ok) {
                    st.state = "done";
                    if (auto r = put(package_id, st); !r) {
                        return std::unexpected(std::move(r.error()));
                    }
                }
                continue;
            }
            if (st.undo_json == "{}") {  // zapis sprzed 8-106
                st.undo_json = hklm_undo_json(missing_keys(values), previous_hklm(values));
                if (auto r = put(package_id, st); !r) {
                    return std::unexpected(std::move(r.error()));
                }
            }
            auto ok = import_hklm(values, false, {}, res.log);
            if (!ok) {
                return std::unexpected(std::move(ok.error()));
            }
            res.hklm_pending = res.hklm_pending || !*ok;
            if (*ok) {
                st.state = "done";
                if (auto r = put(package_id, st); !r) {
                    return std::unexpected(std::move(r.error()));
                }
            }
        }
        write_log(package_id, res.log);
        return {};
    }
    if (std::ranges::any_of(*prev, [](const Step& s) { return s.kind != "requires"; })) {
        res.log.emplace_back("przerwana wcześniejsza finalizacja: cofam jej kroki");
        auto undone = undo(package_id, info.app);
        if (!undone) {
            return std::unexpected(std::move(undone.error()));
        }
    }

    std::vector<AdminOp> admins;
    auto plan = make_plan(info, admins, res.log);
    if (!plan) {
        return std::unexpected(std::move(plan.error()));
    }
    std::vector<RegValue> hklm;
    std::vector<RegValue> hklm_del;
    std::vector<Step> sdbs;
    std::int64_t idx = 0;
    if (auto r = run_files(package_id, info, *plan, idx, nullptr, hklm, hklm_del, sdbs, res); !r) {
        return r;
    }

    // Wartości instalatora GOG; ta, którą ustawia sam skrypt, ma pierwszeństwo.
    GogInstallInfo gi = info;
    if (gi.install_date.empty()) {
        gi.install_date = now_text();
    }
    for (RegValue& v : gog_install_values(gi)) {
        const bool own = std::ranges::any_of(hklm, [&](const RegValue& s) {
            return lower(s.subkey) == lower(v.subkey) && lower(s.name) == lower(v.name);
        });
        if (!own) {
            hklm.push_back(std::move(v));
        }
    }
    // Poprzednie wartości w bazie przed zmianą rejestru: po awarii odczyt dałby już wartości gry.
    Step hk = hklm_row(kHklmIdx, hklm);
    if (auto r = put(package_id, hk); !r) {
        return std::unexpected(std::move(r.error()));
    }
    auto imported = import_hklm(hklm, false, {}, res.log);
    if (!imported) {
        return std::unexpected(std::move(imported.error()));
    }
    res.hklm_pending = !*imported;
    if (*imported) {
        hk.state = "done";
        if (auto r = put(package_id, hk); !r) {
            return std::unexpected(std::move(r.error()));
        }
        res.log.push_back("HKLM: " + std::to_string(hklm.size()) + " wartości");
    }
    if (!hklm_del.empty()) {
        Step hd = hklm_del_row(kHklmDelIdx, hklm_del);
        if (auto r = put(package_id, hd); !r) {
            return std::unexpected(std::move(r.error()));
        }
        auto removed = import_hklm(hklm_del, true, {}, res.log);
        if (!removed) {
            return std::unexpected(std::move(removed.error()));
        }
        res.hklm_pending = res.hklm_pending || !*removed;
        if (*removed) {
            hd.state = "done";
            if (auto r = put(package_id, hd); !r) {
                return std::unexpected(std::move(r.error()));
            }
            res.log.push_back("delRegistry HKLM: " + std::to_string(hklm_del.size()) + " wartości");
        }
    }
    // 5c-43: kroki administratora (w tym `removesdb.cmd`) przed `installSDB`, żeby nie usunęły nowej bazy.
    for (std::size_t i = 0; i < admins.size(); ++i) {
        Step st = admin_row(kAdminIdx + static_cast<std::int64_t>(i), admins[i]);
        if (auto r = admin_step(package_id, st, res); !r) {
            return r;
        }
    }
    for (Step& st : sdbs) {
        if (auto r = sdb_step(package_id, st, res); !r) {
            return r;
        }
    }
    if (auto r = put(package_id, {kDoneIdx, "done", "{}", "{}", false, "done"}); !r) {
        return std::unexpected(std::move(r.error()));
    }
    write_log(package_id, res.log);
    return {};
}

ClientResult<std::vector<std::string>> GogFinalizer::undo(const std::string& package_id,
                                                          const fs::path& app) {
    auto all = steps(package_id);
    if (!all) {
        return std::unexpected(std::move(all.error()));
    }
    ScriptFolders f = folders_(app);
    f.app = app;
    std::vector<std::string> log;
    std::vector<std::string> requires_;
    std::error_code ec;
    for (auto it = all->rbegin(); it != all->rend(); ++it) {
        const Step& st = *it;
        boost::system::error_code jec;
        const json::value args = json::parse(st.args_json, jec);
        const json::value undo = json::parse(st.undo_json, jec);
        if (st.kind == "requires") {
            if (args.is_object() && args.as_object().contains("package") &&
                args.as_object().at("package").is_string()) {
                requires_.emplace_back(args.as_object().at("package").as_string());
            }
        } else if (st.kind == "hkcu") {
            const auto set = reg_of(args);
            const json::value* prev = undo.is_object() ? undo.as_object().if_contains("prev") : nullptr;
            const auto before = prev != nullptr ? reg_of(*prev) : std::nullopt;
            if (set && !(before ? registry_->write_user(*before) : registry_->remove_user(*set))) {
                log.push_back("HKCU: nie przywrócono " + set->subkey + "\\" + set->name);
            }
            const json::value* nk = undo.is_object() ? undo.as_object().if_contains("new_key") : nullptr;
            // Kroki cofane od końca: ten, który utworzył klucz, jest ostatnim krokiem tego klucza.
            if (set && nk != nullptr && nk->is_bool() && nk->as_bool() && allowed_subkey(set->subkey) &&
                !registry_->remove_user_key(set->subkey)) {
                log.push_back("HKCU: nie skasowano klucza " + set->subkey);
            }
        } else if (st.kind == "hkcu_del") {
            const json::value* prev = undo.is_object() ? undo.as_object().if_contains("prev") : nullptr;
            const auto before = prev != nullptr ? reg_of(*prev) : std::nullopt;
            if (before && before->hive == RegHive::hkcu && allowed_subkey(before->subkey) &&
                !registry_->write_user(*before)) {
                log.push_back("HKCU: nie przywrócono " + before->subkey + "\\" + before->name);
            }
        } else if (st.kind == "hklm_del" && st.state == "done") {
            std::vector<RegValue> back;
            const json::value* prev = undo.is_object() ? undo.as_object().if_contains("prev") : nullptr;
            if (prev != nullptr && prev->is_array()) {
                for (const auto& j : prev->as_array()) {
                    if (auto v = reg_of(j); v && v->hive == RegHive::hklm && check_reg_value(*v)) {
                        back.push_back(std::move(*v));
                    }
                }
            }
            if (!back.empty()) {
                auto restored = import_hklm(back, false, {}, log);
                if (!restored || !*restored) {
                    log.emplace_back("HKLM: usunięte wartości nie wróciły");
                }
            }
        } else if (st.kind == "admin" && st.state == "done") {
            if (const auto u = admin_op_from(st.undo_json)) {
                if (run_op(*u, log) != std::optional<bool>(true)) {
                    log.emplace_back("krok administratora nie cofnięty: " + st.undo_json);
                }
            }
        } else if (st.kind == "sdb" && st.state == "done") {
            const json::value* file = args.is_object() ? args.as_object().if_contains("file") : nullptr;
            const json::value* guid = args.is_object() ? args.as_object().if_contains("guid") : nullptr;
            if (file == nullptr || !file->is_string() || guid == nullptr || !guid->is_string()) {
                log.emplace_back("baza zgodności: zły wpis kroku, została w systemie");
            } else if (auto r = sdb(common::path_of(std::string(file->as_string())),
                                    std::string(guid->as_string()), true, log);
                       !r || *r != std::optional<bool>(true)) {
                log.emplace_back("baza zgodności " + std::string(guid->as_string()) + " została w systemie");
            }
        } else if (st.kind == "hklm") {
            if (st.state != "done" && st.undo_json == "{}") {
                continue;  // wiersz sprzed 8-106 bez stanu rejestru: nie wiadomo, czyje są wartości
            }
            std::vector<RegValue> values;
            if (args.is_array()) {
                for (const auto& j : args.as_array()) {
                    if (auto v = reg_of(j)) {
                        values.push_back(std::move(*v));
                    }
                }
            }
            // Bez „done”: odmowa zgody (w rejestrze nie ma tych wartości) albo awaria zaraz po zapisie.
            if (st.state != "done" && std::ranges::none_of(values, [&](const RegValue& v) {
                    const auto now = registry_->read(v);
                    return now && now->type == v.type && now->data == v.data;
                })) {
                continue;
            }
            std::vector<RegValue> drop;
            const json::value* nk = undo.is_object() ? undo.as_object().if_contains("new_keys") : nullptr;
            if (nk != nullptr && nk->is_array()) {
                for (const auto& j : nk->as_array()) {
                    auto k = reg_of(j);
                    // Tylko klucz jednej z wartości kroku, po allowliście (baza lokalna nie wskaże innego).
                    if (k && k->hive == RegHive::hklm && allowed_subkey(k->subkey) &&
                        std::ranges::any_of(values,
                                            [&](const RegValue& v) { return v.subkey == k->subkey; })) {
                        drop.push_back(std::move(*k));
                    }
                }
            }
            std::vector<RegValue> prev;
            const json::value* pv = undo.is_object() ? undo.as_object().if_contains("prev") : nullptr;
            if (pv != nullptr && pv->is_array()) {
                for (const auto& j : pv->as_array()) {
                    auto v = reg_of(j);
                    if (v && v->hive == RegHive::hklm && check_reg_value(*v)) {
                        prev.push_back(std::move(*v));
                    }
                }
            }
            std::vector<RegValue> to_remove;
            for (const RegValue& v : values) {
                const bool has_prev = std::ranges::any_of(prev, [&](const RegValue& p) {
                    return lower(v.subkey) == lower(p.subkey) && lower(v.name) == lower(p.name) &&
                           v.wow64 == p.wow64;
                });
                if (!has_prev) {
                    to_remove.push_back(v);
                }
            }
            if (!to_remove.empty() || !drop.empty()) {
                auto removed = import_hklm(to_remove, true, drop, log);
                if (!removed || !*removed) {
                    log.emplace_back("HKLM: wpisy gry zostały w rejestrze");
                }
            }
            if (!prev.empty()) {
                auto restored = import_hklm(prev, false, {}, log);
                if (!restored || !*restored) {
                    log.emplace_back("HKLM: poprzednie wartości nie zostały przywrócone");
                }
            }
        } else if (undo.is_object() && undo.as_object().contains("created") &&
                   undo.as_object().at("created").is_array()) {
            for (const auto& t : undo.as_object().at("created").as_array()) {
                if (!t.is_string()) {
                    continue;
                }
                const auto p = path_of_token(t.as_string(), f);
                if (p && reparse_free(*p, f)) {
                    fs::remove(*p, ec);  // folder: tylko pusty
                }
            }
        }
    }
    if (auto r = drop(package_id); !r) {
        return std::unexpected(std::move(r.error()));
    }
    write_log(package_id, log);
    return requires_;
}

}  // namespace es::cli::app
