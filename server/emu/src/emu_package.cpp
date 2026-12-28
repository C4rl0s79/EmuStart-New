#include "es/srv/emu/emu_package.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/inflate.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/bios_store.hpp"
#include "es/srv/emu/emu_check.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <fstream>
#include <map>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

namespace es::srv::emu {

namespace fs = std::filesystem;

namespace {

constexpr std::uint64_t kChunk = std::uint64_t{4} << 20U;
constexpr std::int64_t kGraceMs = std::int64_t{24} * 3600 * 1000;  // jak GOG: trwające pobrania się dokończą
// EmustartNXT `COMMON_KEEP`: znaczniki trybu przenośnego i typowe foldery zapisów.
constexpr std::array<std::string_view, 6> kCommonKeep{"portable.txt", "portable.ini", "saves/*",
                                                      "save/*",       "states/*",     "memcards/*"};

char lower(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

// Nie ładuj biblioteki na serwerze. Sam adres katalogu buildbota nie gwarantuje architektury DLL.
bool x64_library(const fs::path& path) {
    std::ifstream input(path, std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!input.read(reinterpret_cast<char*>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
        dos.e_lfanew < static_cast<LONG>(sizeof(dos))) {
        return false;
    }
    input.seekg(dos.e_lfanew);
    return input.read(reinterpret_cast<char*>(&nt), sizeof(nt)) && nt.Signature == IMAGE_NT_SIGNATURE &&
           nt.FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
           (nt.FileHeader.Characteristics & IMAGE_FILE_DLL) != 0 &&
           nt.FileHeader.SizeOfOptionalHeader >= sizeof(IMAGE_OPTIONAL_HEADER64) &&
           nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC;
}

bool glob(std::string_view pat, std::string_view s) {
    std::size_t p = 0;
    std::size_t i = 0;
    std::size_t star = std::string_view::npos;
    std::size_t mark = 0;
    while (i < s.size()) {
        if (p < pat.size() && pat[p] == '*') {
            star = p++;
            mark = i;
        } else if (p < pat.size() && lower(pat[p]) == lower(s[i])) {
            ++p;
            ++i;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            i = ++mark;
        } else {
            return false;
        }
    }
    return std::ranges::all_of(pat.substr(p), [](char c) { return c == '*'; });
}

struct Source {
    std::string package_id;
    api::PackageKind kind = api::PackageKind::emulator;
    std::string title;
    std::string install_dir;
    std::string version;
    std::string url;
    api::ReleaseSourceType source_type = api::ReleaseSourceType::github_release;
    std::vector<std::string> requires_;
    fs::path archive;
    std::optional<crypto::Sha256Digest> expected;  // SHA-256 przypięty przy pobraniu (emulatory)
    std::string only_file;                         // rdzeń i capsimg: jedyny plik pakietu
    const EmulatorDef* emulator = nullptr;
    std::int64_t release_id = 0;
};

// Jedyna paczka wersji (bez `info.zip` RetroArcha i niedokończonego `.part`).
fs::path archive_in(const fs::path& version_dir) {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(version_dir, ec)) {
        if (e.is_regular_file(ec) && e.path().extension() != ".part" && e.path().filename() != "info.zip") {
            return e.path();
        }
    }
    return {};
}

// Zwykłe pliki pod `root`, posortowane.
std::vector<fs::path> files_under(const fs::path& root) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            out.push_back(it->path());
        }
    }
    std::ranges::sort(out);
    return out;
}

// Bez jedynego folderu nadrzędnego (NXT `strip_root`: Dolphin, RetroArch, Cemu, ares, mGBA…).
fs::path content_root(const fs::path& root) {
    std::error_code ec;
    std::vector<fs::directory_entry> entries;
    for (const auto& e : fs::directory_iterator(root, ec)) {
        entries.push_back(e);
    }
    return entries.size() == 1 && entries.front().is_directory(ec) ? entries.front().path() : root;
}

