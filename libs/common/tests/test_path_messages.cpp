// Komunikaty bledow safe_rel nie moga zawierac surowych danych niezaufanych (wstrzykiwanie do logow).

#include "es/common/path.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using es::common::safe_rel;

namespace {

std::string message_for(const std::string& input) {
    auto r = safe_rel(input);
    REQUIRE_FALSE(r.has_value());
    return r.error().message;
}

bool has_raw_control(const std::string& s) {
    for (const char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE("safe_rel: komunikat bez surowych znakow sterujacych", "[fast][path][messages]") {
    const std::string msg = message_for("a\nFAKE LOG LINE\x1b[31m/..");
    CHECK_FALSE(has_raw_control(msg));
    CHECK(msg.find("\\x0a") != std::string::npos);
    CHECK(msg.find("\\x1b") != std::string::npos);
    CHECK_FALSE(has_raw_control(message_for(std::string("x\0y/..", 6))));
    CHECK_FALSE(has_raw_control(message_for("a\r\n..")));
    CHECK_FALSE(has_raw_control(message_for("a\x7f/..")));
}

TEST_CASE("safe_rel: niepoprawne UTF-8 nie jest cytowane w komunikacie", "[fast][path][messages]") {
    for (const std::string& input :
         {std::string("a/../\xC3\xA9\xC3"), std::string("..\xFF\xFE"), std::string("\xC0\xAF")}) {
        const std::string msg = message_for(input);
        CHECK(msg.find('\xFF') == std::string::npos);
        CHECK(msg.find('\xFE') == std::string::npos);
        CHECK(msg.find('\xC0') == std::string::npos);
        CHECK(msg.find("\xC3\xA9") == std::string::npos);
    }
}

TEST_CASE("safe_rel: przyciecie na granicy punktu kodowego", "[fast][path][messages]") {
    // 40 znakow dwubajtowych (80 bajtow) + ".." : przyciecie nie moze rozciac znaku.
    std::string input;
    for (int i = 0; i < 60; ++i) {
        input += "\xC5\x82";  // U+0142
    }
    input += "/..";
    const std::string msg = message_for(input);
    CHECK(msg.find("...") != std::string::npos);
    CHECK(msg.size() < input.size());
    // Kazdy bajt >= 0x80 w komunikacie musi tworzyc pelna pare U+0142.
    for (std::size_t i = msg.find('"'); i < msg.size(); ++i) {
        if (static_cast<unsigned char>(msg[i]) == 0xC5) {
            REQUIRE(i + 1 < msg.size());
            CHECK(static_cast<unsigned char>(msg[i + 1]) == 0x82);
            ++i;
        }
    }
}

TEST_CASE("safe_rel: backslash w komunikacie jest zdublowany", "[fast][path][messages]") {
    const std::string msg = message_for("a\\..\\b");
    CHECK(msg.find("a\\\\..\\\\b") != std::string::npos);
}
