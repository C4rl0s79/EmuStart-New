// EsManifest i EsIndex: odczyt, zapis, walidacja (es-manifest-v1 §3-§5, §8), R3-02, R3-03.
#include "support.hpp"

#include "es/manifest/canonical.hpp"
#include "es/manifest/manifest.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>
// Po windows.h: psapi korzysta z jego typów.
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <string>
#include <thread>

using namespace es::manifest;
using namespace es::manifest::testing;
using es::api::ChunkCompression;
using es::api::FileFlag;
using es::api::UnitKind;

namespace {

template <class T>
ManifestErrc code_of(const MResult<T>& r) {
    REQUIRE_FALSE(r.has_value());
    return r.error().code;
}

ManifestErrc make_code(std::vector<File> files) {
    return code_of(make_manifest(Unit{UnitKind::depot, "u"}, std::move(files)));
}

std::size_t private_bytes() {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),  // NOLINT: API Win32
                             sizeof pmc) == 0) {
        return 0;
    }
    return pmc.PrivateUsage;
}

EsIndex sample_index(const EsManifest& m) {
    EsIndex x;
    x.package_kind = es::api::PackageKind::gog_game;
    x.package_id = "gog:1207664663";
    x.release_label = "4.04";
    x.source_type = es::api::ReleaseSourceType::gog_build;
    x.source_fields["build_id"] = "59668003770643715";
    x.install_dir = "The Witcher 3";
    x.requires_ = {"gogr:MSVC2017_x64"};
    IndexUnit u = describe_unit(m, serialize(m));
    u.languages = {"en-US"};
    u.os = "windows";
    u.bitness = {"64"};
    u.product_id = "1207664663";
    x.units = {u};
    return x;
}

}  // namespace

TEST_CASE("Manifest: budowa sortuje pliki po fold i zapis jest kanoniczny", "[fast][manifest]") {
    const EsManifest m = manifest_of({file_of("b/x.bin", {"bb"}), file_of("A.txt", {"a1", "a2"}),
                                      file_of("c.dat", {}, {FileFlag::support, FileFlag::keep})});
    REQUIRE(m.files.size() == 3);
    CHECK(m.files[0].path == "A.txt");
    CHECK(m.files[1].path == "b/x.bin");
    CHECK(m.files[2].flags == std::vector<FileFlag>{FileFlag::keep, FileFlag::support});
    CHECK(m.size == 6);
    CHECK(m.chunks_total == 3);
    const std::string bytes = serialize(m);
    const auto back = parse_manifest(bytes);
    REQUIRE(back.has_value());
    CHECK(*back == m);
    CHECK(serialize(*back) == bytes);
    CHECK(bytes.starts_with(R"({"chunks_total":3,"files":[{"chunks":[{"comp":"none","csize":2,"offset":0,)"));
}

TEST_CASE("Manifest R3-03: duplicate_path i path_prefix_conflict", "[fast][manifest]") {
    CHECK(make_code({file_of("Data/a.txt", {"1"}), file_of("data/A.TXT", {"2"})}) ==
          ManifestErrc::duplicate_path);
    CHECK(make_code({file_of("x/stra\xC3\x9F"
                             "e.txt",
                             {"1"}),
                     file_of("X/STRA\xE1\xBA\x9E"
                             "E.TXT",
                             {"2"})}) == ManifestErrc::duplicate_path);  // ß i ẞ
    CHECK(make_code({file_of("a", {"1"}), file_of("a/b", {"2"})}) == ManifestErrc::path_prefix_conflict);
    CHECK(make_code({file_of("A", {"1"}), file_of("a/b/c", {"2"})}) == ManifestErrc::path_prefix_conflict);
    // Wspólny prefiks tekstowy bez granicy katalogu to nie konflikt.
    CHECK(make_manifest(Unit{UnitKind::depot, "u"}, {file_of("a-b", {"1"}), file_of("a/b", {"2"})})
              .has_value());
    CHECK(
        make_manifest(Unit{UnitKind::depot, "u"}, {file_of("ab", {"1"}), file_of("a/b", {"2"})}).has_value());
}

TEST_CASE("Manifest: niedozwolone sciezki to invalid_path", "[fast][manifest]") {
    for (const char* p :
         {"../x", "/abs", "a//b", "C:/x", "a\\b", "con.txt", "a/./b", "x ", "x.", "a:b", ""}) {
        INFO(p);
        CHECK(make_code({file_of(p, {"1"})}) == ManifestErrc::invalid_path);
    }
}

