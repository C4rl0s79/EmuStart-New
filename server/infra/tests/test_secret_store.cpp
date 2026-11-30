// R3-20: sejf sekretów secrets.bin (DPAPI, zapis atomowy).
#include "temp_dir.hpp"

#include "es/srv/infra/secret_store.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

using namespace es::srv::infra;
namespace fs = std::filesystem;

namespace {

SecretStore open_ok(const fs::path& file) {
    auto s = SecretStore::open(file);
    REQUIRE(s.has_value());
    return std::move(*s);
}

std::size_t files_in(const fs::path& dir) {
    return static_cast<std::size_t>(std::distance(fs::directory_iterator(dir), fs::directory_iterator()));
}

}  // namespace

TEST_CASE("Sejf R3-20: zapis i odczyt po ponownym otwarciu", "[fast][secrets]") {
    const testing::TempDir dir;
    const fs::path file = dir.file("secrets.bin");
    {
        SecretStore s = open_ok(file);  // brak pliku = pusty sejf
        CHECK(s.names().empty());
        REQUIRE(s.set("gog.refresh_token", SecretValue("tajny-token-1")).has_value());
        REQUIRE(s.set("user:7:steamgriddb", SecretValue(std::string("bin\0arne", 8))).has_value());
    }
    SecretStore again = open_ok(file);
    CHECK(again.names() == std::vector<std::string>{"gog.refresh_token", "user:7:steamgriddb"});
    CHECK(again.get("gog.refresh_token")->reveal() == "tajny-token-1");
    CHECK(again.get("user:7:steamgriddb")->reveal() == std::string_view("bin\0arne", 8));
    CHECK_FALSE(again.get("brak").has_value());
    REQUIRE(again.erase("gog.refresh_token").has_value());
    CHECK(open_ok(file).names() == std::vector<std::string>{"user:7:steamgriddb"});
}

TEST_CASE("Sejf R3-20: wartosc nie lezy w pliku jawnie", "[fast][secrets]") {
    const testing::TempDir dir;
    const fs::path file = dir.file("secrets.bin");
    SecretStore s = open_ok(file);
    REQUIRE(s.set("gog.refresh_token", SecretValue("KANAREK-sejfu-8c1d")).has_value());
    const std::string bytes = testing::read_file(file);
    CHECK(bytes.find("KANAREK") == std::string::npos);
    CHECK(bytes.find("gog.refresh_token") == std::string::npos);  // nazwy też są w szyfrogramie
}

TEST_CASE("Sejf R3-20: zmieniony bajt szyfrogramu jest odrzucony", "[fast][secrets]") {
    const testing::TempDir dir;
    const fs::path file = dir.file("secrets.bin");
    REQUIRE(open_ok(file).set("a", SecretValue("x")).has_value());
    std::string bytes = testing::read_file(file);
    for (const std::size_t pos : {bytes.size() / 2, bytes.size() - 1}) {
        std::string tampered = bytes;
        tampered[pos] = static_cast<char>(tampered[pos] ^ 0x01);
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(tampered.data(), static_cast<std::streamsize>(tampered.size()));
        }
        const auto r = SecretStore::open(file);
        REQUIRE_FALSE(r.has_value());
        CHECK(r.error().code == SecretErrc::corrupt);
    }
}

TEST_CASE("Sejf R3-20: ten sam sekret zapisany dwa razy daje rozne bajty", "[fast][secrets]") {
    const testing::TempDir dir;
    const fs::path file = dir.file("secrets.bin");
    SecretStore s = open_ok(file);
    REQUIRE(s.set("k", SecretValue("ta-sama-wartosc")).has_value());
    const std::string first = testing::read_file(file);
    REQUIRE(s.set("k", SecretValue("ta-sama-wartosc")).has_value());
    CHECK(testing::read_file(file) != first);
}

TEST_CASE("Sejf R3-20: zapis przerwany przed podmiana zostawia poprzedni plik", "[fast][secrets]") {
    const testing::TempDir dir;
    const fs::path file = dir.file("secrets.bin");
    SecretStore s = open_ok(file);
    REQUIRE(s.set("k", SecretValue("stara")).has_value());
    const std::string before = testing::read_file(file);
    s.before_replace_for_tests = [] { throw std::runtime_error("awaria zasilania"); };
    const auto r = s.set("k", SecretValue("nowa"));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == SecretErrc::io_error);
    CHECK(testing::read_file(file) == before);
    CHECK(files_in(dir.path()) == 1);        // bez pozostałości pliku tymczasowego
    CHECK(s.get("k")->reveal() == "stara");  // stan w pamięci też bez zmian
    CHECK(open_ok(file).get("k")->reveal() == "stara");
}

TEST_CASE("Sejf: niedozwolone nazwy i plik obcego formatu", "[fast][secrets]") {
    const testing::TempDir dir;
    const fs::path file = dir.file("secrets.bin");
    SecretStore s = open_ok(file);
    for (const char* name : {"", "Wielkie", "spacja x", "a/b", "ą"}) {
        INFO(name);
        CHECK(s.set(name, SecretValue("v")).error().code == SecretErrc::invalid_name);
    }
    CHECK(s.set(std::string(129, 'a'), SecretValue("v")).error().code == SecretErrc::invalid_name);
    {
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << "{\"token\":\"jawny\"}";
    }
    CHECK(SecretStore::open(file).error().code == SecretErrc::corrupt);
}

TEST_CASE("Sejf: wartosc jest zerowana po przeniesieniu", "[fast][secrets]") {
    SecretValue a("sekret");
    SecretValue b(std::move(a));
    CHECK(a.empty());  // NOLINT(bugprone-use-after-move): test zachowania po przeniesieniu
    CHECK(b.reveal() == "sekret");
}
