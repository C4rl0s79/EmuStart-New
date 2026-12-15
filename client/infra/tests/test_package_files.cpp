// OffsetFile (T-40: tylko nowy plik), sha256_file i stan pakietów w bazie klienta.
#include "es/cli/infra/client_db.hpp"
#include "es/cli/infra/package_files.hpp"
#include "es/cli/infra/package_store.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <thread>
#include <vector>

using namespace es::cli::infra;
namespace fs = std::filesystem;

namespace {

struct Dir {
    fs::path path = fs::temp_directory_path() / ("es_cli_pkg_test_" + std::to_string(std::random_device{}()));
    Dir() { fs::create_directories(path); }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::vector<std::uint8_t> u8(const std::string& s) {
    return {s.begin(), s.end()};
}

}  // namespace

TEST_CASE("OffsetFile: zapis pod offsetem, rozmiar, istniejacy plik nie jest otwierany", "[fast][client]") {
    const Dir dir;
    const auto file = dir.path / "a.es-part";
    {
        auto f = OffsetFile::create(file);
        REQUIRE(f.has_value());
        REQUIRE(f->write_at(3, u8("def")).has_value());
        REQUIRE(f->write_at(0, u8("abc")).has_value());
        REQUIRE(f->finish(8).has_value());
    }
    std::ifstream in(file, std::ios::binary);
    const std::string got{std::istreambuf_iterator<char>(in), {}};
    CHECK(got == std::string("abcdef") + std::string(2, '\0'));
    CHECK(sha256_file(file).value() == es::crypto::sha256(got));
    CHECK_FALSE(OffsetFile::create(file).has_value());  // CREATE_NEW
    CHECK_FALSE(sha256_file(dir.path / "brak").has_value());
}

// Zgłoszenie P1-1 (2026-12-15): uchwyt bez FILE_FLAG_OVERLAPPED, a pula pobierania pisze chunki z wielu
// wątków. Każdy blok ma inną treść; zapis pod wspólnym wskaźnikiem pliku zamiast offsetu dałby inny plik.
TEST_CASE("OffsetFile: wiele watkow, offsety w losowej kolejnosci, plik zgodny bajt w bajt",
          "[fast][client]") {
    const Dir dir;
    const auto file = dir.path / "rownolegle.es-part";
    constexpr std::size_t kBlocks = 256;
    constexpr std::size_t kBlock = 4099;  // nie wielokrotność sektora: zapisy nie wyrównane
    std::string expected(kBlocks * kBlock, '\0');
    for (std::size_t i = 0; i < expected.size(); ++i) {
        expected[i] = static_cast<char>((i * 131U + i / kBlock * 7U) & 0xFFU);
    }
    std::vector<std::size_t> order(kBlocks);
    for (std::size_t i = 0; i < kBlocks; ++i) {
        order[i] = i;
    }
    std::shuffle(order.begin(), order.end(), std::mt19937{12345});  // stałe ziarno: test powtarzalny
    auto f = OffsetFile::create(file);
    REQUIRE(f.has_value());
    std::atomic<std::size_t> next{0};
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            for (std::size_t k = next++; k < kBlocks; k = next++) {
                const std::size_t at = order[k] * kBlock;
                const auto* data = reinterpret_cast<const std::uint8_t*>(expected.data() + at);  // NOLINT
                if (!f->write_at(at, std::span(data, kBlock))) {
                    ++failures;
                }
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    CHECK(failures == 0);
    REQUIRE(f->finish(expected.size()).has_value());
    std::ifstream in(file, std::ios::binary);
    const std::string got{std::istreambuf_iterator<char>(in), {}};
    CHECK(got.size() == expected.size());
    CHECK(got == expected);
}

TEST_CASE("Przeglad #2 FILE-001: wznowienie nie otwiera pliku z dowiazaniem twardym", "[fast][client]") {
    const Dir dir;
    const auto file = dir.path / "a.es-part";
    REQUIRE(OffsetFile::create(file).has_value());
    CHECK(OffsetFile::open_existing(file).has_value());
    REQUIRE(CreateHardLinkW((dir.path / "obcy.txt").c_str(), file.c_str(), nullptr) != 0);
    CHECK_FALSE(OffsetFile::open_existing(file).has_value());
}

TEST_CASE("Przeglad #2 FILE-002/003/004: manifest - rownolegly zapis, bez plikow tymczasowych, limit odczytu",
          "[fast][client]") {
    const Dir dir;
    const std::string sha(64, 'a');
    const std::string body = "{\"manifest\":1}";
    std::vector<std::thread> writers;
    std::atomic<int> failures{0};
    for (int i = 0; i < 4; ++i) {
        writers.emplace_back([&] {
            for (int k = 0; k < 25; ++k) {
                if (!save_manifest(dir.path, sha, body)) {
                    ++failures;
                }
                if (load_manifest(dir.path, sha, 1000).value_or("") != body) {
                    ++failures;  // czytelnik w trakcie zapisu: bez chwilowych błędów
                }
            }
        });
    }
    for (auto& w : writers) {
        w.join();
    }
    CHECK(failures == 0);
    int files = 0;
    for (const auto& e : fs::directory_iterator(dir.path / "manifests")) {
        CHECK(e.path().extension() == ".json");
        ++files;
    }
    CHECK(files == 1);
    CHECK(load_manifest(dir.path, sha, body.size()).has_value());
    CHECK_FALSE(load_manifest(dir.path, sha, body.size() - 1).has_value());  // ponad limit
    // Uszkodzony (inny rozmiar) manifest zastąpiony przy następnym zapisie.
    std::ofstream(dir.path / "manifests" / (sha + ".json"), std::ios::binary | std::ios::trunc) << "{";
    REQUIRE(save_manifest(dir.path, sha, body).has_value());
    CHECK(load_manifest(dir.path, sha, 1000).value() == body);
}

TEST_CASE("PackageStore: zadanie wznawiane tylko dla tego samego indeksu", "[fast][client]") {
    const Dir dir;
    auto db = open_client_db(dir.path / "client.sqlite").value();
    PackageStore store(db);
    InstalledPackage p{"gog:1", "gog_game", "games/A", {}, {}, "{}", "installing"};
    p.index_sha256[0] = 1;
    const auto job = store.begin(p, 100, 1).value();
    REQUIRE(store.file_done(job, 2, "x").has_value());
    CHECK(store.begin(p, 100, 2).value() == job);
    CHECK(store.done_files(job).value() == std::set<std::int64_t>{2});

    p.index_sha256[0] =
        2;  // inny indeks: nowe zadanie (id może wrócić), gotowe pliki starego usunięte kaskadą
    const auto other = store.begin(p, 100, 3).value();
    CHECK(store.done_files(other).value().empty());

    REQUIRE(store.finish("gog:1", other, 4).has_value());
    CHECK(store.find("gog:1").value()->state == "installed");
    REQUIRE(store.remove("gog:1").has_value());
    CHECK_FALSE(store.find("gog:1").value().has_value());
}
