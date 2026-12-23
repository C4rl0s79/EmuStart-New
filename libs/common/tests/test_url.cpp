#include "es/common/url.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::common;

TEST_CASE("URL: kodowanie, dekodowanie i parametry zapytania", "[fast][url]") {
    CHECK(url_encode("a b&c=\xC4\x85~") == "a%20b%26c%3D%C4%85~");
    CHECK(url_decode("a%20b+c%C4%85").value() == "a b c\xC4\x85");
    CHECK_FALSE(url_decode("%4").has_value());
    CHECK_FALSE(url_decode("%zz").has_value());
    CHECK(query_param("code=x%2Fy&state=s", "code").value() == "x/y");
    CHECK(query_param("xcode=1&state=s", "state").value() == "s");
    CHECK_FALSE(query_param("xcode=1", "code").has_value());
    CHECK_FALSE(query_param("code=1&code=2", "code").has_value());  // powtórzony
    CHECK_FALSE(query_param("", "code").has_value());
}
