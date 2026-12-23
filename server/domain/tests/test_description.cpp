// Sanityzator opisów (ADR 0012, T-63, R3-16): wektory OWASP XSS, struktura bloków, encje, limity, odwołania.
#include "es/srv/domain/description.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace es::srv::domain;
namespace api = es::api;
using api::DescriptionBlock;
using api::DescriptionBlockType;
using api::DescriptionSpan;

namespace {

std::string all_text(const std::vector<DescriptionBlock>& blocks) {
    std::string out;
    for (const auto& b : blocks) {
        for (const auto& s : b.spans) {
            out += s.t;
        }
        out += '|';
    }
    return out;
}

// Wynik zawsze spełnia kontrakt `DescriptionBlocks` (to samo sprawdza klient).
void check_contract(const std::vector<DescriptionBlock>& blocks) {
    const auto parsed = api::parse_description_blocks(api::to_json(blocks));
    INFO(api::to_json(blocks));
    REQUIRE(parsed.has_value());
    CHECK(*parsed == blocks);
}

}  // namespace

TEST_CASE("Sanityzator R3-16: wektory OWASP nie zostawiaja kodu, atrybutow ani adresow",
          "[fast][description]") {
    const char* vectors[] = {
        "<script>alert(1)</script>ok",
        "<SCRIPT SRC=http://x/xss.js></SCRIPT>ok",
        "<IMG SRC=\"javascript:alert('XSS');\">ok",
        "<IMG SRC=javascript:alert(&quot;XSS&quot;)>ok",
        "<a href=\"javascript:alert(1)\">ok</a>",
        "<a href=\"&#106;avascript:alert(1)\">ok</a>",
        "<img src=x onerror=alert(1)>ok",
        "<body onload=alert(1)>ok",
        "<iframe src=\"javascript:alert(1)\"></iframe>ok",
        "<style>@import'javascript:alert(1)';</style>ok",
        "<div style=\"background:url(javascript:alert(1))\">ok</div>",
        "<!--<script>alert(1)</script>-->ok",
        "<object data=\"javascript:alert(1)\"></object>ok",
        "<embed src=\"javascript:alert(1)\">ok",
        "<math><mi xlink:href=\"javascript:alert(1)\">x</mi></math>ok",
        "<template><script>alert(1)</script></template>ok",
        "<p>ok<p onclick=\"alert(1)\">",
        "<<script>alert(1)//<</script>ok",
        "<img \"\"\"><script>alert(1)</script>\">",
        "<svg/onload=alert(1)>",
        "<noscript><p title=\"</noscript><img src=x onerror=alert(1)>\">",
        "<TABLE BACKGROUND=\"javascript:alert(1)\"><TD>ok</TD></TABLE>",
        "<scr\0ipt>alert(1)</scr\0ipt>",
        "<font color=red size=7>ok</font><span style=\"x\">",
        "<x onmouseover=alert(1)>ok",
        "<isindex action=javascript:alert(1) type=submit value=x>ok",
    };
    for (const char* v : vectors) {
        INFO(v);
        const auto blocks = sanitize_description(v);
        check_contract(blocks);
        const std::string text = all_text(blocks);
        CHECK(text.find("alert") == std::string::npos);
        CHECK(text.find("javascript") == std::string::npos);
        CHECK(text.find("http:") == std::string::npos);
        CHECK(text.find("onerror") == std::string::npos);
    }
    // Tekst przed i po niebezpiecznym elemencie zostaje.
    CHECK(all_text(sanitize_description("a<script>x</script>b")) == "ab|");
    CHECK(all_text(sanitize_description("<a href=\"https://evil\">Link</a> tekst")) == "Link tekst|");
}

TEST_CASE("Sanityzator: akapity, naglowki, listy, pogrubienie i kursywa", "[fast][description]") {
    const auto blocks = sanitize_description(
        "<h2>Tytuł</h2><p>Ala <b>ma</b> <i>kota</i> i <strong><em>psa</em></strong></p>"
        "<ul><li>jeden</li><li>dwa <b>trzy</b></li></ul>po liście<br>nowa linia");
    check_contract(blocks);
    const std::vector<DescriptionBlock> expected{
        {DescriptionBlockType::heading, {{"Tytuł", false, false}}},
        {DescriptionBlockType::paragraph,
         {{"Ala ", false, false},
          {"ma ", true, false},  // spacja przed zmianą stylu zostaje w poprzednim spanie
          {"kota ", false, true},
          {"i ", false, false},
          {"psa", true, true}}},
        {DescriptionBlockType::list_item, {{"jeden", false, false}}},
        {DescriptionBlockType::list_item, {{"dwa ", false, false}, {"trzy", true, false}}},
        {DescriptionBlockType::paragraph, {{"po liście\nnowa linia", false, false}}},
    };
    CHECK(blocks == expected);
}

