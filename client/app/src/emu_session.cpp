#include "es/cli/app/emu_session.hpp"

#include "es/common/path.hpp"

#include <boost/json.hpp>
#include <windows.h>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace json = boost::json;

constexpr const char* kStart = "retroarch_start.cfg";
constexpr const char* kSession = "retroarch_session.cfg";
constexpr const char* kAppend = "retroarch_append.cfg";  // `prepare_emu_launch`

fs::path journal_of(const fs::path& root) {
    return root / "data" / "sessions" / "emulator.json";
}

// Ustawienia jednej gry, nie gracza: konto osiągnięć, kolejność padów, wybrany numer stanu.
bool session_only(std::string_view key) {
    return key == "config_save_on_exit" || key == "state_slot" || key.starts_with("cheevos_") ||
           (key.starts_with("input_player") && key.ends_with("_joypad_index"));
}

constexpr const char* kGuard = ".przed-gra";
constexpr const char* kAuto = ".autozapis";

// Numer stanu `<gra>.state<N>` (bez numeru = 0) i część przed numerem; autozapis i miniatury nie mają numeru.
std::optional<std::pair<std::string, unsigned>> numbered_state(const std::string& name) {
    constexpr std::string_view kMark = ".state";
    const std::size_t at = name.rfind(kMark);
    if (at == std::string::npos) {
        return std::nullopt;
    }
    const std::string digits = name.substr(at + kMark.size());
    unsigned number = 0;
    const auto [end, bad] = std::from_chars(digits.data(), digits.data() + digits.size(), number);
    if (!digits.empty() && (bad != std::errc{} || end != digits.data() + digits.size())) {
        return std::nullopt;
    }
    return std::pair(name.substr(0, at + kMark.size()), number);
}

std::vector<std::string> numbered_states(const fs::path& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::string name = common::utf8_of(it->path().filename());
        if (it->is_regular_file(ec) && numbered_state(name)) {
            out.push_back(std::move(name));
        }
    }
    std::ranges::sort(out);
    return out;
}

// Ten sam czas zmiany i rozmiar; nieczytelny plik = zmieniony (wtedy zostają oba).
bool same_file_stamp(const fs::path& a, const fs::path& b) {
    WIN32_FILE_ATTRIBUTE_DATA x{};
    WIN32_FILE_ATTRIBUTE_DATA y{};
    return GetFileAttributesExW(a.c_str(), GetFileExInfoStandard, &x) != 0 &&
           GetFileAttributesExW(b.c_str(), GetFileExInfoStandard, &y) != 0 &&
           CompareFileTime(&x.ftLastWriteTime, &y.ftLastWriteTime) == 0 && x.nFileSizeLow == y.nFileSizeLow &&
           x.nFileSizeHigh == y.nFileSizeHigh;
}

fs::path thumbnail(fs::path state) {
    state += ".png";
    return state;
}

}  // namespace

void discard_retroarch_session(const fs::path& work_dir) {
    std::error_code ec;
    for (const char* name : {kStart, kSession, kAppend}) {
        fs::remove(work_dir / name, ec);
    }
}

std::expected<void, std::string> guard_states(const fs::path& state_dir) {
    if (auto r = release_states(state_dir); !r) {
        return r;
    }
    const fs::path kept = state_dir / kGuard;
    std::error_code ec;
    for (const std::string& name : numbered_states(state_dir)) {
        fs::create_directories(kept, ec);
        // Miniatura przed stanem, stan przez zmianę nazwy: po awarii w połowie kopia jest cała albo jej nie
        // ma.
        const fs::path from = state_dir / common::path_of(name);
        const fs::path to = kept / common::path_of(name);
        fs::copy_file(thumbnail(from), thumbnail(to), fs::copy_options::overwrite_existing, ec);
        fs::path part = to;
        part += ".part";
        fs::copy_file(from, part, fs::copy_options::overwrite_existing, ec);
        if (!ec) {
            fs::rename(part, to, ec);
        }
        if (ec) {
            return std::unexpected("kopia szybkich zapisów: " + ec.message());
        }
    }
    return {};
}

