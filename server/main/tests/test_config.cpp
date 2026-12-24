// Plik konfiguracyjny es-server (ADR 0007): ścisły parser, nasłuch publiczny tylko z pliku.
#include "es/srv/main/config.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace es::srv::main;

namespace {

const std::string kDir = R"("C:\\EmuStartServer")";

std::string config(const std::string& extra = {}) {
    return R"({"data_dir":)" + kDir + R"(,"hosts":["EmuStart.lan","192.168.1.10"],)" +
           R"("private":[{"address":"192.168.1.10","port":8443}])" + extra + "}";
}

std::string error_of(const std::string& json) {
    const auto r = parse_config(json);
    REQUIRE_FALSE(r.has_value());
    return r.error();
}

}  // namespace

TEST_CASE("Konfiguracja: poprawny plik, nasluch publiczny domyslnie wylaczony", "[fast][config]") {
    const auto cfg = parse_config(config()).value();
    CHECK(cfg.data_dir == std::filesystem::path("C:\\EmuStartServer"));
    CHECK(cfg.name == "EmuStart");
    CHECK(cfg.hosts == std::vector<std::string>{"emustart.lan", "192.168.1.10"});  // małe litery
    CHECK(cfg.private_listeners == std::vector<ListenAddress>{{"192.168.1.10", 8443}});
    CHECK_FALSE(cfg.public_listener.has_value());
    CHECK_FALSE(cfg.allow_public_enroll);

    const auto pub =
        parse_config(config(R"(,"name":"Dom","public":{"enabled":true,"port":8444,"allow_enroll":true})"))
            .value();
    CHECK(pub.name == "Dom");
    REQUIRE(pub.public_listener.has_value());
    CHECK(*pub.public_listener == ListenAddress{"0.0.0.0", 8444});
    CHECK(pub.allow_public_enroll);
    CHECK_FALSE(parse_config(config(R"(,"public":{"enabled":false,"port":8444})")).value().public_listener);
    CHECK(parse_config(config(R"(,"public":{"enabled":true,"port":8742,"tunnel_host":"Gry.Example.org"})"))
              .value()
              .tunnel_host == "gry.example.org");
    CHECK_FALSE(parse_config(config(R"(,"public":{"tunnel_host":"gry.example.org:443"})")).has_value());
    CHECK_FALSE(parse_config(config(R"(,"public":{"tunnel_host":"localhost"})")).has_value());
    CHECK(parse_config("\xEF\xBB\xBF" + config()).has_value());  // BOM UTF-8 (Notatnik, PowerShell 5.1)
}

TEST_CASE("Konfiguracja: data_dir z polskimi znakami czytany jako UTF-8", "[fast][config]") {
    // JSON: "C:\\Biblioteka gier\\Łódź" (ukośniki w JSON podwojone, „Łódź” w bajtach UTF-8).
    const std::string pl = R"(C:\\Biblioteka gier\\)" + std::string("\xC5\x81\xC3\xB3") + "d" + "\xC5\xBA";
    const auto cfg =
        parse_config(R"({"data_dir":")" + pl +
                     R"(","hosts":["a.lan"],"private":[{"address":"192.168.1.10","port":8443}]})")
            .value();
    CHECK(cfg.data_dir == std::filesystem::path(L"C:\\Biblioteka gier\\\u0141\u00f3d\u017a"));
}

TEST_CASE("Konfiguracja 5d-23: db_dir opcjonalny, tylko sciezka bezwzgledna", "[fast][config]") {
    const auto none = parse_config(config());
    REQUIRE(none.has_value());
    CHECK_FALSE(none->db_dir.has_value());
    const auto with = parse_config(config(R"(,"db_dir":"E:\\ES_DB")"));
    REQUIRE(with.has_value());
    REQUIRE(with->db_dir.has_value());
    CHECK(with->db_dir->is_absolute());
    CHECK(error_of(config(R"(,"db_dir":"baza")")).starts_with("db_dir"));
}

TEST_CASE("Konfiguracja: bledy z nazwa pola", "[fast][config]") {
    CHECK(
        error_of(R"({"hosts":["a"],"private":[{"address":"127.0.0.1","port":1}]})").starts_with("data_dir"));
    CHECK(error_of(R"({"data_dir":"dane","hosts":["a"],"private":[{"address":"127.0.0.1","port":1}]})")
              .starts_with("data_dir"));
    CHECK(error_of(R"({"data_dir":)" + kDir + R"(,"hosts":["a"],"private":[{"address":"0.0.0.0","port":1}]})")
              .starts_with("private[0].address"));
    CHECK(error_of(R"({"data_dir":)" + kDir + R"(,"hosts":["a"],"private":[{"address":"::","port":1}]})")
              .starts_with("private[0].address"));
    CHECK(
        error_of(R"({"data_dir":)" + kDir + R"(,"hosts":["a"],"private":[{"address":"10.0.0.1","port":0}]})")
            .starts_with("private[0].port"));
    CHECK(error_of(R"({"data_dir":)" + kDir +
                   R"(,"hosts":["a"],"private":[{"address":"10.0.0.1","port":70000}]})")
              .starts_with("private[0].port"));
    CHECK(error_of(config(R"(,"admin_port":1)")).starts_with("admin_port"));
    CHECK(
        error_of(config(R"(,"public":{"enabled":true,"port":8444,"upnp":true})")).starts_with("public.upnp"));
    CHECK(error_of(R"({"data_dir":)" + kDir +
                   R"(,"hosts":["a b"],"private":[{"address":"10.0.0.1","port":1}]})")
              .starts_with("hosts[0]"));
    CHECK(error_of(R"({"data_dir":)" + kDir + R"(,"hosts":[],"private":[{"address":"10.0.0.1","port":1}]})")
              .starts_with("hosts"));
    CHECK(error_of("{").starts_with("niepoprawny JSON"));
}

TEST_CASE("Konfiguracja 7-15: zmiana adresu w panelu rusza tylko private[0] i hosts", "[fast][server]") {
    const std::string text =
        "\xEF\xBB\xBF"
        R"({"data_dir":"C:/dane","hosts":["127.0.0.1","localhost"],)"
        R"("private":[{"address":"127.0.0.1","port":8443},{"address":"10.0.0.5","port":8443}],)"
        R"("public":{"enabled":true,"port":9000}})";
    const auto next = with_private_address(text, {"192.168.1.10", 9443});
    REQUIRE(next.has_value());
    const auto cfg = parse_config(*next).value();
    CHECK(cfg.private_listeners == std::vector<ListenAddress>{{"192.168.1.10", 9443}, {"10.0.0.5", 8443}});
    CHECK(cfg.hosts == std::vector<std::string>{"192.168.1.10", "127.0.0.1", "localhost"});
    CHECK(cfg.public_listener == parse_config(text).value().public_listener);
    // Kolejna zmiana: poprzedni adres znika z `hosts`, nie dokłada się.
    const auto again = parse_config(with_private_address(*next, {"192.168.1.11", 9443}).value()).value();
    CHECK(again.hosts == std::vector<std::string>{"192.168.1.11", "127.0.0.1", "localhost"});
    CHECK_FALSE(with_private_address(text, {"0.0.0.0", 9443}).has_value());  // T-62
    CHECK_FALSE(with_private_address(text, {"::ffff:0.0.0.0", 9443}).has_value());
    CHECK_FALSE(with_private_address(text, {"abc", 9443}).has_value());
}