struct Piece {
    manifest::Chunk chunk;
    std::vector<std::uint8_t> stored;
};

// Plik → chunki w magazynie. Odczyt, skrót i kompresja bez blokady bazy.
std::expected<manifest::File, std::string> store_file(infra::ContentStore& store, const fs::path& file,
                                                      std::string rel) {
    manifest::File out;
    out.path = std::move(rel);
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::unexpected("odczyt " + out.path);
    }
    crypto::Sha256 whole;
    std::vector<std::uint8_t> buf(kChunk);
    for (;;) {
        auto piece = app::DbLock::unlocked([&]() -> std::optional<Piece> {
            in.read(reinterpret_cast<char*>(buf.data()),  // NOLINT(*-reinterpret-cast)
                    static_cast<std::streamsize>(buf.size()));
            const auto data = std::span(buf).first(static_cast<std::size_t>(in.gcount()));
            if (data.empty()) {
                return std::nullopt;
            }
            whole.update(data);
            Piece p;
            p.chunk = {crypto::sha256(data), out.size, data.size(), data.size(), api::ChunkCompression::none};
            p.stored = manifest::deflate_chunk(data);
            if (p.stored.empty() || p.stored.size() >= data.size()) {
                p.stored.assign(data.begin(), data.end());
            } else {
                p.chunk.csize = p.stored.size();
                p.chunk.comp = api::ChunkCompression::zlib;
            }
            return p;
        });
        if (!piece) {
            break;
        }
        if (auto r = store.put_chunk(piece->chunk, piece->stored); !r) {
            return std::unexpected(out.path + ": " + r.error().message);
        }
        out.size += piece->chunk.size;
        out.chunks.push_back(piece->chunk);
    }
    if (in.bad()) {
        return std::unexpected("odczyt " + out.path);
    }
    out.sha256 = whole.finalize();
    return out;
}

std::expected<std::optional<Source>, std::string> emulator_source(db::Database& db, const EmulatorDef& def,
                                                                  const fs::path& dir) {
    const api::ReleaseChannel channel = release_channel(def);
    auto st = db.prepare(
        "SELECT id, version, source_url, sha256 FROM emulator_releases WHERE emulator_id = ?1 AND "
        "channel = ?2 AND state = 'approved' AND package_version_id IS NULL ORDER BY id DESC LIMIT 1");
    if (!st || !st->bind_text(1, def.id) || !st->bind_text(2, api::to_string(channel))) {
        return std::unexpected("baza: wydania");
    }
    auto row = st->step();
    if (!row) {
        return std::unexpected("baza: " + row.error().message);
    }
    if (!*row) {
        return std::nullopt;
    }
    Source s;
    s.release_id = st->column_int(0);
    s.version = st->column_text(1);
    s.url = st->column_text(2);
    const auto sha = st->column_blob(3);
    crypto::Sha256Digest pinned{};
    if (sha.size() != pinned.size()) {
        return std::unexpected("baza: SHA-256 wydania");
    }
    std::ranges::transform(sha, pinned.begin(), [](std::byte b) { return std::to_integer<std::uint8_t>(b); });
    s.expected = pinned;
    s.package_id = "emu:" + def.id + ":" + std::string(api::to_string(channel));
    s.title = def.display;
    s.install_dir = def.display;
    s.source_type = def.source_type;
    s.emulator = &def;
    s.archive = archive_in(download_dir(dir, def.id, s.version));
    return s;
}

