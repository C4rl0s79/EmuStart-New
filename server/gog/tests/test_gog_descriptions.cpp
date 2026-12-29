// Etap 5a-9: opisy GOG (ADR 0012) — GogApi::description / description_v2, próba na żywo formatu odwołań
// „Product Description N” na posiadanych grach (tylko liczby i id, bez treści opisów).
#include "fake_gog.hpp"

#include "es/imgdec/image_decoder.hpp"
#include "es/net/public_https.hpp"
#include "es/srv/domain/description.hpp"
#include "es/srv/gog/gog_api.hpp"
#include "es/srv/gog/gog_library.hpp"
#include "es/srv/gog/gog_sync.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/media_store.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include <string>
#include <vector>

using namespace es_gog_test;

namespace {

const std::string kDescUrl = "https://api.gog.com/products/10?expand=description&locale=en-US";
const std::string kV2Url = "https://api.gog.com/v2/games/10?locale=pl-PL";

struct Fixture {
    Dir dir;
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    FakeGog gog;
    GogTransport transport = [this](const es::net::PublicRequest& r) { return gog(r); };
    GogAuth auth{db, secrets, transport, [] { return 100 * kDay; }};
    GogApi api{auth, transport};
    void login() {
        const auto s = auth.start();
        REQUIRE(s.has_value());
        REQUIRE(auth.finish({s->login_id, std::nullopt, std::string("kod")}, kActor).has_value());
    }
};

}  // namespace

TEST_CASE("GogApi description: pola opisu, 404, v2 i odrzucane dane", "[fast][gog][descriptions]") {
    Fixture f;
    f.login();
    SECTION("pola lead, full, whats_cool; nowe linie dozwolone") {
        f.gog.pages[kDescUrl] =
            R"({"description":{"lead":"<b>Lead</b>","full":"<p>A</p>\n<p>B</p>","whats_cool_about_it":null}})";
        auto r = f.api.description("10", "en-US");
        REQUIRE(r.has_value());
        REQUIRE(r->has_value());
        CHECK((*r)->lead == "<b>Lead</b>");
        CHECK((*r)->full == "<p>A</p>\n<p>B</p>");
        CHECK_FALSE((*r)->whats_cool.has_value());
    }
    SECTION("404 → nullopt, inny status → błąd") {
        CHECK_FALSE(f.api.description("10", "en-US").value().has_value());
        f.gog.queued[kDescUrl].push_back(reply(500, ""));
        CHECK(f.api.description("10", "en-US").error() == es::api::ErrorCode::upstream_unavailable);
    }
    SECTION("znak sterujący w opisie: pole pominięte") {
        f.gog.pages[kDescUrl] = "{\"description\":{\"full\":\"a\\u0001b\"}}";
        CHECK_FALSE(f.api.description("10", "en-US").value()->full.has_value());
    }
    SECTION("v2: pole description") {
        f.gog.pages[kV2Url] = R"({"description":"<p>opis</p>"})";
        CHECK(f.api.description_v2("10", "pl-PL").value() == "<p>opis</p>");
    }
    SECTION("zły identyfikator albo język: bez żądania") {
        const std::size_t before = f.gog.requests.size();
        CHECK(f.api.description("1a", "en-US").error() == es::api::ErrorCode::validation_failed);
        CHECK(f.api.description("10", "es-ES").error() == es::api::ErrorCode::validation_failed);
        CHECK(f.api.description_v2("10", "en-US&x=1").error() == es::api::ErrorCode::validation_failed);
        CHECK(f.gog.requests.size() == before);
    }
}

namespace {

using es::api::DescriptionRefState;

// Atrapa `full` produktów: id → HTML (brak = 404); `fail` = błąd sieci; `calls` = liczba pobrań.
struct Fulls {
    std::map<std::string, std::string> html;
    std::set<std::string> fail;
    int calls = 0;
    FullFetch fetch() {
        return [this](const std::string& id) -> GogResult<std::optional<std::string>> {
            ++calls;
            if (fail.contains(id)) {
                return std::unexpected(es::api::ErrorCode::upstream_unavailable);
            }
            const auto it = html.find(id);
            return it == html.end() ? std::nullopt : std::optional<std::string>(it->second);
        };
    }
};

std::string desc_url(const std::string& pid, const std::string& locale) {
    return "https://api.gog.com/products/" + pid + "?expand=description&locale=" + locale;
}

std::string desc_page(const std::string& full) {
    return boost::json::serialize(boost::json::object{{"description", boost::json::object{{"full", full}}}});
}

}  // namespace

