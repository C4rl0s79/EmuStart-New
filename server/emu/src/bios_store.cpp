#include "es/srv/emu/bios_store.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/release_source.hpp"
#include "es/srv/infra/settings_store.hpp"

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <system_error>
#include <utility>

namespace es::srv::emu {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kFolderKey = "emu.bios_dir";
constexpr std::string_view kPcsx2Dir = "pcsx2/bios";

// NXT `_BIOS_PART` i `_bios_rel`; pusty wynik = ścieżka odrzucona.
std::string safe_rel(std::string rel) {
    static const std::regex kSafe(
        R"(^[A-Za-z0-9][A-Za-z0-9._ ()+-]{0,79}(/[A-Za-z0-9][A-Za-z0-9._ ()+-]{0,79}){0,3}$)");
    std::ranges::replace(rel, '\\', '/');
    while (rel.starts_with('/')) {
        rel.erase(0, 1);
    }
    return std::regex_match(rel, kSafe) ? rel : std::string{};
}

std::string file_name(const std::string& rel) {
    return rel.substr(rel.rfind('/') + 1);
}

std::string_view trim(std::string_view s) {
    const std::size_t b = s.find_first_not_of(" \t\r");
    return b == std::string_view::npos ? std::string_view{}
                                       : s.substr(b, s.find_last_not_of(" \t\r") - b + 1);
}

struct Probe {
    std::optional<std::uint64_t> size;
    std::optional<crypto::Md5Digest> md5;
};

std::string lower_name(fs::path p) {
    std::string s = common::utf8_of(p.make_preferred());
    std::ranges::transform(s, s.begin(), [](char ch) {
        return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
    });
    return s;
}

// Pliki folderu BIOS-ów do 4 poziomów (jak `safe_rel`), posortowane.
std::vector<fs::path> files_in(const fs::path& folder) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code entry;
        if (it->is_regular_file(entry)) {
            out.push_back(it->path());
        } else if (it.depth() >= 3) {
            it.disable_recursion_pending();
        }
    }
    std::ranges::sort(out);
    return out;
}

// BIOS PS2 po zawartości (jak PCSX2): 4–8 MiB i wpis `RESET` w ROMDIR w pierwszych 512 KiB.
bool is_ps2_bios(const fs::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
    if (size < (std::streamoff{4} << 20) || size > (std::streamoff{8} << 20)) {
        return false;
    }
    std::string head(std::size_t{512} << 10U, '\0');
    in.seekg(0);
    if (!in.read(head.data(), static_cast<std::streamsize>(head.size()))) {
        return false;
    }
    constexpr std::string_view kReset{"RESET\0", 6};
    for (std::size_t i = 0; i < head.size(); i += 16) {
        if (std::string_view(head).substr(i, kReset.size()) == kReset) {
            return true;
        }
    }
    return false;
}

// Pliki PS2 dla pakietu: cały `pcsx2/bios`, a gdy go nie ma — BIOS-y z dowolnego podfolderu i ich pliki
// towarzyszące (ta sama nazwa: `.nvm`, `.mec`, `.rom1`, `.erom`). `required` tylko przy samym BIOS-ie.
std::vector<BiosItem> ps2_files(const fs::path& folder, const std::vector<fs::path>& all) {
    std::vector<BiosItem> out;
    const auto add = [&](const fs::path& file, bool required) {
        const std::string rel = std::string(kPcsx2Dir) + "/" + common::utf8_of(file.filename());
        if (!safe_rel(rel).empty() &&
            std::ranges::none_of(out, [&](const BiosItem& x) { return x.file.path == rel; })) {
            BiosItem x;
            x.file = {rel, required, std::nullopt};
            x.source = file.lexically_relative(folder);
            out.push_back(std::move(x));
        }
    };
    const fs::path own = folder / kPcsx2Dir;
    for (const fs::path& f : all) {
        if (lower_name(f.parent_path()) == lower_name(own)) {
            add(f, true);
        }
    }
    if (!out.empty()) {
        return out;
    }
    for (const fs::path& bios : all) {
        if (!is_ps2_bios(bios)) {
            continue;
        }
        add(bios, true);
        for (const fs::path& f : all) {
            if (f != bios && f.parent_path() == bios.parent_path() &&
                lower_name(f.stem()) == lower_name(bios.stem())) {
                add(f, false);
            }
        }
    }
    return out;
}

