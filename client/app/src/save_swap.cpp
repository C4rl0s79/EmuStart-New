#include "es/cli/app/save_swap.hpp"

#include "save_files.hpp"

#include "es/cli/app/save_sync.hpp"
#include "es/common/path.hpp"

#include <boost/json.hpp>
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <vector>

namespace es::cli::app {

namespace fs = std::filesystem;
namespace json = boost::json;

namespace detail {

namespace {

bool on_disk(const fs::path& unit) {
    std::error_code ec;
    if (!fs::is_directory(unit, ec)) {
        return !ec && flush_file(unit);
    }
    for (fs::recursive_directory_iterator it(unit, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec) && !flush_file(it->path())) {
            return false;
        }
    }
    return !ec;
}

}  // namespace

bool matches(std::string_view name, std::string_view pattern) {
    const auto same = [](char a, char b) {
        const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
        return low(a) == low(b);
    };
    std::size_t n = 0;
    std::size_t p = 0;
    std::size_t star = std::string_view::npos;
    std::size_t back = 0;
    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            back = n;
        } else if (p < pattern.size() && (pattern[p] == '?' || same(pattern[p], name[n]))) {
            ++p;
            ++n;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            n = ++back;
        } else {
            return false;
        }
    }
    return pattern.find_first_not_of('*', p) == std::string_view::npos;
}

bool linked(const fs::path& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

std::expected<std::string, std::string> print_of(const fs::path& unit) {
    std::map<std::string, std::string> files;
    const auto add = [&](const fs::path& file) {
        WIN32_FILE_ATTRIBUTE_DATA a{};
        if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &a) == 0) {
            return false;
        }
        const auto join = [](DWORD high, DWORD low) {
            return (static_cast<std::uint64_t>(high) << 32U) | low;
        };
        files[common::utf8_of(file.lexically_relative(unit))] =
            std::to_string(join(a.nFileSizeHigh, a.nFileSizeLow)) + "," +
            std::to_string(join(a.ftLastWriteTime.dwHighDateTime, a.ftLastWriteTime.dwLowDateTime));
        return true;
    };
    std::error_code ec;
    bool ok = true;
    if (fs::is_directory(unit, ec)) {
        for (fs::recursive_directory_iterator it(unit, ec), end; ok && !ec && it != end; it.increment(ec)) {
            if (!it->is_directory(ec)) {
                ok = add(it->path());
            }
        }
    } else if (!ec) {
        ok = add(unit);
    }
    if (ec || !ok) {
        return std::unexpected("odczyt zapisów emulatora: " + common::utf8_of(unit.filename()));
    }
    std::string out;
    for (const auto& [name, stamp] : files) {
        out.append(name).append(":").append(stamp).append(";");
    }
    return out;
}

std::expected<void, std::string> remove_unit(const fs::path& unit) {
    std::error_code ec;
    fs::remove_all(unit, ec);
    if (ec) {
        return std::unexpected("usunięcie zapisu: " + common::utf8_of(unit.filename()) + ": " + ec.message());
    }
    return {};
}

std::expected<void, std::string> copy_unit(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::path part = to;
    part += ".tmp";
    fs::remove_all(part, ec);
    fs::create_directories(to.parent_path(), ec);
    if (!ec) {
        fs::copy(from, part, fs::copy_options::recursive | fs::copy_options::skip_symlinks, ec);
    }
    // Oryginał zaraz zniknie, więc kopia musi być na dysku, a nie w pamięci Windows (zanik prądu).
    if (!ec && !on_disk(part)) {
        ec = std::make_error_code(std::errc::io_error);
    }
    if (!ec) {
        fs::remove_all(to, ec);
    }
    if (!ec) {
        fs::rename(part, to, ec);
    }
    if (ec) {
        std::error_code ignored;
        fs::remove_all(part, ignored);  // pełny dysk: połówka nie może zabierać miejsca grze
        return std::unexpected("kopia zapisu: " + common::utf8_of(to.filename()) + ": " + ec.message());
    }
    return {};
}

}  // namespace detail