TEST_CASE("resolve_description: zaslepki, odwolania, lancuch, cykl, glebokosc, R5-11",
          "[fast][gog][descriptions]") {
    Fulls f;
    const auto run = [&](const std::string& pid, const std::string& html) {
        auto r = resolve_description(pid, html, f.fetch());
        REQUIRE(r.has_value());
        return *r;
    };
    SECTION("zwykly opis bez zmian") {
        const auto r = run("1000001", "<p>Opis</p>");
        CHECK(r.text == "<p>Opis</p>");
        CHECK(r.ref_state == DescriptionRefState::none);
        CHECK(f.calls == 0);
    }
    SECTION("klucze z wlasnym id i obcy feature usuniete bez pobrania") {
        const auto r = run(
            "1000001", "<p>Opis</p>product_description_1000001\n<ul><li>product_feature_2000002</li></ul>");
        CHECK(r.text == "<p>Opis</p>\n<ul><li></li></ul>");
        CHECK(r.ref_state == DescriptionRefState::none);
        CHECK(f.calls == 0);
    }
    SECTION("same zaslepki: brak tekstu") {
        const auto r = run("1000001", "product_description_1000001\n<br>product_feature_1000001");
        CHECK(es::srv::domain::sanitize_description(r.text).empty());
        CHECK(r.ref_state == DescriptionRefState::none);  // `GameService` zapisze `unresolved`
    }
    SECTION("obcy description: opis wskazanego produktu, jego zaslepki usuniete") {
        f.html["2000002"] = "<p>Podstawka</p>product_feature_2000002";
        const auto r = run("1000001", "product_description_2000002\n<br>product_feature_1000001");
        CHECK(r.text == "<p>Podstawka</p>\n<br>");
        CHECK(r.ref_state == DescriptionRefState::resolved);
        CHECK(r.resolved_from == "2000002");
    }
    SECTION("lancuch do glebokosci 3, czwarte odwolanie bez zadania") {
        f.html["2000002"] = "product_description_3000003";
        f.html["3000003"] = "product_description_4000004";
        f.html["4000004"] = "product_description_5000005";
        f.html["5000005"] = "<p>za gleboko</p>";
        const auto r = run("1000001", "product_description_2000002");
        CHECK(f.calls == 3);
        CHECK(r.ref_state == DescriptionRefState::unresolved);
        f.html["4000004"] = "<p>Koniec</p>";
        f.calls = 0;
        const auto ok = run("1000001", "product_description_2000002");
        CHECK(ok.text == "<p>Koniec</p>");
        CHECK(ok.resolved_from == "4000004,3000003,2000002");
    }
    SECTION("cykl") {
        f.html["2000002"] = "product_description_1000001";
        const auto r = run("1000001", "product_description_2000002");
        CHECK(f.calls == 1);
        CHECK(r.ref_state == DescriptionRefState::cycle);
    }
    SECTION("N spoza 6-12 cyfr: bez zadania; 404: unresolved; tekst obok zostaje pokazany") {
        CHECK(run("1000001", "product_description_12345 product_description_1234567890123").ref_state ==
              DescriptionRefState::unresolved);
        CHECK(f.calls == 0);
        CHECK(run("1000001", "product_description_2000002").ref_state == DescriptionRefState::unresolved);
        CHECK(f.calls == 1);
        CHECK(run("1000001", "<p>Opis</p>product_description_2000002").ref_state ==
              DescriptionRefState::none);
    }
    SECTION("blad sieci przy odwolaniu: blad calosci") {
        f.fail.insert("2000002");
        CHECK_FALSE(resolve_description("1000001", "product_description_2000002", f.fetch()).has_value());
    }
}

namespace {

struct LibraryFixture : Fixture {
    LibraryStore library{db};
    GameStore store{db};
    MediaStore media{dir.path / "media", db};
    std::int64_t clock = 100 * kDay;
    es::srv::app::GameService games{library, store, media, {}, [this] { return clock; }};
    GogLibrary lib{db, api, games, [this] { return clock; }};

    void account_languages(const std::string& json) {
        auto s = db.prepare("INSERT OR REPLACE INTO user_prefs(user_id, rom_languages_json) VALUES(1, ?1)");
        REQUIRE(
            db.execute("INSERT OR IGNORE INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'gracz', "
                       "'x', 'user', 1)")
                .has_value());
        REQUIRE(s->bind_text(1, json).has_value());
        REQUIRE(s->step().has_value());
    }
};

}  // namespace