TEST_CASE("Manifest: chunki - dziura, nakladanie, sumy, limity, csize", "[fast][manifest]") {
    File f = file_of("f.bin", {"aaaa", "bbbb"});
    File gap = f;
    gap.chunks[1].offset = 5;
    gap.size = 9;
    CHECK(make_code({gap}) == ManifestErrc::chunk_gap);
    File overlap = f;
    overlap.chunks[1].offset = 3;
    overlap.size = 7;
    CHECK(make_code({overlap}) == ManifestErrc::chunk_overlap);
    File start = f;
    start.chunks[0].offset = 1;
    CHECK(make_code({start}) == ManifestErrc::chunk_gap);
    File sum = f;
    sum.size = 9;
    CHECK(make_code({sum}) == ManifestErrc::size_mismatch);
    File none_csize = f;
    none_csize.chunks[0].csize = 3;
    CHECK(make_code({none_csize}) == ManifestErrc::size_mismatch);
    File zlib = f;
    zlib.chunks[0].comp = ChunkCompression::zlib;
    zlib.chunks[0].csize = max_zlib_csize(4) + 1;
    CHECK(make_code({zlib}) == ManifestErrc::size_mismatch);
    zlib.chunks[0].csize = max_zlib_csize(4);
    CHECK(make_manifest(Unit{UnitKind::depot, "u"}, {zlib}).has_value());

    // Chunki GOG do około 20 MiB są dopuszczalne; ponad 32 MiB nie.
    File big;
    big.path = "big.bin";
    big.chunks = {Chunk{sha("x"), 0, 20'969'016, 16'986'707, ChunkCompression::zlib}};
    big.size = 20'969'016;
    CHECK(make_manifest(Unit{UnitKind::depot, "u"}, {big}).has_value());
    big.chunks[0].size = kMaxChunkSize + 1;
    big.chunks[0].csize = kMaxChunkSize + 1;
    big.chunks[0].comp = ChunkCompression::none;
    big.size = kMaxChunkSize + 1;
    CHECK(make_code({big}) == ManifestErrc::limit_exceeded);
}

TEST_CASE("Manifest R4-12: ponad 1 mln plikow to limit_exceeded", "[fast][manifest]") {
    CHECK(make_code(std::vector<File>(kMaxFiles + 1)) == ManifestErrc::limit_exceeded);
}

TEST_CASE("Manifest: plik pusty musi miec SHA-256 pustego ciagu", "[fast][manifest]") {
    CHECK(make_manifest(Unit{UnitKind::depot, "u"}, {file_of("empty.txt", {})}).has_value());
    File e = file_of("empty.txt", {});
    e.sha256 = sha("x");
    CHECK(make_code({e}) == ManifestErrc::hash_mismatch);
}

TEST_CASE("Manifest: format, wersja, pola spoza schematu i wartosci domyslne", "[fast][manifest]") {
    const std::string good = serialize(manifest_of({file_of("a.txt", {"1"})}));
    REQUIRE(parse_manifest(good).has_value());
    auto replaced = [&](std::string_view from, std::string_view to) {
        std::string s = good;
        const auto pos = s.find(from);
        REQUIRE(pos != std::string::npos);
        s.replace(pos, from.size(), to);
        return s;
    };
    CHECK(code_of(parse_manifest(replaced("\"es-manifest\"", "\"es-manifesto\""))) ==
          ManifestErrc::unsupported_format);
    CHECK(code_of(parse_manifest(replaced("\"version\":1", "\"version\":2"))) ==
          ManifestErrc::unsupported_format);
    CHECK(code_of(parse_manifest(replaced("\"kind\":\"depot\"", "\"kind\":\"disk\""))) ==
          ManifestErrc::unsupported_format);
    CHECK(code_of(parse_manifest(replaced("\"path\":\"a.txt\"", "\"flags\":[],\"path\":\"a.txt\""))) ==
          ManifestErrc::non_canonical);  // pusta tablica zamiast pominięcia
    CHECK(code_of(parse_manifest(replaced("\"path\":\"a.txt\"", "\"path\":\"a.txt\",\"pathx\":1"))) ==
          ManifestErrc::non_canonical);  // pole spoza schematu
    CHECK(code_of(parse_manifest(replaced("\"size\":1}", "\"size\":2}"))) == ManifestErrc::size_mismatch);
    // Hex wielkimi literami: niekanoniczne.
    const auto pos = good.find("\"sha256\":\"") + 10;
    std::string upper = good;
    upper[pos] = static_cast<char>(std::toupper(static_cast<unsigned char>(upper[pos])));
    if (upper != good) {
        CHECK(code_of(parse_manifest(upper)) == ManifestErrc::non_canonical);
    }
}