Probe probe(const fs::path& file, bool want_md5) {
    std::error_code ec;
    Probe out;
    if (!fs::is_regular_file(file, ec)) {
        return out;
    }
    // Rozmiar przez strumień: `std::filesystem::file_size` daje fałszywy alarm clang-tidy w MSVC.
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
    if (size < 0 || static_cast<std::uint64_t>(size) > kBiosMaxFile) {
        return out;
    }
    out.size = static_cast<std::uint64_t>(size);
    if (want_md5) {
        std::string data(static_cast<std::size_t>(size), '\0');
        in.seekg(0);
        if (in.read(data.data(), size)) {
            out.md5 = crypto::md5(data);
        }
    }
    return out;
}

// Pliki `info/<rdzeń>_libretro.info` z bieżącego pakietu RetroArcha; pusta mapa = jeszcze go nie ma.
std::expected<std::map<std::string, manifest::File>, std::string> info_files(infra::ContentStore& store) {
    std::map<std::string, manifest::File> out;
    const auto sha = store.current_index("emu:retroarch:nightly");
    if (!sha) {
        return std::unexpected("baza: " + sha.error().message);
    }
    if (!*sha) {
        return out;
    }
    const auto index_bytes = store.read_index(**sha);
    const auto index =
        index_bytes ? manifest::parse_index(*index_bytes) : manifest::parse_index(std::string_view{});
    if (!index || index->units.empty()) {
        return std::unexpected("indeks RetroArcha");
    }
    const auto bytes = store.read_manifest(index->units.front().manifest);
    if (!bytes) {
        return std::unexpected("manifest RetroArcha: " + bytes.error().message);
    }
    auto m = manifest::parse_manifest(*bytes);
    if (!m) {
        return std::unexpected("manifest RetroArcha: " + m.error().detail);
    }
    constexpr std::string_view kDir = "info/";
    constexpr std::string_view kEnd = "_libretro.info";
    for (manifest::File& f : m->files) {
        if (f.path.starts_with(kDir) && f.path.ends_with(kEnd)) {
            out.emplace(f.path.substr(kDir.size(), f.path.size() - kDir.size() - kEnd.size()), std::move(f));
        }
    }
    return out;
}

std::expected<std::string, std::string> read_file(infra::ContentStore& store, const manifest::File& f) {
    std::string out;
    for (const manifest::Chunk& c : f.chunks) {
        const auto stored = store.find_chunk(c.sha256);
        if (!stored || !*stored) {
            return std::unexpected("magazyn: " + f.path);
        }
        const auto data = store.read_chunk_data(**stored);
        if (!data) {
            return std::unexpected("magazyn: " + f.path + ": " + data.error().message);
        }
        out.append(data->begin(), data->end());
    }
    return out;
}

}  // namespace

