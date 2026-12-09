// Czytnik archiwum GogGui (5b-1): szybkie testy na mini-archiwum i próba na żywo tylko do odczytu.
#include "es/crypto/hex.hpp"
#include "es/srv/gog_adopt/goggui_archive.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
namespace json = boost::json;
using namespace es::srv::gog_adopt;

namespace {

struct Dir {
    Dir() : path(fs::temp_directory_path() / ("es_goggui_" + std::to_string(std::random_device{}()))) {
        fs::create_directories(path);
    }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    fs::path path;
};

void write(const fs::path& p, std::string_view text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

std::string deflate_text(std::string_view data) {
    uLongf len = compressBound(static_cast<uLong>(data.size()));
    std::string out(len, '\0');
    REQUIRE(compress2(reinterpret_cast<Bytef*>(out.data()), &len,   // NOLINT(*-reinterpret-cast)
                      reinterpret_cast<const Bytef*>(data.data()),  // NOLINT(*-reinterpret-cast)
                      static_cast<uLong>(data.size()), 6) == Z_OK);
    out.resize(len);
    return out;
}

std::string md5_hex(std::string_view s) {
    return es::crypto::to_hex(es::crypto::md5(s));
}

std::string fan(const std::string& h) {
    return h.substr(0, 2) + "/" + h.substr(2, 2) + "/" + h;
}

// Mini-archiwum: produkt 1207 (build 55, complete, jeden depot z jednym chunkiem), produkt 1300 bez meta
// (incomplete), katalog `12a` (pid nie z cyfr), dziennik 1207 w fazie `cleanup`.
struct MiniArchive {
    Dir dir;
    fs::path root = dir.path / "_depots";
    std::string data = "zawartosc pliku gry";
    std::string z = deflate_text(data);
    std::string md5c = md5_hex(z);

    MiniArchive() {
        write(root / "archive.json", R"({"format":"goggui-depot-archive","version":1})");
        write(root / "products/1207/55.json",
              R"({"format":"goggui-depot-archive","version":1,"product_id":"1207","build_id":"55",)"
              R"("state":"complete","depots":[{"manifest":"abcd1234"}],"dependencies":[]})");
        write(root / "products/1207/55.meta.json", R"({"installDirectory":"Gra"})");
        write(root / "products/1300/7.json",
              R"({"format":"goggui-depot-archive","version":1,"state":"incomplete","depots":[]})");
        write(root / "products/12a/1.json", R"({"format":"goggui-depot-archive","state":"complete"})");
        write(root / "migrations/1207.json", R"({"phase":"cleanup"})");
        json::object chunk{{"md5", md5_hex(data)},
                           {"size", data.size()},
                           {"compressedMd5", md5c},
                           {"compressedSize", z.size()}};
        json::object man{{"depot",
                          {{"items", json::array{json::object{{"type", "DepotFile"},
                                                              {"path", "bin/gra.exe"},
                                                              {"chunks", json::array{chunk}}}}}}}};
        write(root / "manifests/depot/ab/cd/abcd1234.json", json::serialize(man));
        write(root / "chunks" / fan(md5c), z);
    }
};

}  // namespace

TEST_CASE("GogGuiArchive: rekordy, dziennik, manifest i kontrola chunkow", "[fast][gog][adopt]") {
    MiniArchive a;
    auto arch = GogGuiArchive::open(a.root);
    REQUIRE(arch.has_value());
    const auto scan = arch->scan().value();
    REQUIRE(scan.records.size() == 2);
    CHECK(scan.rejected == 1);  // katalog `12a`
    const auto it = std::ranges::find(scan.records, std::string("1207"), &BuildRecord::product_id);
    REQUIRE(it != scan.records.end());
    CHECK(it->complete);
    CHECK(it->has_meta);
    REQUIRE(it->manifests.size() == 1);
    const auto other = std::ranges::find(scan.records, std::string("1300"), &BuildRecord::product_id);
    CHECK_FALSE(other->complete);
    CHECK_FALSE(other->has_meta);
    REQUIRE(scan.journals.size() == 1);
    CHECK(pending_cleanup(scan.journals.front().phase));
    CHECK_FALSE(pending_cleanup("done"));

    const auto chunks = arch->manifest_chunks(it->manifests.front()).value();
    REQUIRE(chunks.has_value());
    REQUIRE(chunks->size() == 1);
    CHECK(arch->check_chunk(chunks->front()) == ChunkState::ok);
    CHECK_FALSE(arch->manifest_chunks({false, "ffff0000"}).value().has_value());  // brak manifestu
    CHECK_FALSE(arch->manifest_chunks({false, "../x"}).has_value());              // zły identyfikator

    // Uszkodzony (inna treść pod tą samą nazwą) i brakujący chunk; nigdy po samym rozmiarze.
    std::string bad = a.z;
    bad.back() = static_cast<char>(bad.back() ^ 1);
    write(arch->chunk_path(chunks->front().md5c), bad);
    CHECK(arch->check_chunk(chunks->front()) == ChunkState::corrupt);
    fs::remove(arch->chunk_path(chunks->front().md5c));
    CHECK(arch->check_chunk(chunks->front()) == ChunkState::missing);
}

TEST_CASE("GogGuiArchive: brak znacznika, obcy format i nowsza wersja odrzucone", "[fast][gog][adopt]") {
    Dir d;
    CHECK(GogGuiArchive::open(d.path).error().code == ArchiveErrc::not_archive);
    write(d.path / "archive.json", R"({"format":"es-server-gog-store","version":1})");
    CHECK(GogGuiArchive::open(d.path).error().code == ArchiveErrc::unsupported_format);
    write(d.path / "archive.json", R"({"format":"goggui-depot-archive","version":2})");
    CHECK(GogGuiArchive::open(d.path).error().code == ArchiveErrc::unsupported_format);
    write(d.path / "archive.json", "nie json");
    CHECK(GogGuiArchive::open(d.path).error().code == ArchiveErrc::unsupported_format);
}

// Próba na żywo (5b-1): `ES_GOGGUI_ROOT` = katalog pobierania GogGui (z `_depots/`). Tylko odczyt; wypisuje
// same liczby, bez nazw gier i ścieżek.
TEST_CASE("GogGuiArchive live: proba tylko do odczytu", "[.live][gog][adopt]") {
    const char* env = std::getenv("ES_GOGGUI_ROOT");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(env != nullptr);
    const fs::path base(env);
    const auto t0 = std::chrono::steady_clock::now();
    const auto secs = [&] {
        return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t0)
            .count();
    };
    constexpr double kGiB = 1024.0 * 1024.0 * 1024.0;