std::expected<std::optional<Source>, std::string> core_source(db::Database& db,
                                                              const EmulatorCatalog& catalog,
                                                              const fs::path& dir, const std::string& core) {
    Source s;
    const bool capsimg = core == kCapsimg;
    s.package_id = core_package_id(core);
    s.kind = api::PackageKind::emu_core;
    s.install_dir = core;
    s.requires_ = {"emu:retroarch:nightly"};
    s.source_type =
        capsimg ? api::ReleaseSourceType::github_release : api::ReleaseSourceType::buildbot_nightly;
    s.only_file = capsimg ? "capsimg.dll" : core + "_libretro.dll";
    const auto def = std::ranges::find(catalog.cores, core, &CoreDef::name);
    s.title = def == catalog.cores.end() ? core : def->display;
    auto display = db.prepare("SELECT display FROM cores WHERE name=?1");
    if (display && display->bind_text(1, core) && display->step().value_or(false)) {
        s.title = display->column_text(0);
    }
    std::error_code ec;
    // Wersje `nightly-RRRRMMDD` sortują się po nazwie; capsimg ma jedno wydanie naraz.
    for (const auto& e : fs::directory_iterator(download_dir(dir, "core:" + core, {}), ec)) {
        const std::string name = common::utf8_of(e.path().filename());
        if (e.is_directory(ec) && name > s.version && !archive_in(e.path()).empty()) {
            s.version = name;
            s.archive = archive_in(e.path());
        }
    }
    auto current = package_label(db, s.package_id);
    if (!current) {
        return std::unexpected(current.error());
    }
    if (s.archive.empty() || *current == s.version) {
        return std::nullopt;
    }
    s.url = capsimg ? "https://github.com/" + std::string(kCapsimgRepo) : buildbot_url(core);
    return s;
}

std::expected<void, std::string> mark_current(db::Database& db, const Source& s, domain::Id version_id) {
    const std::string err = "baza: stan wydania";
    auto tx = db.begin();
    auto old = db.prepare(
        "UPDATE emulator_releases SET state = 'retired' WHERE state = 'current' AND id <> ?1 AND "
        "(emulator_id, channel) = (SELECT emulator_id, channel FROM emulator_releases WHERE id = ?1)");
    auto cur =
        db.prepare("UPDATE emulator_releases SET state = 'current', package_version_id = ?2 WHERE id = ?1");
    if (!tx || !old || !cur || !old->bind_int(1, s.release_id) || !old->step() ||
        !cur->bind_int(1, s.release_id) || !cur->bind_int(2, version_id) || !cur->step() || !tx->commit()) {
        return std::unexpected(err);
    }
    return {};
}

}  // namespace

std::expected<domain::Id, std::string> publish(infra::ContentStore& store, Package p,
                                               std::vector<manifest::File> files, std::int64_t now_ms) {
    if (!p.root_files) {
        if (auto r = store.match_stored(files); !r) {
            return std::unexpected(r.error().message);
        }
    }
    auto m = manifest::make_manifest({api::UnitKind::files, "files"}, std::move(files));
    if (!m) {
        return std::unexpected("manifest: " + m.error().detail);
    }
    const std::string manifest_bytes = manifest::serialize(*m);
    if (auto r = store.put_manifest(manifest_bytes, p.root_files); !r) {
        return std::unexpected("manifest: " + r.error().message);
    }
    manifest::EsIndex index;
    index.package_kind = p.kind;
    index.package_id = p.id;
    index.release_label =
        p.label.empty() ? crypto::to_hex(manifest::document_hash(manifest_bytes)).substr(0, 12) : p.label;
    index.source_type = p.source_type;
    index.source_fields = std::move(p.source_fields);
    index.install_dir = p.install_dir;
    index.requires_ = std::move(p.requires_);
    index.units.push_back(manifest::describe_unit(*m, manifest_bytes));
    if (auto v = manifest::validate(index); !v) {
        return std::unexpected("indeks: " + v.error().detail);
    }
    const std::string canonical = manifest::serialize(index);
    auto version = store.stage_version(canonical, p.id, p.title, now_ms);
    if (!version) {
        return std::unexpected("wersja: " + version.error().message);
    }
    auto current = store.current_index(p.id);
    if (!current) {
        return std::unexpected("baza: " + current.error().message);
    }
    // Ponowienie po przerwaniu: wersja może być już `current` (drugi commit byłby `invalid`).
    if (*current != manifest::document_hash(canonical)) {
        if (auto r = store.commit_version(*version, now_ms, kGraceMs, p.keep_previous); !r) {
            return std::unexpected("wersja: " + r.error().message);
        }
    }
    return *version;
}