TEST_CASE("GogLibrary: gra raz w bibliotece, opisy en i pl, odswiezenie po 7 dniach, blad sieci",
          "[fast][gog][descriptions]") {
    LibraryFixture f;
    f.login();
    const auto id = f.lib.ensure_game("1000001", "Gra GOG");
    REQUIRE(id.has_value());
    CHECK(f.lib.ensure_game("1000001", "Inny tytul").value() == *id);
    CHECK(f.store.ext_ids(*id).value().size() == 1);
    CHECK(f.library.find_game(*id).value()->title == "Gra GOG");

    f.gog.pages[desc_url("1000001", "en-US")] =
        desc_page("<p>Opis</p><script>alert(1)</script>\n<ul><li>product_feature_1000001</li></ul>");
    f.gog.pages[desc_url("1000001", "pl-PL")] = desc_page("product_description_1000001");
    f.account_languages(R"(["pl-PL","cs","en"])");  // czeskiego GOG nie tłumaczy
    REQUIRE(f.lib.refresh("1000001", *id).has_value());
    auto rows = f.store.descriptions(*id).value();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].lang == "en");
    CHECK(rows[0].ref_state == DescriptionRefState::none);
    CHECK(rows[0].blocks_json.find("alert") == std::string::npos);
    CHECK(rows[0].text_raw.find("product_feature_1000001") != std::string::npos);
    CHECK(rows[1].lang == "pl");
    CHECK(rows[1].ref_state == DescriptionRefState::unresolved);
    const auto details = f.games.details(*id).value();
    REQUIRE(details->description.has_value());
    CHECK(details->description->lang == "en");

    SECTION("opis swiezy: bez zapytan; po 7 dniach: pobranie") {
        const std::size_t before = f.gog.requests.size();
        f.clock += 6 * kDay;
        REQUIRE(f.lib.refresh_if_stale("1000001").has_value());
        CHECK(f.gog.requests.size() == before);
        f.clock += 2 * kDay;
        REQUIRE(f.lib.refresh_if_stale("1000001").has_value());
        CHECK(f.gog.requests.size() == before + 3);            // opisy en, pl i `v2/games` (404)
        CHECK(f.lib.refresh_if_stale("9999999").has_value());  // gra spoza biblioteki: nic
    }
    SECTION("nowy jezyk konta: opisy pobrane od razu, potem znow swieze") {
        f.gog.pages[desc_url("1000001", "de-DE")] = desc_page("<p>Beschreibung</p>");
        f.account_languages(R"(["de","pl","en"])");
        REQUIRE(f.lib.refresh_if_stale("1000001").has_value());
        CHECK(f.games.details(*id, {"de"}).value()->description->lang == "de");
        const std::size_t before = f.gog.requests.size();
        REQUIRE(f.lib.refresh_if_stale("1000001").has_value());
        CHECK(f.gog.requests.size() == before);
    }
    SECTION("blad dodatkowego jezyka: kolejne jezyki i metadane gry i tak sie odswiezaja") {
        f.gog.pages[desc_url("1000001", "de-DE")] = desc_page("<p>Beschreibung</p>");
        f.gog.queued[desc_url("1000001", "pl-PL")].push_back(reply(500, ""));
        f.account_languages(R"(["pl","de"])");
        const std::size_t before = f.gog.requests.size();
        CHECK(f.lib.refresh("1000001", *id).has_value());
        CHECK(f.gog.requests.size() == before + 4);  // en, pl (błąd), de, `v2/games`
        CHECK(f.games.details(*id, {"de"}).value()->description->lang == "de");
    }
    SECTION("blad sieci: poprzednie opisy zostaja") {
        f.gog.queued[desc_url("1000001", "en-US")].push_back(reply(500, ""));
        f.clock += 8 * kDay;
        CHECK_FALSE(f.lib.refresh("1000001", *id).has_value());
        CHECK(f.store.descriptions(*id).value()[0].checked_at == 100 * kDay);
    }
}