using detail::copy_unit;
using detail::linked;
using detail::matches;
using detail::print_of;
using detail::remove_unit;

namespace {

// Jednostka zapisu: plik albo folder pasujący do `pattern` pod `base`; `*` w nazwie = dowolny ciąg znaków.
struct Rule {
    std::string_view family;
    std::string_view base;     // względem folderu emulatora
    std::string_view pattern;  // części rozdzielone `/`
    std::string_view into;     // podfolder paczki gry
};

constexpr std::array<Rule, 11> kRules{{
    {"ppsspp", "memstick/PSP/SAVEDATA", "*", "SAVEDATA"},
    {"ppsspp", "memstick/PSP/PPSSPP_STATE", "*.*", "states"},
    {"dolphin", "User/GC", "*/Card */*.gci", "GC"},
    {"dolphin", "User/Wii/title/00010000", "*", "Wii"},
    {"dolphin", "User/StateSaves", "*.s*", "states"},
    {"flycast", "data", "*_vmu_save_*.bin", "VMU"},  // bez przedrostka: karta wspólna dla gier, zostaje
    {"flycast", "data", "*.state", "states"},
    {"rpcs3", "dev_hdd0/home/00000001/savedata", "*", "savedata"},
    {"vita3k", "portable/fs/ux0/user/00/savedata", "*", "savedata"},
    {"xenia", "content", "*/*/00000001/*", "content"},
    {"xenia", "content", "*/*/Headers/00000001/*", "Headers"},
}};

fs::path long_path(std::string_view rel) {
    return common::path_of(std::string(rel));
}

// Pusty folder po usuniętych plikach nie jest zapisem.
bool holds_file(const fs::path& unit) {
    std::error_code ec;
    if (!fs::is_directory(unit, ec)) {
        return true;
    }
    for (fs::recursive_directory_iterator it(unit, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_directory(ec)) {
            return true;
        }
    }
    return static_cast<bool>(ec);  // nieczytelny: niech zgłosi to odczyt, a nie zniknie po cichu
}

using Units = std::vector<std::string>;  // ścieżki względne, `/`

std::expected<void, std::string> find_units(const fs::path& dir, const std::string& rel,
                                            std::string_view pattern, Units& out) {
    std::error_code ec;
    if (!fs::exists(dir, ec) && !ec) {
        return {};
    }
    const std::size_t slash = pattern.find('/');
    const std::string_view part = pattern.substr(0, slash);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = common::utf8_of(it->path().filename());
        if (!matches(name, part) || linked(it->path()) || name.ends_with(".tmp")) {
            continue;
        }
        if (slash == std::string_view::npos) {
            if (holds_file(it->path())) {
                out.push_back(rel + name);
            }
        } else if (it->is_directory(ec)) {
            if (auto r = find_units(it->path(), rel + name + "/", pattern.substr(slash + 1), out); !r) {
                return r;
            }
        }
    }
    if (ec) {
        return std::unexpected("odczyt zapisów emulatora: " + ec.message());
    }
    return {};
}

std::expected<Units, std::string> units(const fs::path& dir, std::string_view pattern) {
    Units out;
    if (auto r = find_units(dir, "", pattern, out); !r) {
        return std::unexpected(r.error());
    }
    return out;
}

struct Journal {
    std::string family;
    std::string emulator;
    std::string saves;
    std::string phase;              // copy: wstawianie; play: gra; clean: zapisy zabrane, zostało sprzątanie
    std::vector<json::object> all;  // na regułę: {"mine": {jednostka: odcisk}, "other": {…}}
};

fs::path journal_of(const fs::path& root) {
    return root / "data" / "sessions" / "zapisy.json";
}