std::expected<void, std::string> release_states(const fs::path& state_dir) {
    const fs::path kept = state_dir / kGuard;
    std::error_code ec;
    if (!fs::exists(kept, ec)) {
        return {};
    }
    const auto failed = [&] { return std::unexpected("przywracanie szybkich zapisów: " + ec.message()); };
    for (const std::string& name : numbered_states(kept)) {
        const fs::path now = state_dir / common::path_of(name);
        const fs::path old = kept / common::path_of(name);
        if (!fs::exists(now, ec)) {
            continue;  // usunięty przez gracza w czasie gry
        }
        // Kopia ma czas zmiany oryginału, więc nowy czas albo rozmiar = zapis w czasie gry.
        if (same_file_stamp(now, old)) {
            continue;
        }
        const std::string prefix = numbered_state(name).value_or(std::pair<std::string, unsigned>{}).first;
        unsigned next = 0;
        for (const std::string& other : numbered_states(state_dir)) {
            if (const auto n = numbered_state(other); n && n->first == prefix) {
                next = std::max(next, n->second);
            }
        }
        const fs::path moved = state_dir / common::path_of(prefix + std::to_string(next + 1));
        fs::rename(now, moved, ec);
        if (ec) {
            return failed();
        }
        std::error_code picture;  // miniatura jest dodatkiem, jej brak nie jest błędem
        fs::rename(thumbnail(now), thumbnail(moved), picture);
        fs::rename(thumbnail(old), thumbnail(now), picture);
        fs::rename(old, now, ec);
        if (ec) {
            return failed();
        }
    }
    fs::remove_all(kept, ec);
    if (ec) {
        return failed();
    }
    return {};
}

std::expected<void, std::string> begin_chosen_state(const fs::path& state_dir, const std::string& name) {
    if (auto r = end_chosen_state(state_dir); !r) {
        return r;
    }
    const auto state = numbered_state(name);
    if (!state) {
        return name.ends_with(".state.auto") ? std::expected<void, std::string>{}
                                             : std::unexpected("tego zapisu nie da się wczytać przy starcie");
    }
    const std::string auto_name = state->first + ".auto";
    const fs::path live = state_dir / common::path_of(auto_name);
    const fs::path kept = state_dir / kAuto;
    std::error_code ec;
    fs::create_directories(kept, ec);
    if (!ec && fs::exists(live, ec)) {
        fs::rename(live, kept / common::path_of(auto_name), ec);
        std::error_code picture;
        fs::rename(thumbnail(live), thumbnail(kept / common::path_of(auto_name)), picture);
    }
    // Kopia do porównania po grze: ten sam czas i rozmiar = gra nie zapisała własnego autozapisu.
    const fs::path mark = kept / common::path_of(auto_name + ".wczytany");
    if (!ec) {
        fs::copy_file(state_dir / common::path_of(name), mark, ec);
    }
    if (!ec) {
        fs::copy_file(mark, live, ec);
    }
    if (ec) {
        const std::string why = ec.message();
        [[maybe_unused]] const auto undone = end_chosen_state(state_dir);
        return std::unexpected("wczytanie zapisu: " + why);
    }
    return {};
}

std::expected<void, std::string> end_chosen_state(const fs::path& state_dir) {
    const fs::path kept = state_dir / kAuto;
    std::error_code ec;
    if (!fs::exists(kept, ec)) {
        return {};
    }
    constexpr std::string_view kMark = ".wczytany";
    std::vector<std::string> names;
    for (fs::directory_iterator it(kept, ec), end; !ec && it != end; it.increment(ec)) {
        std::string name = common::utf8_of(it->path().filename());
        if (name.ends_with(kMark)) {
            name.resize(name.size() - kMark.size());
        }
        if (!name.ends_with(".png") && !std::ranges::contains(names, name)) {
            names.push_back(std::move(name));
        }
    }
    for (const std::string& name : names) {
        const fs::path live = state_dir / common::path_of(name);
        const fs::path old = kept / common::path_of(name);
        if (fs::exists(live, ec) &&
            !same_file_stamp(live, kept / common::path_of(name + std::string(kMark)))) {
            continue;  // autozapis z tej gry jest nowszy niż poprzedni
        }
        fs::remove(live, ec);
        if (!ec && fs::exists(old, ec)) {
            fs::rename(old, live, ec);
            std::error_code picture;
            fs::rename(thumbnail(old), thumbnail(live), picture);
        }
        if (ec) {
            return std::unexpected("przywracanie autozapisu: " + ec.message());
        }
    }
    fs::remove_all(kept, ec);
    return ec ? std::unexpected("przywracanie autozapisu: " + ec.message())
              : std::expected<void, std::string>{};
}

std::expected<void, std::string> begin_emu_session(const fs::path& root,
                                                   const std::map<fs::path, IniValues>& files) {
    if (auto r = end_emu_session(root); !r) {
        return r;
    }
    json::array entries;
    for (const auto& [ini, values] : files) {
        const auto old = read_ini_values(ini, values);
        if (!old) {
            return std::unexpected(old.error());
        }
        json::object keys;
        for (const auto& [k, v] : *old) {
            keys[k] = v ? json::value(*v) : json::value(nullptr);
        }
        std::string rel = common::utf8_of(ini.lexically_relative(root));
        std::ranges::replace(rel, '\\', '/');
        entries.push_back(json::object{{"ini", rel}, {"old", std::move(keys)}});
    }
    const fs::path journal = journal_of(root);
    std::error_code ec;
    fs::create_directories(journal.parent_path(), ec);
    {
        std::ofstream out(journal, std::ios::binary | std::ios::trunc);
        out << json::serialize(entries);
        out.flush();
        if (!out) {
            return std::unexpected("dziennik ustawień emulatora: zapis");
        }
    }
    for (const auto& [ini, values] : files) {
        if (auto r = write_ini_values(ini, values); !r) {
            return r;  // dziennik cofnie pliki już zmienione
        }
    }
    return {};
}