namespace {

const std::string kGameV2 = "https://api.gog.com/v2/games/1000001?locale=en-US";
const std::string kImg = "https://images.gog-statics.com/";

std::string v2_page(const std::string& cover, const std::string& background) {
    namespace json = boost::json;
    return json::serialize(json::object{
        {"_links", json::object{{"boxArtImage", json::object{{"href", cover}}},
                                {"backgroundImage", json::object{{"href", kImg + "mgla.jpg"}}},
                                {"galaxyBackgroundImage", json::object{{"href", background}}},
                                {"logo", json::object{{"href", kImg + "abc_logo.png"}}},
                                {"iconSquare", json::object{{"href", "http://images.gog-statics.com/x.png"}}},
                                {"store", json::object{{"href", "https://www.gog.com/en/game/x"}}}}},
        {"_embedded",
         json::object{
             {"developers", json::array{json::object{{"name", "Studio"}}, json::object{{"name", "B"}}}},
             {"publisher", json::object{{"name", "Wydawca"}}},
             {"tags",
              json::array{json::object{{"name", "RPG"}}, json::object{{"name", "RPG"}},
                          json::object{{"name", std::string(65, 'x')}}, json::object{{"name", "Fantasy"}}}},
             {"product", json::object{{"globalReleaseDate", "2015-05-19T00:00:00+02:00"}}}}}});
}

// Atrapa pobierania i `es-imgdec`: adres → bajty; dekoder przyjmuje wszystko poza "zly".
struct Images {
    std::map<std::string, std::string> bytes;
    int fetches = 0;
    GogMedia deps(MediaStore& store) {
        return GogMedia{
            &store,
            [this](const std::string& url) -> GogResult<std::string> {
                ++fetches;
                const auto it = bytes.find(url);
                if (it == bytes.end()) {
                    return std::unexpected(es::api::ErrorCode::upstream_unavailable);
                }
                return it->second;
            },
            [](std::span<const std::uint8_t> in)
                -> es::srv::infra::MediaResult<es::srv::infra::ReencodedImage> {
                const std::string text(reinterpret_cast<const char*>(in.data()), in.size());  // NOLINT
                if (text == "zly") {
                    return std::unexpected(
                        es::srv::infra::MediaError{es::srv::infra::MediaErrc::invalid, "zly"});
                }
                es::srv::infra::ReencodedImage img;
                img.source_sha256 = es::crypto::sha256(text);
                img.mime = "image/webp";
                img.w = 10;
                img.h = 20;
                img.variants.push_back(
                    {es::api::MediaVariant::orig, std::vector<std::uint8_t>(in.begin(), in.end())});
                return img;
            }};
    }
};

}  // namespace

TEST_CASE("GogApi game_v2: grafiki tylko z images.gog-statics.com, dane gry, 404", "[fast][gog][media]") {
    Fixture f;
    f.login();
    f.gog.pages[kGameV2] = v2_page(kImg + "c0ffee.jpg", "https://evil.example/x.jpg");
    auto r = f.api.game_v2("1000001");
    REQUIRE(r.has_value());
    REQUIRE(r->has_value());
    const GogGameV2& g = **r;
    REQUIRE(g.images.size() == 2);  // tło z obcego hosta i ikona przez http: pominięte
    CHECK(g.images[0] == std::pair{es::api::MediaKind::cover, kImg + "c0ffee.jpg"});
    CHECK(g.images[1] == std::pair{es::api::MediaKind::logo, kImg + "abc_logo.png"});
    CHECK(g.developer == "Studio");
    CHECK(g.publisher == "Wydawca");
    CHECK(g.genres == std::vector<std::string>{"RPG", "Fantasy"});
    CHECK(g.release_date == "2015-05-19");
    CHECK_FALSE(f.api.game_v2("1000002").value().has_value());  // 404
    CHECK(f.api.game_v2("1a").error() == es::api::ErrorCode::validation_failed);

    CHECK(gog_image_url(kImg + "ab_cd.webp"));
    CHECK_FALSE(gog_image_url(kImg + "a.jpg?x=1"));
    CHECK_FALSE(gog_image_url(kImg + "../a.jpg"));
    CHECK_FALSE(gog_image_url(kImg + "a.gif"));
    CHECK_FALSE(gog_image_url("https://images.gog-statics.com.evil/a.jpg"));
}