std::expected<void, std::string> write(const fs::path& root, const Journal& j) {
    std::error_code ec;
    fs::create_directories(journal_of(root).parent_path(), ec);
    json::array all;
    for (const auto& o : j.all) {
        all.push_back(o);
    }
    // Dziennik na dysku, zanim ruszą się pliki: bez niego po zaniku prądu zapisy zostałyby u następnego
    // gracza.
    fs::path part = journal_of(root);
    part += ".tmp";
    std::ofstream file(part, std::ios::binary | std::ios::trunc);
    file << json::serialize(json::object{{"family", j.family},
                                         {"emulator", j.emulator},
                                         {"saves", j.saves},
                                         {"phase", j.phase},
                                         {"units", std::move(all)}});
    file.close();
    if (ec || !file || !flush_file(part) ||
        MoveFileExW(part.c_str(), journal_of(root).c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
        return std::unexpected(std::string("dziennik zapisów gry"));
    }
    return {};
}

std::expected<std::optional<Journal>, std::string> read(const fs::path& root) {
    std::error_code ec;
    if (!fs::exists(journal_of(root), ec)) {
        return ec ? std::expected<std::optional<Journal>, std::string>(std::unexpected(ec.message()))
                  : std::nullopt;
    }
    std::ifstream in(journal_of(root), std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in && !in.eof()) {
        return std::unexpected(std::string("odczyt dziennika zapisów gry"));
    }
    in.close();  // uszkodzony dostaje niżej inną nazwę, a otwartego Windows nie zmieni
    try {
        const auto v = json::parse(text);
        const auto str = [&](const char* k) { return std::string(std::string_view(v.at(k).as_string())); };
        Journal j{str("family"), str("emulator"), str("saves"), str("phase"), {}};
        for (const auto& o : v.at("units").as_array()) {
            j.all.push_back(o.as_object());
        }
        return j;
    } catch (const std::exception&) {
        // Nie blokuje gier: zapisy przerwanej gry zostają w emulatorze, a dziennik obok do wglądu.
        fs::path bad = journal_of(root);
        bad += ".uszkodzony";
        fs::rename(journal_of(root), bad, ec);
        return ec ? std::expected<std::optional<Journal>, std::string>(
                        std::unexpected("uszkodzony dziennik zapisów gry: " + ec.message()))
                  : std::nullopt;
    }
}

std::vector<Rule> rules_of(std::string_view family) {
    std::vector<Rule> out;
    std::ranges::copy_if(kRules, std::back_inserter(out), [&](const Rule& r) { return r.family == family; });
    return out;
}

// shortcut: kopie nie są kasowane; limit dodać, gdy folder zacznie rosnąć.
fs::path aside(const fs::path& root, std::string_view family) {
    return root / "data" / "zapisy-emulatorow" / long_path(family) /
           std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count());
}

// Usuwa z emulatora zapisy tej gry: `mine` z dziennika i te, które gra dołożyła albo zmieniła.
std::expected<void, std::string> clean(const fs::path& root, const Journal& j) {
    const auto rules = rules_of(j.family);
    for (std::size_t i = 0; i < rules.size() && i < j.all.size(); ++i) {
        for (const auto& u : j.all[i].at("mine").as_object()) {
            if (auto r =
                    remove_unit(common::path_of(j.emulator) / long_path(rules[i].base) / long_path(u.key()));
                !r) {
                return r;
            }
        }
    }
    std::error_code ec;
    fs::remove(journal_of(root), ec);
    return ec ? std::expected<void, std::string>(std::unexpected("dziennik zapisów gry: " + ec.message()))
              : std::expected<void, std::string>{};
}

}  // namespace

// Zapisy podmienia jeden wątek naraz: gra, ekran zapisów i wysyłka po starcie trafiają tu niezależnie.
static std::recursive_mutex swap_mu;

bool has_shared_saves(std::string_view family) {
    return std::ranges::contains(kRules, family, &Rule::family);
}