namespace {

// Archiwa systemowe mają nazwy zestawów, więc nazwa wystarcza do rozpoznania pliku bez sumy.
bool is_archive(const fs::path& p) {
    const std::string ext = lower_name(p.extension());
    return ext == ".zip" || ext == ".7z";
}

// Starsze rdzenie MAME (2000–2016) chcą innych wersji tych plików.
bool is_mame(const NeededItem& n) {
    return n.core == "mame" || n.core == "mamearcade" || (n.core.empty() && n.emulator_id == "mame");
}

// Pliki systemowe MAME w folderze BIOS-ów: nazwa → plik względem folderu. `.info` rdzenia ich nie wymienia,
// więc nazwy daje lista gier: zestaw, z którego gra korzysta, a który nie jest jej rodzicem.
std::expected<std::map<std::string, fs::path>, std::string> mame_files(db::Database& db,
                                                                       const fs::path& folder,
                                                                       const std::vector<fs::path>& all) {
    std::set<std::string> names;
    auto s = db.prepare("SELECT DISTINCT romof FROM arcade_sets WHERE romof <> '' AND romof <> parent");
    for (;;) {
        const auto row = s ? s->step() : std::unexpected(s.error());
        if (!row) {
            return std::unexpected("baza: pliki systemowe MAME");
        }
        if (!*row) {
            break;
        }
        names.insert(s->column_text(0));
    }
    std::map<std::string, fs::path> out;
    for (const char* dir : {"mame/bios", "mame/roms", "mame", ""}) {  // "" = dowolny podfolder (8-62)
        const std::string place = lower_name(dir);
        for (const fs::path& f : all) {
            const fs::path rel = f.lexically_relative(folder);
            const std::string name = lower_name(rel.stem());
            if ((place.empty() || lower_name(rel.parent_path()) == place) && is_archive(rel) &&
                names.contains(name)) {
                out.emplace(name + lower_name(rel.extension()), rel);
            }
        }
    }
    return out;
}

}  // namespace

CoreInfoMeta parse_core_info(std::string_view info_text) {
    // Bez `std::regex`: `notes` mają po kilka tysięcy znaków (MSVC: ryzyko przepełnienia stosu).
    CoreInfoMeta out;
    if (info_text.size() > 256ULL * 1024 || info_text.contains('\0')) {
        return {};
    }
    auto& kv = out.fields;
    for (std::size_t pos = 0; pos < info_text.size();) {
        const std::size_t eol = std::min(info_text.find('\n', pos), info_text.size());
        const std::string_view line = info_text.substr(pos, eol - pos);
        if (const std::size_t eq = line.find('=');
            eq != std::string_view::npos && !trim(line).starts_with('#')) {
            std::string_view value = trim(line.substr(eq + 1));
            if (value.starts_with('"')) {
                const auto end = value.rfind('"');
                if (end == 0) {
                    return {};
                }
                value = value.substr(1, end - 1);
            } else {
                value = trim(value.substr(0, value.find('#')));
            }
            const auto key = trim(line.substr(0, eq));
            if (key.empty() || key.size() > 80 || kv.size() >= 1024) {
                return {};
            }
            kv.emplace(key, value);
        }
        pos = eol + 1;
    }
    // `(!) nazwa (md5): <32 znaki>`; nazwa z folderem albo bez.
    std::map<std::string, crypto::Md5Digest> sums;
    const std::string_view notes = kv["notes"];
    constexpr std::string_view kTag = "(md5)";
    for (std::size_t p = notes.find(kTag); p != std::string_view::npos; p = notes.find(kTag, p + 1)) {
        const std::size_t bang = notes.rfind("(!)", p);
        const std::size_t hex = notes.find_first_not_of(": ", p + kTag.size());
        if (bang == std::string_view::npos || hex == std::string_view::npos) {
            continue;
        }
        const auto bytes = crypto::from_hex(notes.substr(hex, 32));
        crypto::Md5Digest md5{};
        if (bytes && bytes->size() == md5.size()) {
            std::ranges::copy(*bytes, md5.begin());
            sums.emplace(file_name(std::string(trim(notes.substr(bang + 3, p - bang - 3)))), md5);
        }
    }
    out.display_version = kv["display_version"];
    for (int i = 0; i < 256; ++i) {
        const std::string key = "firmware" + std::to_string(i);
        const auto path = kv.find(key + "_path");
        if (path == kv.end()) {
            continue;
        }
        Firmware f;
        f.path = safe_rel(path->second);
        if (f.path.empty()) {
            continue;
        }
        f.required = kv[key + "_opt"] == "false";
        if (const auto s = sums.find(file_name(f.path)); s != sums.end()) {
            f.md5 = s->second;
        }
        out.firmware.push_back(std::move(f));
    }
    return out;
}