TEST_CASE("Indeks: zapis, odczyt i podpis zachowany bajt w bajt", "[fast][index]") {
    const EsManifest m = manifest_of({file_of("a.txt", {"1"})});
    EsIndex x = sample_index(m);
    REQUIRE(validate(x).has_value());
    const std::string bytes = serialize(x);
    const auto back = parse_index(bytes);
    REQUIRE(back.has_value());
    CHECK(*back == x);

    x.signature = boost::json::object{{"alg", "ed25519"}, {"sig", "abc"}};
    const std::string signed_bytes = serialize(x);
    const auto signed_back = parse_index(signed_bytes);
    REQUIRE(signed_back.has_value());
    CHECK(serialize(*signed_back) == signed_bytes);
}

TEST_CASE("Indeks: wyrazenia id pakietow C-24", "[fast][index]") {
    using es::api::PackageKind;
    CHECK(valid_package_id(PackageKind::gog_game, "gog:1207664663"));
    CHECK_FALSE(valid_package_id(PackageKind::gog_game, "gog:12a"));
    CHECK_FALSE(valid_package_id(PackageKind::gog_game, "gogx:1"));
    CHECK(valid_package_id(PackageKind::gog_redist, "gogr:MSVC2017_x64"));
    CHECK_FALSE(valid_package_id(PackageKind::gog_redist, "gogr:MSVC 2017"));
    CHECK(valid_package_id(PackageKind::emulator, "emu:retroarch:stable"));
    CHECK_FALSE(valid_package_id(PackageKind::emulator, "emu:RetroArch:stable"));
    CHECK(valid_package_id(PackageKind::emu_core, "core:snes9x:nightly"));
    CHECK(valid_package_id(PackageKind::client_app, "client:windows"));
    CHECK_FALSE(valid_package_id(PackageKind::client_app, "client:linux"));
}

TEST_CASE("Indeks: walidacja jednostek, katalogu i zaleznosci", "[fast][index]") {
    const EsManifest m = manifest_of({file_of("a.txt", {"1"})});
    EsIndex x = sample_index(m);
    EsIndex dir = x;
    dir.install_dir = "Games/Witcher";
    CHECK(code_of(validate(dir)) == ManifestErrc::invalid_path);
    EsIndex pkg = x;
    pkg.package_id = "gog:abc";
    CHECK(code_of(validate(pkg)) == ManifestErrc::unsupported_format);
    EsIndex lang = x;
    lang.units[0].languages = {"pl-PL", "en-US"};
    CHECK(code_of(validate(lang)) == ManifestErrc::non_canonical);
    EsIndex dup = x;
    dup.units.push_back(dup.units[0]);
    CHECK(code_of(validate(dup)) == ManifestErrc::non_canonical);
    EsIndex req = x;
    req.requires_ = {"gogr:B", "gogr:A"};
    CHECK(code_of(validate(req)) == ManifestErrc::non_canonical);
    EsIndex none = x;
    none.units.clear();
    CHECK(code_of(validate(none)) == ManifestErrc::limit_exceeded);
}

TEST_CASE("Indeks R3-02: manifest niezgodny z wpisem jednostki jest odrzucony", "[fast][index]") {
    const EsManifest m = manifest_of({file_of("a.txt", {"1"})}, "depot-base");
    const std::string bytes = serialize(m);
    const EsIndex x = sample_index(m);
    REQUIRE(check_manifest_for_unit(x, "depot-base", bytes).has_value());
    CHECK(code_of(check_manifest_for_unit(x, "inny", bytes)) == ManifestErrc::hash_mismatch);

    const EsManifest other = manifest_of({file_of("a.txt", {"2"})}, "depot-base");
    CHECK(code_of(check_manifest_for_unit(x, "depot-base", serialize(other))) == ManifestErrc::hash_mismatch);

    // Ten sam hash bajtów, ale wpis jednostki pod innym kluczem: unit.key niezgodny.
    EsIndex renamed = x;
    renamed.units[0].key = "depot-other";
    CHECK(code_of(check_manifest_for_unit(renamed, "depot-other", bytes)) == ManifestErrc::hash_mismatch);
    EsIndex sizes = x;
    sizes.units[0].size += 1;
    CHECK(code_of(check_manifest_for_unit(sizes, "depot-base", bytes)) == ManifestErrc::size_mismatch);

    CHECK(check_index_package(x, "gog:1207664663").has_value());
    CHECK(code_of(check_index_package(x, "gog:1")) == ManifestErrc::hash_mismatch);
}