    // 1. Układ katalogu pobierania: co leży obok `_depots`.
    std::size_t dirs = 0;
    std::size_t with_extras = 0;
    std::size_t with_root_files = 0;
    std::size_t top_files = 0;
    std::uint64_t root_bytes = 0;
    std::uint64_t extras_bytes = 0;
    std::size_t extras_files = 0;
    std::error_code ec;
    for (fs::directory_iterator d(base, ec), end; !ec && d != end; d.increment(ec)) {
        if (!d->is_directory(ec)) {
            ++top_files;
            continue;
        }
        if (d->path().filename() == "_depots") {
            continue;
        }
        ++dirs;
        bool root_file = false;
        for (fs::directory_iterator f(d->path(), ec); !ec && f != end; f.increment(ec)) {
            if (f->is_regular_file(ec)) {
                root_file = true;
                root_bytes += f->file_size(ec);
            }
        }
        ec.clear();
        with_root_files += root_file ? 1 : 0;
        const fs::path ex = d->path() / "extras";
        if (fs::is_directory(ex, ec)) {
            ++with_extras;
            for (fs::recursive_directory_iterator f(ex, ec), fe; !ec && f != fe; f.increment(ec)) {
                if (f->is_regular_file(ec)) {
                    ++extras_files;
                    extras_bytes += f->file_size(ec);
                }
            }
        }
        ec.clear();
    }
    std::cout << "1. katalog pobierania: katalogow gier " << dirs << ", z plikami w katalogu gry "
              << with_root_files << " (" << static_cast<double>(root_bytes) / kGiB << " GiB), z extras/ "
              << with_extras << " (" << extras_files << " plikow, "
              << static_cast<double>(extras_bytes) / kGiB << " GiB), plikow obok katalogow " << top_files
              << " [" << secs() << " s]\n";

    // 2. Archiwum: znacznik, rekordy, dzienniki.
    auto arch = GogGuiArchive::open(base / "_depots");
    if (!arch) {
        std::cout << "2. _depots: " << arch.error().message << "\n";
        return;
    }
    const auto scan = arch->scan().value();
    std::size_t complete = 0;
    std::size_t no_meta = 0;
    std::set<std::string> products;
    for (const auto& r : scan.records) {
        complete += r.complete ? 1 : 0;
        no_meta += r.has_meta ? 0 : 1;
        products.insert(r.product_id);
    }
    std::map<std::string, std::size_t> phases;
    for (const auto& j : scan.journals) {
        ++phases[j.phase];
    }
    std::cout << "2. rekordy: " << scan.records.size() << " (complete " << complete << ", produktow "
              << products.size() << ", bez meta " << no_meta << ", odrzucone " << scan.rejected
              << "); dzienniki:";
    for (const auto& [phase, n] : phases) {
        std::cout << " " << (phase.empty() ? "(brak)" : phase) << " " << n
                  << (pending_cleanup(phase) ? " [do dokonczenia]" : "");
    }
    std::cout << " [" << secs() << " s]\n";