TEST_CASE("GogLibrary grafiki: okladka domyslna, bez ponownych pobran, manual zostaje, blad jednej grafiki",
          "[fast][gog][media]") {
    LibraryFixture f;
    f.login();
    Images img;
    f.lib.set_media(img.deps(f.media));
    const auto id = f.lib.ensure_game("1000001", "Gra GOG").value();
    f.gog.pages[kGameV2] = v2_page(kImg + "c0ffee.jpg", kImg + "bg.jpg");
    img.bytes[kImg + "c0ffee.jpg"] = "okladka";
    img.bytes[kImg + "bg.jpg"] = "zly";  // dekoder odrzuca
    img.bytes[kImg + "abc_logo.png"] = "logo";
    const auto rev0 = f.library.find_game(id).value()->rev;
    REQUIRE(f.lib.refresh("1000001", id).has_value());

    const auto game = f.library.find_game(id).value();
    REQUIRE(game->cover_sha256.has_value());
    CHECK(*game->cover_sha256 == es::crypto::sha256(std::string("okladka")));
    CHECK(game->year == 2015);
    CHECK(game->rev > rev0);
    const auto meta = f.store.meta(id).value();
    REQUIRE(meta.has_value());
    CHECK(meta->developer == "Studio");
    CHECK(meta->genres == std::vector<std::string>{"RPG", "Fantasy"});
    CHECK(meta->release_date == "2015-05-19");
    const auto refs = f.media.game_media(id).value();
    CHECK(refs.size() == 2);  // okładka i logo; tło odrzucone przez dekoder
    CHECK(f.media.default_source(id, es::api::MediaKind::cover).value() == es::api::MediaSource::gog);
    CHECK(img.fetches == 3);

    SECTION("te same adresy: bez pobierania i bez nowego rev; tlo ponawiane") {
        const auto rev1 = game->rev;
        REQUIRE(f.lib.refresh("1000001", id).has_value());
        CHECK(img.fetches == 4);  // tylko tło (nie zapisane)
        CHECK(f.library.find_game(id).value()->rev == rev1);
    }
    SECTION("8-83: grafika z IGDB ustepuje sklepowej o znanym adresie") {
        auto igdb = f.media.add(
            es::srv::infra::ReencodedImage{es::crypto::sha256(std::string("igdb")),
                                           "image/webp",
                                           5,
                                           5,
                                           false,
                                           {{es::api::MediaVariant::orig, std::vector<std::uint8_t>{3, 4}}}});
        REQUIRE(igdb.has_value());
        REQUIRE(f.media.link(id, es::api::MediaKind::cover, *igdb, es::api::MediaSource::igdb, true));
        REQUIRE(f.lib.refresh("1000001", id).has_value());
        CHECK(f.media.default_source(id, es::api::MediaKind::cover).value() == es::api::MediaSource::gog);
    }
    SECTION("grafika manual zostaje domyslna") {
        auto manual = f.media.add(
            es::srv::infra::ReencodedImage{es::crypto::sha256(std::string("reczna")),
                                           "image/webp",
                                           5,
                                           5,
                                           false,
                                           {{es::api::MediaVariant::orig, std::vector<std::uint8_t>{1, 2}}}});
        REQUIRE(manual.has_value());
        REQUIRE(f.media.link(id, es::api::MediaKind::cover, *manual, es::api::MediaSource::manual, true));
        f.gog.pages[kGameV2] = v2_page(kImg + "nowa.jpg", kImg + "bg.jpg");
        img.bytes[kImg + "nowa.jpg"] = "nowa okladka";
        REQUIRE(f.lib.refresh("1000001", id).has_value());
        CHECK(f.media.default_source(id, es::api::MediaKind::cover).value() == es::api::MediaSource::manual);
        CHECK(*f.library.find_game(id).value()->cover_sha256 == es::crypto::sha256(std::string("okladka")));
    }
}

TEST_CASE("GogLibrary grafiki: stara gra bez grafik GOG dostaje je przy sprawdzeniu", "[fast][gog][media]") {
    LibraryFixture f;
    f.login();
    const auto id = f.lib.ensure_game("1000001", "Gra GOG").value();
    f.gog.pages[desc_url("1000001", "en-US")] = desc_page("<p>Opis</p>");
    REQUIRE(f.lib.refresh("1000001", id).has_value());  // przed 5b-6: bez grafik
    Images img;
    f.lib.set_media(img.deps(f.media));
    f.gog.pages[kGameV2] = v2_page(kImg + "c0ffee.jpg", kImg + "bg.jpg");
    img.bytes[kImg + "c0ffee.jpg"] = "okladka";
    img.bytes[kImg + "abc_logo.png"] =
        "logo";       // z logo: kolejne sprawdzenie bez zapytań (bez logo pyta znowu)
    f.clock += kDay;  // opis świeży
    REQUIRE(f.lib.refresh_if_stale("1000001").has_value());
    CHECK(f.library.find_game(id).value()->cover_sha256.has_value());
    const std::size_t before = f.gog.requests.size();
    REQUIRE(f.lib.refresh_if_stale("1000001").has_value());
    CHECK(f.gog.requests.size() == before);
}

