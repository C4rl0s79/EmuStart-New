// R3-01: kanoniczny JSON (es-manifest-v1 §2).
#include "es/manifest/canonical.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace es::manifest;

namespace {

ManifestErrc code_of(std::string_view bytes) {
    const auto r = parse_canonical(bytes);
    REQUIRE_FALSE(r.has_value());
    return r.error().code;
}

}  // namespace

TEST_CASE("Kanoniczny JSON: poprawny dokument przechodzi i zapisuje sie identycznie", "[fast][canonical]") {
    for (const char* doc :
         {R"({"a":1,"b":[true,false,"x"],"c":{"d":"\"\\"}})", R"([])", R"({})", R"("tekst")",
          R"(9007199254740991)", "{\"pl\":\"za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87\"}"}) {
        INFO(doc);
        const auto v = parse_canonical(doc);
        REQUIRE(v.has_value());
        const auto again = to_canonical(*v);
        REQUIRE(again.has_value());
        CHECK(*again == doc);
    }
}

TEST_CASE("Kanoniczny JSON R3-01: kazde odstepstwo to non_canonical", "[fast][canonical]") {
    const char* cases[] = {
        R"({"a":1,"a":2})",           // duplikat klucza
        R"({"a":9007199254740992})",  // 2^53
        R"({"a":-0})",                // -0
        R"({"a":-1})",                // liczba ujemna
        R"({"a":01})",                // wiodące zero (niepoprawny JSON)
        R"({"a":1.0})",               // ułamek
        R"({"a":1e2})",               // wykładnik
        R"({"a":null})",              // null zamiast pominięcia
        R"({"b":1,"a":2})",           // kolejność kluczy
        R"({ "a":1})",                // biały znak
        "{\"a\":1}\n",                // biały znak na końcu
        "{\"a\":\"\\u0041\"}",        // escape inny niż cudzysłów i ukośnik (MSVC rozwija UCN także w R"()")
        R"({"a":"\/"})",              // escape ukośnika
        R"({"a":"\n"})",              // znak sterujący
        "\xEF\xBB\xBF{}",             // BOM
        "{\"a\":\"e\xCC\x81\"}",      // e + łącznik akcentu: nie NFC
        R"({"a":1,})",                // przecinek na końcu
        R"({"a":1)",                  // ucięty
        "",                           // pusty
    };
    for (const char* doc : cases) {
        INFO(doc);
        CHECK(code_of(doc) == ManifestErrc::non_canonical);
    }
}

TEST_CASE("Kanoniczny JSON R3-01: glebokosc ponad 32 i dokument ponad 256 MiB to limit_exceeded",
          "[fast][canonical]") {
    std::string deep32(31, '[');
    deep32 += std::string(31, ']');
    CHECK(parse_canonical(deep32).has_value());
    std::string deep33(33, '[');
    deep33 += std::string(33, ']');
    CHECK(code_of(deep33) == ManifestErrc::limit_exceeded);

    std::string huge = "\"";
    huge.append(kMaxDocumentBytes, 'a');
    huge += "\"";
    CHECK(code_of(huge) == ManifestErrc::limit_exceeded);
}

TEST_CASE("Kanoniczny JSON: NFC i UTF-8", "[fast][canonical]") {
    CHECK(is_nfc("zażółć"));
    CHECK(is_nfc("\xC3\xA9"));         // é jako jeden punkt kodowy
    CHECK_FALSE(is_nfc("e\xCC\x81"));  // e + U+0301
    CHECK_FALSE(is_nfc("\xC3"));       // ucięte UTF-8
    CHECK(is_nfc(""));
}

TEST_CASE("Kanoniczny JSON: to_nfc składa znaki rozłożone (5c-28)", "[fast][canonical]") {
    // Mapa Heroes III: HotA od GOG: „i” + U+0302 → „î”.
    CHECK(to_nfc("Le Mai\xCC\x82tre.h3m") == std::optional<std::string>("Le Ma\xC3\xAEtre.h3m"));
    CHECK(to_nfc("e\xCC\x81") == std::optional<std::string>("\xC3\xA9"));
    CHECK(to_nfc("plik.txt") == std::optional<std::string>("plik.txt"));
    CHECK(to_nfc("zażółć") == std::optional<std::string>("zażółć"));
    CHECK_FALSE(to_nfc("\xC3").has_value());  // ucięte UTF-8
    CHECK(is_nfc(*to_nfc("A\xCC\x8A\xCC\x81")));
}

TEST_CASE("Kanoniczny JSON: zapis sortuje klucze bajtowo i odrzuca null", "[fast][canonical]") {
    boost::json::object o{{"b", 1}, {"a", "x"}, {"B", 2}, {"\xC5\xBC", 3}};
    const auto bytes = to_canonical(o);
    REQUIRE(bytes.has_value());
    CHECK(*bytes == "{\"B\":2,\"a\":\"x\",\"b\":1,\"\xC5\xBC\":3}");
    CHECK_FALSE(to_canonical(boost::json::object{{"a", nullptr}}).has_value());
    CHECK_FALSE(to_canonical(boost::json::value(1.5)).has_value());
}
