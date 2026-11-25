// Poprawki redakcji po bramkach Etapu 2: flagi i klucze z kropkami, camelCase, JSON w lancuchu, haslo z `@` i
// `/` w URL, samotny CR, bloki PEM, `--password hunter2`. Kazdy przypadek z kanarkiem.

#include "es/common/redact.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>
#include <vector>

using es::common::kRedactedMarker;
using es::common::redact;

namespace {

void require_hidden(std::string_view input, std::string_view canary) {
    const std::string out = redact(input);
    INFO("wejscie: " << std::string(input));
    INFO("wyjscie: " << out);
    CHECK(out.find(canary) == std::string::npos);
    CHECK(out.find(kRedactedMarker) != std::string::npos);
    CHECK(redact(out) == out);
}

}  // namespace

TEST_CASE("redact: flagi i klucze z kropkami", "[fast][redact][fixes]") {
    for (const std::string_view input :
         {"--password=CANARY-X1", "--token=CANARY-X1", "--api-key=CANARY-X1", "--client-secret=CANARY-X1",
          "db.password=CANARY-X1", "spring.datasource.password=CANARY-X1", "auth.token=CANARY-X1",
          "app run --access-token=CANARY-X1 --verbose", "-token=CANARY-X1"}) {
        require_hidden(input, "CANARY-X1");
    }
}

TEST_CASE("redact: flaga z wartoscia po spacji", "[fast][redact][fixes]") {
    require_hidden("tool --password CANARY-X2 --user bob", "CANARY-X2");
    require_hidden("tool --token 'CANARY-X2' --user bob", "CANARY-X2");
    require_hidden("tool --api-key \"CANARY-X2\"", "CANARY-X2");
    const std::string out = redact("tool --password CANARY-X2 --user bob");
    CHECK(out.find("--user bob") != std::string::npos);
    CHECK(redact("tool --verbose --name bob") == "tool --verbose --name bob");
}

TEST_CASE("redact: camelCase i warianty nazw", "[fast][redact][fixes]") {
    for (const std::string_view key :
         {"accessToken", "clientSecret", "privateKey", "secretKey", "authToken", "apiKey", "refreshToken",
          "APIKey", "ClientSecret", "accesstoken", "apikey", "dbPassword", "x.apiKey"}) {
        const std::string input = std::string(key) + "=CANARY-X3&next=1";
        require_hidden(input, "CANARY-X3");
        const std::string json = "{\"" + std::string(key) + "\":\"CANARY-X3\"}";
        require_hidden(json, "CANARY-X3");
    }
}

TEST_CASE("redact: nazwy podobne do sekretnych zostaja", "[fast][redact][fixes]") {
    for (const std::string_view text :
         {"keyboard=us", "tokenizer=bpe", "codec=h264", "barcode=1", "monkey=1", "turkey=2", "passenger=3",
          "error_code=404", "keyframe=5", "tokens_used=7", "secretary=x"}) {
        INFO(std::string(text));
        CHECK(redact(text) == std::string(text));
    }
}

TEST_CASE("redact: JSON zapisany w lancuchu", "[fast][redact][fixes]") {
    require_hidden("{\"body\":\"{\\\"token\\\":\\\"CANARY-X4\\\",\\\"a\\\":1}\"}", "CANARY-X4");
    require_hidden("payload=\"{\\\"password\\\": \\\"CANARY-X4\\\"}\"", "CANARY-X4");
    const std::string out = redact("{\\\"token\\\":\\\"CANARY-X4\\\",\\\"a\\\":1}");
    CHECK(out.find("\\\"a\\\":1") != std::string::npos);
}

TEST_CASE("redact: haslo w URL z @ i /", "[fast][redact][fixes]") {
    require_hidden("https://u:p@ssCANARY-X5@host.example.test/x", "ssCANARY-X5");
    require_hidden("https://u:pa/ssCANARY-X5@host.example.test/x", "ssCANARY-X5");
    require_hidden("https://u:CANARY-X5@host.example.test/x", "CANARY-X5");
    require_hidden("clone ftp://bob:a@b/CANARY-X5@srv:21/dir now", "CANARY-X5");
    const std::string out = redact("https://u:p@ss@host.example.test/x tail");
    CHECK(out.find("@host.example.test/x tail") != std::string::npos);
    CHECK(redact("https://host.example.test/a/b?c=d") == "https://host.example.test/a/b?c=d");
}

TEST_CASE("redact: tabulator po Bearer i Basic", "[fast][redact][fixes]") {
    require_hidden("Bearer\tCANARY-X6-TOKEN", "CANARY-X6");
    require_hidden("Basic \t CANARY-X6-TOKEN", "CANARY-X6");
    require_hidden("bearer\t\tCANARY-X6-TOKEN rest", "CANARY-X6");
}

TEST_CASE("redact: samotny CR to koniec wiersza", "[fast][redact][fixes]") {
    const std::string out = redact("a=1\rtoken=CANARY-X7\rb=2\rpassword=CANARY-X7 x\rc=3");
    CHECK(out.find("CANARY-X7") == std::string::npos);
    CHECK(out.find("a=1\r") == 0);
    CHECK(out.find("\rb=2\r") != std::string::npos);
    CHECK(out.ends_with("\rc=3"));
    const std::string crlf = redact("a=1\r\ntoken=CANARY-X7\r\nb=2\r\n");
    CHECK(crlf.ends_with("b=2\r\n"));
}

TEST_CASE("redact: bloki PEM kluczy prywatnych", "[fast][redact][fixes]") {
    const std::string pem =
        "before=1\n"
        "-----BEGIN RSA PRIVATE KEY-----\n"
        "CANARY-X8-LINE1\n"
        "CANARY-X8-LINE2\n"
        "-----END RSA PRIVATE KEY-----\n"
        "after=2\n";
    const std::string out = redact(pem);
    CHECK(out.find("CANARY-X8") == std::string::npos);
    CHECK(out.find("PRIVATE KEY") == std::string::npos);
    CHECK(out.starts_with("before=1\n"));
    CHECK(out.ends_with("after=2\n"));
    CHECK(redact(out) == out);

    for (const char* kind :
         {"PRIVATE KEY", "ENCRYPTED PRIVATE KEY", "OPENSSH PRIVATE KEY", "EC PRIVATE KEY"}) {
        const std::string block = std::string("-----BEGIN ") + kind + "-----\r\nCANARY-X8\r\n-----END " +
                                  kind + "-----\r\nnext\r\n";
        const std::string o = redact(block);
        INFO(kind);
        CHECK(o.find("CANARY-X8") == std::string::npos);
        CHECK(o.ends_with("next\r\n"));
    }

    // Blok w jednym wierszu i blok bez zakonczenia (obciety log): sekret nie przezywa.
    require_hidden("key: -----BEGIN PRIVATE KEY----- CANARY-X8 -----END PRIVATE KEY----- tail", "CANARY-X8");
    const std::string truncated = redact("-----BEGIN PRIVATE KEY-----\nCANARY-X8\nCANARY-X8b");
    CHECK(truncated.find("CANARY-X8") == std::string::npos);
    // Klucz publiczny i certyfikat nie sa tajne.
    CHECK(redact("-----BEGIN CERTIFICATE-----\nabc\n-----END CERTIFICATE-----\n") ==
          "-----BEGIN CERTIFICATE-----\nabc\n-----END CERTIFICATE-----\n");
}