TEST_CASE("GogLibrary grafiki 5c-27: bez logo w v2 logo produktu (jak GogGui)", "[fast][gog][media]") {
    LibraryFixture f;
    f.login();
    Images img;
    f.lib.set_media(img.deps(f.media));
    auto v2 = boost::json::parse(v2_page(kImg + "c0ffee.jpg", kImg + "bg.jpg")).as_object();
    v2["_links"].as_object().erase("logo");
    f.gog.pages[kGameV2] = boost::json::serialize(v2);
    f.gog.pages["https://api.gog.com/products/1000001?expand=expanded_dlcs"] =
        R"({"id":1000001,"game_type":"game","images":{"logo2x":"//images-3.gog-statics.com/ab12_glx_logo_2x.jpg",)"
        R"("logo":"//images-2.gog-statics.com/ab12_glx_logo.jpg"}})";
    img.bytes[kImg + "c0ffee.jpg"] = "okladka";
    img.bytes[kImg + "bg.jpg"] = "tlo";
    img.bytes[kImg + "ab12_glx_logo_2x.jpg"] = "logo produktu";
    REQUIRE(f.lib.prefetch_media("1000001").has_value());
    const auto logo = f.media.gog_logo("1000001").value();
    REQUIRE(logo.has_value());
    CHECK(f.media.read(*logo).value() == "logo produktu");
    // Adres spoza GOG w `images` jest pomijany.
    f.gog.pages["https://api.gog.com/products/1000001?expand=expanded_dlcs"] =
        R"({"id":1000001,"game_type":"game","images":{"logo2x":"//evil.example/x.gog-statics.com/a.jpg"}})";
    CHECK_FALSE(f.api.product("1000001").value()->logo.has_value());
}

TEST_CASE("GogLibrary grafiki 5c-27: gra niepobrana dostaje grafiki przy synchronizacji, z gra przy pobraniu",
          "[fast][gog][media]") {
    LibraryFixture f;
    f.login();
    Images img;
    f.lib.set_media(img.deps(f.media));
    f.gog.pages[kGameV2] = v2_page(kImg + "c0ffee.jpg", kImg + "bg.jpg");
    img.bytes[kImg + "c0ffee.jpg"] = "okladka";
    img.bytes[kImg + "bg.jpg"] = "tlo";
    img.bytes[kImg + "abc_logo.png"] = "logo";
    CHECK_FALSE(f.media.gog_logo("1000001").value().has_value());
    REQUIRE(f.lib.prefetch_media("1000001").has_value());
    CHECK(img.fetches == 3);
    CHECK(f.library.snapshot(0, 10).value().empty());  // klienci nie widzą gry przed jej pobraniem
    const auto logo = f.media.gog_logo("1000001").value();
    REQUIRE(logo.has_value());
    CHECK(f.media.read(*logo).value() == "logo");
    REQUIRE(f.lib.prefetch_media("1000001").has_value());  // ma grafiki: bez zapytań
    CHECK(img.fetches == 3);

    const auto id = f.lib.ensure_game("1000001", "Gra GOG").value();  // pierwsze pobranie
    REQUIRE(f.lib.refresh("1000001", id).has_value());
    CHECK(img.fetches == 3);  // grafiki z synchronizacji: bez drugiego pobrania i dekodowania
    CHECK(f.media.game_media(id).value().size() == 3);  // grafiki z synchronizacji związane z grą
    CHECK(*f.library.find_game(id).value()->cover_sha256 == es::crypto::sha256(std::string("okladka")));
    CHECK(f.media.read(*f.media.gog_logo("1000001").value()).value() == "logo");
    const int after_link = img.fetches;
    REQUIRE(f.lib.refresh("1000001", id).has_value());  // już związane: bez ponownych pobrań
    CHECK(img.fetches == after_link);
    CHECK(f.lib.prefetch_media("1000001").has_value());  // gra w bibliotece: nic
}

TEST_CASE("GogSync 5c-27: synchronizacja pobiera grafiki niepobranych gier paczkami, bez gier u klientow",
          "[fast][gog][media]") {
    LibraryFixture f;
    f.login();
    Images img;
    f.lib.set_media(img.deps(f.media));
    std::string owned = R"({"owned":[)";
    std::vector<std::string> pids;
    for (int i = 0; i < 40; ++i) {  // więcej niż jedna paczka (kMediaBatch)
        const std::string pid = std::to_string(1000100 + i);
        pids.push_back(pid);
        owned += (i == 0 ? "" : ",") + pid;
        f.gog.pages[product_url(pid)] = R"({"id":)" + pid + R"(,"title":"Gra","game_type":"game"})";
        f.gog.pages["https://api.gog.com/v2/games/" + pid + "?locale=en-US"] =
            boost::json::serialize(boost::json::object{
                {"_links",
                 boost::json::object{{"logo", boost::json::object{{"href", kImg + pid + "_logo.png"}}}}}});
        img.bytes[kImg + pid + "_logo.png"] = "logo " + pid;
    }
    f.gog.pages[kOwnedUrl] = owned + "]}";
    es::srv::infra::JobStore jobs{f.db};
    GogSync sync{f.db, f.auth, f.api, jobs, [&] { return f.clock; }};
    sync.set_library(&f.lib);
    es::srv::app::JobExecutor executor{jobs};
    executor.on(es::api::ServerJobKind::gog_library_refresh,
                [&](es::srv::app::JobContext& c) { return sync.library_refresh(c); });
    REQUIRE(jobs.enqueue(es::api::ServerJobKind::gog_library_refresh, "", 1, f.clock, f.clock).has_value());
    for (int n = 0; executor.run_one(f.clock).value(); ++n) {
        REQUIRE(n < 100);
    }
    for (const std::string& pid : pids) {
        const auto logo = f.media.gog_logo(pid).value();
        REQUIRE(logo.has_value());
        CHECK(f.media.read(*logo).value() == "logo " + pid);
    }
    CHECK(f.library.snapshot(0, 100).value().empty());
    CHECK(img.fetches == 40);
}