TEST_CASE("Manifest: duzy manifest (2 tys. plikow) przechodzi zapis i odczyt bez zmian", "[fast][manifest]") {
    // Poprawność dla dużego wejścia; wydajność mierzy ukryty test [perf] w Release (próg czasu w CI z ASan
    // jest zawodny: runner bywa kilka razy wolniejszy niż komputer deweloperski).
    std::vector<File> files;
    files.reserve(2'000);
    for (std::size_t i = 0; i < 2'000; ++i) {
        File f;
        f.path = "data/d" + std::to_string(i % 97) + "/f" + std::to_string(i) + ".bin";
        f.chunks = {Chunk{sha(std::to_string(i)), 0, 1000 + i, 500 + i, ChunkCompression::zlib}};
        f.size = 1000 + i;
        f.sha256 = sha(std::to_string(i));
        files.push_back(std::move(f));
    }
    const EsManifest m = manifest_of(std::move(files));
    const std::string bytes = serialize(m);
    const auto back = parse_manifest(bytes);
    REQUIRE(back.has_value());
    CHECK(*back == m);
}

// Pomiar ręczny (ukryty, CI go nie uruchamia): skala MaSzyny, 74 tys. plików.
// Uruchomienie: es_manifest_tests.exe "[perf]" -s  (w presecie Release).
TEST_CASE("Manifest: pomiar skali MaSzyny 74 tys. plikow", "[.][perf]") {
    std::vector<File> files;
    files.reserve(74'000);
    for (std::size_t i = 0; i < 74'000; ++i) {
        File f;
        f.path = "data/d" + std::to_string(i % 97) + "/f" + std::to_string(i) + ".bin";
        f.chunks = {Chunk{sha(std::to_string(i)), 0, 1000 + i, 500 + i, ChunkCompression::zlib}};
        f.size = 1000 + i;
        f.sha256 = sha(std::to_string(i));
        files.push_back(std::move(f));
    }
    const auto t0 = std::chrono::steady_clock::now();
    const EsManifest m = manifest_of(std::move(files));
    const auto t1 = std::chrono::steady_clock::now();
    const std::string bytes = serialize(m);
    const auto t2 = std::chrono::steady_clock::now();
    const auto back = parse_manifest(bytes);
    const auto t3 = std::chrono::steady_clock::now();
    REQUIRE(back.has_value());
    const auto ms = [](auto a, auto b) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count();
    };
    WARN("rozmiar " << bytes.size() << " B; budowa " << ms(t0, t1) << " ms, zapis " << ms(t1, t2)
                    << " ms, odczyt " << ms(t2, t3) << " ms");
}

// R4-12 (decyzja 2026-12-07): manifest z limitem plików (1 mln) blisko limitu dokumentu 256 MiB; szczyt
// pamięci prywatnej procesu w trakcie parsowania (próbkowany co 1 ms) w budżecie ~1,5 GB, bez parsera
// strumieniowego. Release lokalnie: 237 MiB → +1561 MiB; próg 1,6 GiB z zapasem na różnice maszyn.
TEST_CASE("Manifest R4-12: 1 mln plikow blisko 256 MiB, szczyt pamieci przy parsowaniu", "[budget]") {
    std::string bytes;
    {
        std::vector<File> files;
        for (std::size_t i = 0; i < kMaxFiles; ++i) {
            File f;
            f.path = "d" + std::to_string(i % 97) + "/f" + std::to_string(i);
            f.chunks = {Chunk{sha(std::to_string(i)), 0, 1000, 500, ChunkCompression::zlib}};
            f.size = 1000;
            f.sha256 = sha(std::to_string(i));
            files.push_back(std::move(f));
        }
        bytes = serialize(manifest_of(std::move(files)));
    }
    REQUIRE(bytes.size() <= kMaxDocumentBytes);
    const std::size_t before = private_bytes();
    std::atomic<bool> done{false};
    std::size_t peak = before;
    std::thread sampler([&] {
        while (!done.load()) {
            peak = std::max(peak, private_bytes());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    {
        const auto back = parse_manifest(bytes);
        CHECK(back.has_value());
    }
    done = true;
    sampler.join();
    WARN("R4-12: manifest " << (bytes.size() >> 20U) << " MiB, szczyt przy parsowaniu +"
                            << ((peak - before) >> 20U) << " MiB");
    CHECK(peak - before <= std::size_t{1638} << 20U);  // 1,6 GiB
}