    // 3. Manifesty rekordów complete i suma ich chunków (unikalne po MD5 skompresowanego).
    std::set<std::pair<bool, std::string>> manifests;
    for (const auto& r : scan.records) {
        if (r.complete) {
            for (const auto& m : r.manifests) {
                manifests.insert({m.dependency, m.id});
            }
        }
    }
    std::unordered_map<std::string, es::srv::gog::CdnChunk> referenced;
    std::size_t missing_manifests = 0;
    std::size_t bad_manifests = 0;
    for (const auto& [dep, id] : manifests) {
        auto chunks = arch->manifest_chunks({dep, id});
        if (!chunks) {
            ++bad_manifests;
            continue;
        }
        if (!*chunks) {
            ++missing_manifests;
            continue;
        }
        for (const auto& c : **chunks) {
            referenced.emplace(es::crypto::to_hex(c.md5c), c);
        }
    }
    std::uint64_t ref_bytes = 0;
    for (const auto& [_, c] : referenced) {
        ref_bytes += c.csize;
    }
    std::cout << "3. manifesty: " << manifests.size() << " (brak " << missing_manifests << ", odrzucone "
              << bad_manifests << "); chunki w manifestach: " << referenced.size() << " ("
              << static_cast<double>(ref_bytes) / kGiB << " GiB) [" << secs() << " s]\n";

    if (std::getenv("ES_GOGGUI_ONLY_MANIFESTS") != nullptr) {  // NOLINT(concurrency-mt-unsafe)
        return;                                                // kroki 4–5 trwają przez udział ok. 2 h
    }

    // 4. Lista plików chunków (rozmiar z katalogu, bez otwierania) porównana z manifestami.
    std::size_t files = 0;
    std::size_t tmp = 0;
    std::size_t orphans = 0;
    std::size_t size_diff = 0;
    std::uint64_t file_bytes = 0;
    std::set<std::string> present;
    for (fs::recursive_directory_iterator f(arch->root() / "chunks", ec), fe; !ec && f != fe;
         f.increment(ec)) {
        if (!f->is_regular_file(ec)) {
            continue;
        }
        const std::string name = f->path().filename().string();
        const std::uint64_t size = f->file_size(ec);
        ++files;
        file_bytes += size;
        if (files % 200'000 == 0) {
            std::cout << "   ... " << files << " plikow [" << secs() << " s]\n";
        }
        if (name.size() != 32) {
            ++tmp;
            continue;
        }
        const auto r = referenced.find(name);
        if (r == referenced.end()) {
            ++orphans;
            continue;
        }
        present.insert(name);
        size_diff += size == r->second.csize ? 0 : 1;
    }
    std::cout << "4. pliki chunkow: " << files << " (" << static_cast<double>(file_bytes) / kGiB
              << " GiB), nazwy nie-MD5 (np. tmp) " << tmp << ", bez odwolan " << orphans << ", brakujace "
              << referenced.size() - present.size() << ", rozmiar inny niz w manifescie " << size_diff
              << (ec ? ", blad listy: " + ec.message() : std::string()) << " [" << secs() << " s]\n";

    // 5. Pełna kontrola treści losowych 2000 obecnych chunków.
    std::vector<const es::srv::gog::CdnChunk*> pool;
    for (const auto& [name, c] : referenced) {
        if (present.contains(name)) {
            pool.push_back(&c);
        }
    }
    std::mt19937_64 rng(std::random_device{}());
    std::ranges::shuffle(pool, rng);
    pool.resize(std::min<std::size_t>(pool.size(), 2000));
    std::map<ChunkState, std::size_t> states;
    std::uint64_t read_bytes = 0;
    const auto t5 = std::chrono::steady_clock::now();
    for (const auto* c : pool) {
        ++states[arch->check_chunk(*c)];
        read_bytes += c->csize;
    }
    const auto ms =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t5).count();
    std::cout << "5. probka " << pool.size() << " chunkow: ok " << states[ChunkState::ok] << ", uszkodzone "
              << states[ChunkState::corrupt] << ", brak " << states[ChunkState::missing] << "; "
              << static_cast<double>(read_bytes) / (1024.0 * 1024.0) << " MiB w " << ms << " ms [" << secs()
              << " s]\n";
}