TEST_CASE("GogLibrary [.live]: publiczne v2/games, prawdziwe grafiki z images.gog-statics.com i es-imgdec",
          "[.live][gog][media]") {
    // Publiczny katalog GOG (gra znana z dokumentacji API), bez konta: odpowiedź v2 pobrana naprawdę i podana
    // atrapie API; grafiki pobiera prawdziwy klient z jednym hostem i dekoduje prawdziwy es-imgdec.
    const std::string pid = "1207664663";
    es::net::PublicHttpsOptions api_opt;
    api_opt.allowed_hosts = {"api.gog.com"};
    es::net::PublicHttpsClient api_http(std::move(api_opt));
    es::net::PublicRequest v2req;
    v2req.url = "https://api.gog.com/v2/games/" + pid + "?locale=en-US";
    auto v2 = api_http.send(v2req);
    REQUIRE(v2.has_value());
    REQUIRE(v2->result_int() == 200);

    LibraryFixture f;
    f.login();
    f.gog.pages[v2req.url] = std::string(v2->body());
    es::net::PublicHttpsOptions img_opt;
    img_opt.allowed_hosts = {"images.gog-statics.com"};
    img_opt.min_interval = std::chrono::milliseconds{250};
    es::net::PublicHttpsClient img_http(std::move(img_opt));
    es::imgdec::ImageDecoder decoder(ES_IMGDEC_EXE);
    int fetched = 0;
    f.lib.set_media(GogMedia{&f.media,
                             [&](const std::string& url) -> GogResult<std::string> {
                                 es::net::PublicRequest r;
                                 r.url = url;
                                 auto res = img_http.send(r);
                                 if (!res || res->result_int() != 200) {
                                     return std::unexpected(es::api::ErrorCode::upstream_unavailable);
                                 }
                                 ++fetched;
                                 return std::string(res->body());
                             },
                             [&](std::span<const std::uint8_t> in) {
                                 return decoder.decode(
                                     in, es::imgdec::DecodeRequest{2000, {es::api::MediaVariant::w256}});
                             }});
    const auto id = f.lib.ensure_game(pid, "Gra GOG").value();
    REQUIRE(f.lib.refresh(pid, id).has_value());
    const auto refs = f.media.game_media(id).value();
    std::cout << "grafiki GOG: pobrane " << fetched << ", zapisane " << refs.size() << '\n';
    CHECK(fetched == 4);
    CHECK(refs.size() == 4);
    CHECK(f.library.find_game(id).value()->cover_sha256.has_value());
    CHECK(f.store.meta(id).value()->developer.has_value());
}

