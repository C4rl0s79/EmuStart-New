#include "es/srv/emu/bios_store.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/release_source.hpp"

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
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

CoreInfoMeta parse_core_info(std::string_view info_text) {
    // Bez `std::regex`: `notes` mają po kilka tysięcy znaków (MSVC: ryzyko przepełnienia stosu).
    std::map<std::string, std::string, std::less<>> kv;
    for (std::size_t pos = 0; pos < info_text.size();) {
        const std::size_t eol = std::min(info_text.find('\n', pos), info_text.size());
        const std::string_view line = info_text.substr(pos, eol - pos);
        if (const std::size_t eq = line.find('='); eq != std::string_view::npos) {
            std::string_view value = trim(line.substr(eq + 1));
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
                value = value.substr(1, value.size() - 2);
            }
            kv.emplace(trim(line.substr(0, eq)), value);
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
    CoreInfoMeta out;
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
    auto st = db.prepare("SELECT value FROM settings WHERE key = ?1");
    if (!st || !st->bind_text(1, kFolderKey)) {
        return std::unexpected("baza: folder BIOS-ów");
    }
    const auto row = st->step();
    if (!row) {
        return std::unexpected("baza: " + row.error().message);
    }
    return *row ? std::optional(common::path_of(st->column_text(0))) : std::nullopt;
}

std::expected<void, std::string> set_bios_folder(db::Database& db, const std::optional<std::string>& path) {
    auto st = path ? db.prepare(
                         "INSERT INTO settings(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET "
                         "value = excluded.value")
                   : db.prepare("DELETE FROM settings WHERE key = ?1");
    if (!st || !st->bind_text(1, kFolderKey) || (path && !st->bind_text(2, *path)) || !st->step()) {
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
    std::map<std::string, BiosItem> items;
    const auto add = [&items](Firmware f, const std::string& user) {
        BiosItem& x = items[f.path];
        f.required = f.required || x.file.required;
        if (!f.md5) {
            f.md5 = x.file.md5;
        }
        x.file = std::move(f);
        x.used_by.push_back(user);
    };
    for (const NeededItem& n : *needed) {
        std::string core = n.core;
        std::string user = n.core;
        if (core.empty()) {
            const auto def = std::ranges::find(catalog.emulators, n.emulator_id, &EmulatorDef::id);
            user = def == catalog.emulators.end() ? n.emulator_id : def->display;
            if (n.emulator_id == "duckstation") {
                core = "swanstation";  // te same pliki co rdzeń (NXT)
            } else if (n.emulator_id == "pcsx2") {
                std::vector<std::string> found;
                if (*folder) {
                    app::DbLock::unlocked([&] {
                        std::error_code ec;
                        for (fs::directory_iterator it(**folder / kPcsx2Dir, ec), end; !ec && it != end;
                             it.increment(ec)) {
                            found.push_back(std::string(kPcsx2Dir) + "/" +
                                            common::utf8_of(it->path().filename()));
                        }
                    });
                }
                std::erase_if(found, [](const std::string& p) { return safe_rel(p).empty(); });
                if (found.empty()) {
                    found.push_back(std::string(kPcsx2Dir) + "/*.bin");  // pozycja „brakuje”
                }
                for (std::string& p : found) {
                    add({std::move(p), true, std::nullopt}, user);
                }
                continue;
            }
        } else if (const auto def = std::ranges::find(catalog.cores, core, &CoreDef::name);
                   def != catalog.cores.end()) {
            user = def->display;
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
    std::vector<BiosItem> out;
    out.reserve(items.size());
    app::DbLock::unlocked([&] {
        for (auto& [path, x] : items) {
            if (*folder && !path.contains('*')) {
                const Probe p = probe(**folder / common::path_of(path), x.file.md5.has_value());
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