std::expected<std::optional<fs::path>, std::string> bios_folder(db::Database& db) {
    const auto path = infra::SettingsStore(db).text(kFolderKey);
    if (!path) {
        return std::unexpected("baza: " + path.error().message);
    }
    return *path ? std::optional(common::path_of(**path)) : std::nullopt;
}

std::expected<void, std::string> set_bios_folder(db::Database& db, const std::optional<std::string>& path) {
    if (!infra::SettingsStore(db).set_text(kFolderKey, path)) {
        return std::unexpected("baza: folder BIOS-ów");
    }
    return {};
}

std::expected<std::vector<BiosItem>, std::string> bios_items(db::Database& db, infra::ContentStore& store,
                                                             const EmulatorCatalog& catalog) {
    const auto folder = bios_folder(db);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    const auto needed = needed_items(db, catalog);
    if (!needed) {
        return std::unexpected(needed.error());
    }
    const auto infos = info_files(store);
    if (!infos) {
        return std::unexpected(infos.error());
    }
    std::vector<fs::path> all;
    std::vector<BiosItem> ps2;
    if (*folder) {
        const bool want_ps2 = std::ranges::contains(*needed, "pcsx2", &NeededItem::emulator_id);
        app::DbLock::unlocked([&] {
            all = files_in(**folder);
            if (want_ps2) {
                ps2 = ps2_files(**folder, all);
            }
        });
    }
    std::map<std::pair<std::string, std::string>, BiosItem> items;  // pakiet i ścieżka
    const auto add = [&items](Firmware f, const std::string& user,
                              const std::string& package = std::string(kBiosPackage)) {
        BiosItem& x = items[{package, f.path}];
        x.package = package;
        f.required = f.required || x.file.required;
        if (!f.md5) {
            f.md5 = x.file.md5;
        }
        x.file = std::move(f);
        x.used_by.push_back(user);
    };
    std::vector<std::pair<std::string, std::string>> folders;  // folder i rdzeń, który go potrzebuje
    std::map<std::string, fs::path> mame;
    if (*folder && std::ranges::any_of(*needed, is_mame)) {
        auto files = mame_files(db, **folder, all);
        if (!files) {
            return std::unexpected(files.error());
        }
        mame = std::move(*files);
    }
    for (const NeededItem& n : *needed) {
        std::string core = n.core;
        std::string user = n.core;
        if (is_mame(n)) {
            for (const auto& [name, source] : mame) {
                const std::string path = "mame/bios/" + name;
                add({path, false, std::nullopt}, "MAME");
                BiosItem& x = items[{std::string(kBiosPackage), path}];
                x.folder = "mame";
                x.source = source;
            }
        }
        if (core.empty()) {
            const auto def = std::ranges::find(catalog.emulators, n.emulator_id, &EmulatorDef::id);
            user = def == catalog.emulators.end() ? n.emulator_id : def->display;
            if (def != catalog.emulators.end() && !def->firmware.empty()) {
                for (const Firmware& f : def->firmware) {
                    add(f, user, "bios:" + def->id);
                }
                continue;
            }
            if (n.emulator_id == "duckstation") {
                core = "swanstation";  // te same pliki co rdzeń (NXT)
            } else if (n.emulator_id == "pcsx2") {
                if (ps2.empty()) {
                    add({std::string(kPcsx2Dir) + "/*.bin", true, std::nullopt}, user);  // pozycja „brakuje”
                }
                for (const BiosItem& x : ps2) {
                    add(x.file, user);
                    items[{std::string(kBiosPackage), x.file.path}].source = x.source;
                }
                continue;
            }
        } else if (const auto def = std::ranges::find(catalog.cores, core, &CoreDef::name);
                   def != catalog.cores.end()) {
            user = def->display;
            for (const std::string& dir : def->folders) {
                folders.emplace_back(dir, user);
            }
        }
        auto snapshot = db.prepare(
            "SELECT l.info, c.display FROM libretro_snapshot l "
            "JOIN cores c ON c.name = l.name WHERE l.name = ?1 AND l.active = 1");
        if (!snapshot || !snapshot->bind_text(1, core)) {
            return std::unexpected("baza: metadane BIOS");
        }
        const auto row = snapshot->step();
        if (!row) {
            return std::unexpected("baza: odczyt BIOS");
        }
        if (*row) {
            for (Firmware& f : parse_core_info(snapshot->column_text(0)).firmware) {
                add(std::move(f), snapshot->column_text(1));
            }
            continue;
        }
        const auto info = infos->find(core);
        if (info == infos->end()) {
            continue;
        }
        const auto text = read_file(store, info->second);
        if (!text) {
            return std::unexpected(text.error());
        }
        for (Firmware& f : parse_core_info(*text).firmware) {
            add(std::move(f), user);
        }
    }
    // Całe foldery: pliki, których nie wymienia `.info`. Pusty albo brakujący to jedna pozycja „brakuje”.
    std::set<std::string> listed;
    for (const auto& [key, x] : items) {
        listed.insert(lower_name(common::path_of(key.second)));
    }
    for (const auto& [name, user] : folders) {
        const std::string prefix = lower_name(common::path_of(name) / "");
        bool any = false;
        for (const fs::path& f : all) {
            const fs::path rel = f.lexically_relative(**folder);
            const std::string path = safe_rel(common::utf8_of(rel));
            if (path.empty() || !lower_name(rel).starts_with(prefix)) {
                continue;
            }
            any = true;
            if (listed.contains(lower_name(rel))) {
                continue;
            }
            add({path, false, std::nullopt}, user);
            BiosItem& x = items[{std::string(kBiosPackage), path}];
            x.folder = name;
            x.source = rel;
        }
        if (!any) {
            add({name + "/*", true, std::nullopt}, user);
        }
    }
    std::vector<BiosItem> out;
    out.reserve(items.size());
    app::DbLock::unlocked([&] {
        for (auto& [key, x] : items) {
            const std::string& path = key.second;
            if (*folder && !path.contains('*')) {
                if (x.source.empty()) {
                    x.source = common::path_of(path);
                }
                Probe p = probe(**folder / x.source, x.file.md5.has_value());
                // W innym podfolderze: ta sama nazwa i zgodna suma. Plik z katalogu, którego suma jest
                // nieznana, wystarczy z nazwy, a przy znanym rozmiarze i sumie nazwa może być dowolna.
                const bool own = x.package != kBiosPackage;
                const bool wrong = p.md5 && p.md5 != x.file.md5;
                if ((!p.size && (x.file.md5 || own || is_archive(x.source))) || (own && wrong)) {
                    const std::string name = lower_name(x.source.filename());
                    for (const fs::path& f : all) {
                        const bool same = lower_name(f.filename()) == name;
                        if (!same && (!x.file.size || probe(f, false).size != x.file.size)) {
                            continue;
                        }
                        if (Probe other = probe(f, x.file.md5.has_value());
                            other.size && other.md5 == x.file.md5) {
                            p = other;
                            x.source = f.lexically_relative(**folder);
                            break;
                        }
                    }
                }
                x.size = p.size;
                if (p.md5) {
                    x.md5_ok = p.md5 == x.file.md5;
                }
            }
            std::ranges::sort(x.used_by);
            x.used_by.erase(std::ranges::unique(x.used_by).begin(), x.used_by.end());
            out.push_back(std::move(x));
        }
    });
    return out;
}

}  // namespace es::srv::emu