TEST_CASE("GogApi [.live]: format odwolan Product Description na posiadanych grach",
          "[.live][gog][descriptions]") {
    const char* url = std::getenv("ES_GOG_REDIRECT_URL");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(url != nullptr);
    Dir dir{"es_gog_desc_live_"};
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    es::net::PublicHttpsOptions api_opt;
    api_opt.allowed_hosts = {"auth.gog.com", "embed.gog.com", "api.gog.com"};
    api_opt.min_interval = std::chrono::milliseconds{1000};
    es::net::PublicHttpsClient http(std::move(api_opt));
    std::map<std::string, std::string> bodies;  // adres → surowa odpowiedź (szukanie we wszystkich polach)
    GogTransport transport = [&](const es::net::PublicRequest& r) {
        auto res = http.send(r);
        if (res) {
            bodies[r.url] = res->body();
        }
        return res;
    };
    const auto now = [] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    };
    GogAuth auth{db, secrets, transport, now};
    GogApi api{auth, transport};
    const auto s = auth.start();
    REQUIRE(s.has_value());
    REQUIRE(auth.finish({s->login_id, std::string(url), std::nullopt}, kActor).has_value());

    // Gry wskazane: pełna ścieżka 5a-9 (GogLibrary → GameService → baza tymczasowa); tylko stany i liczby.
    if (const char* list = std::getenv("ES_GOG_DESC_PIDS")) {  // NOLINT(concurrency-mt-unsafe)
        LibraryStore library{db};
        GameStore store{db};
        MediaStore media{dir.path / "media", db};
        es::srv::app::GameService games{library, store, media, {}, now};
        GogLibrary lib{db, api, games, now};
        std::string rest = list;
        while (!rest.empty()) {
            const auto comma = rest.find(',');
            const std::string pid = rest.substr(0, comma);
            rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
            const auto id = lib.ensure_game(pid, "gra " + pid);
            REQUIRE(id.has_value());
            const auto r = lib.refresh(pid, *id);
            std::cout << "gra " << pid << ": odswiezenie " << (r ? "ok" : "blad") << "\n";
            for (const auto& row : store.descriptions(*id).value()) {
                const auto blocks = es::api::parse_description_blocks(row.blocks_json);
                REQUIRE(blocks.has_value());
                std::size_t chars = 0;
                for (const auto& blk : *blocks) {
                    for (const auto& span : blk.spans) {
                        chars += span.t.size();
                    }
                }
                std::cout << "  " << row.lang << ": stan " << es::api::to_string(row.ref_state) << ", z "
                          << row.resolved_from.value_or("-") << ", blokow " << blocks->size() << ", znakow "
                          << chars << "\n";
            }
            const auto d = games.details(*id).value();
            std::cout << "  pokazany: " << (d && d->description ? d->description->lang : std::string("brak"))
                      << "\n";
        }
        return;
    }

    // Klucze-zaślepki GOG („product_description_N”, „product_feature_N”): ile gier ma same klucze, ile klucze
    // obok tekstu, czy v2 i produkt z `products?ids=` (powiązany) mają prawdziwy tekst. Tylko en-US.
    const std::regex key_re(R"(product_(description|feature)_(\d+))");
    const std::regex tag_re(R"(<[^>]*>)");
    const auto has_text = [&](const std::string& html) {
        std::string t = std::regex_replace(std::regex_replace(html, key_re, ""), tag_re, "");
        return std::ranges::any_of(t,
                                   [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; });
    };
    auto owned = api.owned();
    REQUIRE(owned.has_value());
    std::size_t from = 0;
    std::size_t limit = owned->size();
    if (const char* f = std::getenv("ES_GOG_DESC_FROM")) {  // NOLINT(concurrency-mt-unsafe)
        from = std::stoul(f);
    }
    if (const char* l = std::getenv("ES_GOG_DESC_LIMIT")) {  // NOLINT(concurrency-mt-unsafe)
        limit = std::stoul(l);
    }
    std::map<std::string, int> n;
    std::size_t checked = 0;
    for (std::size_t i = from; i < owned->size() && checked < limit; ++i, ++checked) {
        const std::string& pid = (*owned)[i];
        auto r = api.description(pid, "en-US");
        REQUIRE(r.has_value());
        if (!r->has_value()) {
            ++n["404"];
            continue;
        }
        const std::string full = (*r)->full.value_or("");
        std::smatch m;
        if (!std::regex_search(full, m, key_re)) {
            ++n[full.empty() ? "full pusty" : "bez kluczy"];
            continue;
        }
        // Klucze z obcym id: czy wskazany produkt ma tekst (hipoteza „GOTY/reedycja → opis podstawki”).
        const bool own_text = has_text(full);
        ++n[own_text ? "klucze + tekst" : "same klucze"];
        std::set<std::string> foreign;
        std::string kinds;
        for (std::sregex_iterator it(full.begin(), full.end(), key_re), e; it != e; ++it) {
            if ((*it)[2].str() != pid) {
                foreign.insert((*it)[2].str());
                kinds += (*it)[1].str() + " ";
            }
        }
        if (foreign.empty()) {
            continue;
        }
        ++n[own_text ? "obce id: gra ma tekst" : "obce id: gra bez tekstu"];
        std::string info;
        for (const auto& id : foreign) {
            auto d = api.description(id, "en-US");
            std::string st = "blad";
            if (d && !d->has_value()) {
                st = "404";
            } else if (d && (*d)->full && has_text(*(*d)->full)) {
                st = "tekst";
            } else if (d) {
                st = "bez tekstu";
            }
            ++n["obce id: cel " + st];
            info += id + ":" + st + " ";
        }
        std::cout << "obce id: gra " << pid << (own_text ? " (ma tekst)" : " (bez tekstu)") << ", klucze "
                  << kinds << "-> " << info << "\n";
    }
    std::cout << "sprawdzono " << checked << " od " << from << " z " << owned->size() << " posiadanych\n";
    for (const auto& [k, v] : n) {
        std::cout << "  " << k << ": " << v << "\n";
    }
    CHECK(checked > 0);
}