bool keep_file(const EmulatorDef& emulator, std::string_view rel) {
    const auto hit = [rel](std::string_view pat) { return glob(pat, rel); };
    return std::ranges::any_of(kCommonKeep, hit) || std::ranges::any_of(emulator.keep, hit);
}

std::expected<std::string, std::string> package_item(db::Database& db, infra::ContentStore& store,
                                                     const archive::ArchiveExtractor& extractor,
                                                     const EmulatorCatalog& catalog, const fs::path& dir,
                                                     const fs::path& work, const NeededItem& item,
                                                     std::int64_t now_ms) {
    const auto emu = std::ranges::find(catalog.emulators, item.emulator_id, &EmulatorDef::id);
    if (item.core.empty() && emu == catalog.emulators.end()) {
        return std::unexpected("nieznany emulator " + item.emulator_id);
    }
    auto found =
        item.core.empty() ? emulator_source(db, *emu, dir) : core_source(db, catalog, dir, item.core);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (!*found) {
        return "bez zmian";
    }
    const Source& s = **found;
    if (s.archive.empty()) {
        return std::unexpected("brak pobranej paczki wersji " + s.version);  // `emu_check` pobierze ją znowu
    }

    std::error_code ec;
    crypto::Sha256Digest archive_sha{};
    fs::path root;
    auto unpacked = app::DbLock::unlocked([&]() -> std::expected<void, std::string> {
        auto sha = sha256_file(s.archive);
        if (!sha) {
            return std::unexpected(sha.error());
        }
        archive_sha = *sha;
        if (s.expected && *s.expected != *sha) {
            fs::remove(s.archive, ec);  // uszkodzona na dysku: następny `emu_check` pobierze ją od nowa
            return std::unexpected("paczka na dysku niezgodna z SHA-256 z pobrania");
        }
        fs::remove_all(work, ec);
        // 7z RetroArcha to kilkanaście tysięcy plików — dłuższy limit czasu niż domyślny.
        const archive::ExtractLimits limits{.timeout = std::chrono::minutes{15}};
        if (auto r = extractor.extract(s.archive, work / "x", limits); !r) {
            return std::unexpected("rozpakowanie: " + r.error());
        }
        root = work / "x";
        if (s.emulator != nullptr) {
            root = content_root(root);
            // Pliki `info/*.info` RetroArcha: po nich rozpoznaje rdzenie.
            if (const fs::path info = s.archive.parent_path() / "info.zip"; fs::exists(info, ec)) {
                if (auto r = extractor.extract(info, root / "info", limits); !r) {
                    return std::unexpected("rozpakowanie info.zip: " + r.error());
                }
            }
            if (!s.emulator->portable.empty() && !fs::exists(root / s.emulator->portable, ec)) {
                const std::ofstream marker(root / s.emulator->portable, std::ios::binary);
                if (!marker) {
                    return std::unexpected("plik trybu przenośnego");
                }
            }
        }
        return {};
    });
    if (!unpacked) {
        fs::remove_all(work, ec);
        return std::unexpected(unpacked.error());
    }

    bool broken = false;  // pobrany plik do niczego: bez usunięcia ponowne wybranie trafiałoby na niego
    auto build = [&]() -> std::expected<std::size_t, std::string> {
        std::vector<manifest::File> files;
        for (const fs::path& p : app::DbLock::unlocked([&] { return files_under(root); })) {
            std::string rel = common::utf8_of(p.lexically_relative(root));
            std::ranges::replace(rel, '\\', '/');
            if (!s.only_file.empty()) {
                const std::string name = common::utf8_of(p.filename());
                if (!files.empty() || !std::ranges::equal(name, s.only_file, {}, lower, lower)) {
                    continue;
                }
                if (item.core != kCapsimg && !app::DbLock::unlocked([&] { return x64_library(p); })) {
                    broken = true;
                    return std::unexpected("rdzeń nie jest biblioteką Windows x86_64");
                }
                rel = s.only_file;
            }
            auto f = store_file(store, p, std::move(rel));
            if (!f) {
                return std::unexpected(f.error());
            }
            if (s.emulator != nullptr && keep_file(*s.emulator, f->path)) {
                f->flags = {api::FileFlag::keep};
            }
            files.push_back(std::move(*f));
        }
        if (files.empty()) {
            return std::unexpected("w paczce nie ma " + (s.only_file.empty() ? "plików" : s.only_file));
        }
        const std::size_t count = files.size();
        auto version =
            publish(store,
                    {s.kind,
                     s.package_id,
                     s.title,
                     s.install_dir,
                     s.version,
                     s.source_type,
                     {{"sha256", crypto::to_hex(archive_sha)}, {"url", s.url}},
                     s.requires_,
                     false,
                     s.emulator != nullptr && s.emulator->family != api::EmulatorFamily::retroarch},
                    std::move(files), now_ms);
        if (!version) {
            return std::unexpected(version.error());
        }
        if (s.emulator != nullptr) {
            if (auto r = mark_current(db, s, *version); !r) {
                return std::unexpected(r.error());
            }
        }
        return count;
    };
    auto built = build();
    app::DbLock::unlocked([&] {
        fs::remove_all(work, ec);
        if (built || broken) {
            fs::remove_all(s.archive.parent_path(), ec);
        }
    });
    if (!built) {
        return std::unexpected(built.error());
    }
    return "spakowany " + s.version + " (" + std::to_string(*built) + " plików)";
}