TEST_CASE("Sanityzator 5c-17: <br> to nowa linia akapitu, <br><br> nowy akapit (lista Zawiera: z GOG)",
          "[fast][description]") {
    const auto blocks = sanitize_description(
        "<i>Zawiera:<br>\n- gra <br>\n- DLC <br></i>\n \n<br><br>\n<i>Gra</i> to gra.<br>");
    check_contract(blocks);
    const std::vector<DescriptionBlock> expected{
        {DescriptionBlockType::paragraph, {{"Zawiera:\n- gra\n- DLC", false, true}}},
        {DescriptionBlockType::paragraph, {{"Gra ", false, true}, {"to gra.", false, false}}},
    };
    CHECK(blocks == expected);
}

TEST_CASE("Sanityzator: encje, biale znaki, znaki sterujace i niepoprawny UTF-8", "[fast][description]") {
    CHECK(all_text(sanitize_description("  a \n\t b&nbsp;&nbsp;c  ")) == "a b c|");
    CHECK(all_text(sanitize_description("&lt;b&gt; &amp; &#65;&#x42; &hellip; &nieznana; &#0; &#xD800;")) ==
          "<b> & AB \xE2\x80\xA6 &nieznana; \xEF\xBF\xBD \xEF\xBF\xBD|");
    CHECK(all_text(sanitize_description("a\x01"
                                        "b\x7F"
                                        "c\xE2\x80\xAE"
                                        "d")) == "abcd|");
    CHECK(all_text(sanitize_description("x\xC3(y\xF0\x9F\x98\x80")) == "x\xEF\xBF\xBD(y\xF0\x9F\x98\x80|");
    CHECK(all_text(sanitize_description("a < b > c")) == "a < b > c|");
    // Pusta linia w tekście bez znaczników dzieli akapity (ręczny opis).
    CHECK(all_text(sanitize_description("pierwszy\r\n\r\ndrugi\nwiersz")) == "pierwszy|drugi wiersz|");
    // Niezamknięty znacznik: reszta wejścia nie jest tekstem.
    CHECK(all_text(sanitize_description("tekst <b onclick=\"x")) == "tekst|");
    CHECK(sanitize_description("").empty());
    CHECK(sanitize_description("<p> </p><br><b></b>").empty());
}

TEST_CASE("Sanityzator: limity kontraktu przez podzial, nadmiar blokow obciety", "[fast][description]") {
    const auto long_span = sanitize_description(std::string(5000, 'a'));
    check_contract(long_span);
    REQUIRE(long_span.size() == 1);
    REQUIRE(long_span[0].spans.size() == 2);
    CHECK(long_span[0].spans[0].t.size() == api::kMaxSpanChars);

    std::string many_styles;
    for (int i = 0; i < 70; ++i) {
        many_styles += (i % 2 == 0) ? "<b>x</b>" : "y";
    }
    const auto split = sanitize_description(many_styles);
    check_contract(split);
    REQUIRE(split.size() == 2);
    CHECK(split[0].spans.size() == api::kMaxDescriptionSpans);

    std::string paragraphs;
    for (int i = 0; i < 600; ++i) {
        paragraphs += "<p>p</p>";
    }
    const auto capped = sanitize_description(paragraphs);
    check_contract(capped);
    CHECK(capped.size() == api::kMaxDescriptionBlocks);
}

TEST_CASE("Klucze opisu GOG: cale pole albo caly blok, 6-12 cyfr", "[fast][description]") {
    CHECK(find_reference("  product_description_1207664663 ") == DescriptionRef{false, "1207664663"});
    CHECK(find_reference("product_feature_123456") == DescriptionRef{true, "123456"});
    for (const char* no : {"product_description_12345", "product_description_1234567890123",
                           "Product Description 123456", "product_description_123456 i więcej",
                           "Opis: product_description_123456", "product_description_"}) {
        INFO(no);
        CHECK_FALSE(find_reference(no).has_value());
    }
    const auto blocks = sanitize_description("<p>Wstęp</p><ul><li>product_feature_1207664663</li></ul>");
    CHECK(find_reference(blocks) == DescriptionRef{true, "1207664663"});

    const std::string html = "<p>A</p>product_description_12\n<li>product_feature_1207664663</li>product_x_1";
    const auto keys = find_keys(html);
    REQUIRE(keys.size() == 2);
    CHECK(keys[0].ref == DescriptionRef{false, "12"});
    CHECK(html.substr(keys[0].pos, keys[0].len) == "product_description_12");
    CHECK(html.substr(keys[1].pos, keys[1].len) == "product_feature_1207664663");
    CHECK(source_rank(api::DescriptionSource::manual) < source_rank(api::DescriptionSource::gog));
    CHECK(source_rank(api::DescriptionSource::steam) < source_rank(api::DescriptionSource::launchbox));
    CHECK(source_rank(api::DescriptionSource::launchbox) < source_rank(api::DescriptionSource::igdb));
    CHECK(source_rank(api::DescriptionSource::igdb) < source_rank(api::DescriptionSource::local_file));
}