std::expected<void, std::string> enter_saves(const fs::path& root, std::string_view family,
                                             const fs::path& emulator, const fs::path& saves) {
    const std::lock_guard lock(swap_mu);
    if (auto r = leave_saves(root); !r) {
        return r;
    }
    const auto rules = rules_of(family);
    if (rules.empty()) {
        return {};
    }
    Journal j{std::string(family), common::utf8_of(emulator), common::utf8_of(saves), "copy", {}};
    const fs::path old = aside(root, family);
    std::vector<Units> mine;
    for (const Rule& r : rules) {
        auto found = units(saves / long_path(r.into), r.pattern);
        if (!found) {
            return std::unexpected(found.error());
        }
        // Ta sama nazwa w emulatorze: zapis sprzed 6c-4 albo innego gracza.
        for (const std::string& u : *found) {
            const fs::path there = emulator / long_path(r.base) / long_path(u);
            std::error_code ec;
            if (fs::exists(there, ec)) {
                if (auto c = copy_unit(there, old / long_path(r.into) / long_path(u)); !c) {
                    return c;
                }
            }
        }
        json::object names;
        for (const std::string& u : *found) {
            names[u] = "";
        }
        j.all.push_back({{"mine", std::move(names)}, {"other", json::object{}}});
        mine.push_back(std::move(*found));
    }
    if (auto r = write(root, j); !r) {
        return r;
    }
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const fs::path base = emulator / long_path(rules[i].base);
        for (const std::string& u : mine[i]) {
            if (auto r = copy_unit(saves / long_path(rules[i].into) / long_path(u), base / long_path(u));
                !r) {
                return r;
            }
        }
        const auto now = units(base, rules[i].pattern);
        if (!now) {
            return std::unexpected(now.error());
        }
        for (const std::string& u : *now) {
            const auto print = print_of(base / long_path(u));
            if (!print) {
                return std::unexpected(print.error());
            }
            j.all[i].at(std::ranges::contains(mine[i], u) ? "mine" : "other").as_object()[u] = *print;
        }
    }
    j.phase = "play";
    return write(root, j);
}

std::expected<void, std::string> leave_saves(const fs::path& root) {
    const std::lock_guard lock(swap_mu);
    auto read_journal = read(root);
    if (!read_journal) {
        return std::unexpected(read_journal.error());
    }
    if (!*read_journal) {
        return {};
    }
    Journal& j = **read_journal;
    if (j.phase != "play") {  // wstawianie przerwane: paczka jest cała, w emulatorze mogą być połówki
        return clean(root, j);
    }
    const auto rules = rules_of(j.family);
    const fs::path saves = common::path_of(j.saves);
    const fs::path old = aside(root, j.family);
    for (std::size_t i = 0; i < rules.size() && i < j.all.size(); ++i) {
        const fs::path base = common::path_of(j.emulator) / long_path(rules[i].base);
        const fs::path into = saves / long_path(rules[i].into);
        std::error_code ec;
        const bool there = fs::exists(base, ec);
        if (ec) {
            return std::unexpected("odczyt zapisów emulatora: " + ec.message());
        }
        if (!there) {
            continue;  // folder zniknął w całości: to nie gracz usunął zapisy
        }
        auto now = units(base, rules[i].pattern);
        if (!now) {
            return std::unexpected(now.error());
        }
        auto& mine = j.all[i].at("mine").as_object();
        const auto& other = j.all[i].at("other").as_object();
        const std::set<std::string> left(now->begin(), now->end());
        for (const auto& u : mine) {  // usunięte w grze
            const std::string name(u.key());
            if (!left.contains(name) && fs::exists(into / long_path(name), ec)) {
                if (auto r =
                        copy_unit(into / long_path(name), old / long_path(rules[i].into) / long_path(name));
                    !r) {
                    return r;
                }
                if (auto r = remove_unit(into / long_path(name)); !r) {
                    return r;
                }
            }
        }
        for (const std::string& u : *now) {
            const auto print = print_of(base / long_path(u));
            if (!print) {
                return std::unexpected(print.error());
            }
            const auto* before = mine.if_contains(u);
            const auto* foreign = other.if_contains(u);
            const auto* known = before != nullptr ? before : foreign;
            if (known != nullptr && known->is_string() && known->get_string() == *print) {
                continue;
            }
            if (auto r = copy_unit(base / long_path(u), into / long_path(u)); !r) {
                return r;
            }
            mine[u] = "";
        }
    }
    // Od tej chwili ponowienie tylko sprząta: brak pliku w emulatorze nie znaczy już, że usunął go gracz.
    j.phase = "clean";
    if (auto r = write(root, j); !r) {
        return r;
    }
    return clean(root, j);
}

}  // namespace es::cli::app