std::expected<std::string, std::string> package_bios(db::Database& db, infra::ContentStore& store,
                                                     const EmulatorCatalog& catalog, std::int64_t now_ms) {
    const auto folder = bios_folder(db);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    if (!*folder) {
        return "folder nie wybrany";
    }
    const auto items = bios_items(db, store, catalog);
    if (!items) {
        return std::unexpected(items.error());
    }
    std::map<std::string, std::vector<manifest::File>> packages;
    std::size_t count = 0;
    for (const BiosItem& x : *items) {
        // Zły zrzut wymaganego pliku emulatora samodzielnego: gracz ma dostać wyjaśnienie, nie czarny ekran.
        if (!x.size || (x.package != kBiosPackage && x.md5_ok == false)) {
            continue;
        }
        auto f = store_file(store, **folder / x.source, x.file.path);
        if (!f) {
            return std::unexpected(f.error());
        }
        packages[x.package].push_back(std::move(*f));
        ++count;
    }
    if (packages.empty()) {
        return "brak plików, pakiet bez zmian";  // odłączony dysk nie zabiera BIOS-ów klientom
    }
    bool changed = false;
    for (auto& [id, files] : packages) {
        const bool common = id == kBiosPackage;
        const auto before = store.current_index(id);
        auto version = publish(store,
                               {api::PackageKind::bios_set,
                                id,
                                common ? "BIOS" : "BIOS " + id.substr(id.find(':') + 1),
                                common ? "bios" : "bios-" + id.substr(id.find(':') + 1),
                                {},
                                api::ReleaseSourceType::admin_upload,
                                {},
                                {}},
                               std::move(files), now_ms);
        if (!version) {
            return std::unexpected(version.error());
        }
        const auto after = store.current_index(id);
        changed = changed || !before || !after || *before != *after;
    }
    if (!changed) {
        return "bez zmian";
    }
    return "spakowane pliki: " + std::to_string(count);
}

}  // namespace es::srv::emu