std::expected<void, std::string> end_emu_session(const fs::path& root) {
    const fs::path journal = journal_of(root);
    std::string text;
    {
        std::ifstream in(journal, std::ios::binary);
        if (!in) {
            return {};
        }
        text.assign(std::istreambuf_iterator<char>(in), {});
    }
    std::error_code ec;
    boost::system::error_code bad;
    const json::value doc = json::parse(text, bad);
    // Urwany dziennik = awaria przed zmianą ustawień: nie ma czego cofać.
    const json::array none;
    const auto* entries = bad ? nullptr : doc.if_array();
    json::array left;  // plik zajęty nie zatrzymuje pozostałych; zostaje w dzienniku do następnej próby
    std::string error;
    for (const json::value& entry : entries != nullptr ? *entries : none) {
        const auto* o = entry.if_object();
        const auto* ini = o != nullptr ? o->if_contains("ini") : nullptr;
        const auto* old = o != nullptr ? o->if_contains("old") : nullptr;
        if (ini == nullptr || !ini->is_string() || old == nullptr || !old->is_object()) {
            continue;
        }
        IniValues values;
        for (const auto& [k, v] : old->get_object()) {
            values[std::string(k)] =
                v.is_string() ? std::optional(std::string(v.get_string())) : std::nullopt;
        }
        const auto file = common::safe_join(root, std::string_view(ini->get_string()));
        const auto done = file ? write_ini_values(*file, values)
                               : std::unexpected<std::string>("ścieżka spoza katalogu klienta");
        if (!done) {
            error = "dziennik ustawień emulatora: " + done.error();
            left.push_back(entry);
        }
    }
    if (!left.empty()) {
        if (left.size() != entries->size()) {
            std::ofstream(journal, std::ios::binary | std::ios::trunc) << json::serialize(left);
        }
        return std::unexpected(error);
    }
    fs::remove(journal, ec);
    if (ec) {
        return std::unexpected("dziennik ustawień emulatora: " + ec.message());
    }
    return {};
}

std::expected<fs::path, std::string> begin_retroarch_session(const fs::path& emu_dir,
                                                             const fs::path& work_dir) {
    const fs::path main = emu_dir / "retroarch.cfg";
    std::error_code ec;
    fs::create_directories(work_dir, ec);
    fs::create_directories(emu_dir, ec);
    if (!fs::exists(main, ec)) {
        std::ofstream(main, std::ios::binary);  // pierwszy start: RetroArch uzupełni domyślne
    }
    for (const char* name : {kStart, kSession}) {
        fs::copy_file(main, work_dir / name, fs::copy_options::overwrite_existing, ec);
        if (ec) {
            return std::unexpected("kopia ustawień RetroArcha: " + ec.message());
        }
    }
    // Ścieżki liczone od pliku ustawień muszą wskazywać folder RetroArcha, nie kopię.
    const auto quoted = [](const fs::path& p) { return '"' + common::utf8_of(p) + '"'; };
    if (auto r = write_ini_values(work_dir / kSession,
                                  {{"rgui_config_directory", quoted(emu_dir / "config")},
                                   {"core_options_path", quoted(emu_dir / "retroarch-core-options.cfg")},
                                   {"config_save_on_exit", "\"true\""}});
        !r) {
        return std::unexpected(r.error());
    }
    return work_dir / kSession;
}

std::expected<void, std::string> end_retroarch_session(const fs::path& emu_dir, const fs::path& work_dir,
                                                       const fs::path& append_cfg) {
    const auto before = read_flat_config(work_dir / kStart);
    const auto after = read_flat_config(work_dir / kSession);
    const auto appended = read_flat_config(append_cfg);
    IniValues changed;
    for (const auto& [k, v] : after) {
        const auto old = before.find(k);
        if (!appended.contains(k) && !session_only(k) && k != "rgui_config_directory" &&
            k != "core_options_path" && (old == before.end() || old->second != v)) {
            changed[k] = v;
        }
    }
    return changed.empty() ? std::expected<void, std::string>{}
                           : write_ini_values(emu_dir / "retroarch.cfg", changed);
}

}  // namespace es::cli::app
