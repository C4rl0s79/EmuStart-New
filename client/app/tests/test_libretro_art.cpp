// 7-9: okładki Libretro na odpowiedziach testowych (bez sieci).
#include "server_fixture.hpp"

#include "es/cli/app/libretro_art.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace app = es::cli::app;
namespace api = es::api;
namespace net = es::net;

namespace {

const std::string kTree = R"({"tree":[
  {"path":"Doom (Europe).png","mode":"100644"},
  {"path":"Doom (USA) (Beta).png","mode":"100644"},
  {"path":"Doom (USA).png","mode":"100644"},
  {"path":"Doom (Japan).png","mode":"120000"},
  {"path":"Doom II (USA).png","mode":"100644"},
  {"path":"../zly.png","mode":"100644"},
  {"path":"notatka.txt","mode":"100644"}, 5]})";

}  // namespace

TEST_CASE("7-9: Libretro - tylko ten sam tytul i platforma, najlepsze wydanie pierwsze", "[fast][client]") {
    const es_cli_test::Dir t;
    int calls = 0;
    const app::ArtSend send = [&](const net::PublicRequest& q) -> net::NetResult<net::Response> {
        ++calls;
        CHECK(q.url ==
              "https://api.github.com/repos/libretro-thumbnails/"
              "Nintendo_-_Super_Nintendo_Entertainment_System/git/trees/HEAD:Named_Boxarts");
        net::Response res;
        res.result(200U);
        res.body() = kTree;
        return res;
    };
    const auto p = app::libretro_art(send, t.path / "libretro");
    const app::ArtGame doom = app::art_game("emu:snes:0123456789abcdef", "Doom", std::nullopt);
    CHECK(doom.system == "snes");
    const auto id = p.identify(doom).value();
    REQUIRE(id);
    const auto page = p.art(*id, {.kind = api::MediaKind::cover}).value();
    REQUIRE(page.items.size() == 3);  // bez dowiązania i bez „Doom II”
    CHECK(page.items[0].author == "Doom (USA)");
    CHECK(page.items[1].author == "Doom (Europe)");
    CHECK(page.items[2].author == "Doom (USA) (Beta)");
    CHECK(app::art_url(p.provider, page.items[0].ref) ==
          "https://raw.githubusercontent.com/libretro-thumbnails/"
          "Nintendo_-_Super_Nintendo_Entertainment_System/HEAD/Named_Boxarts/Doom%20%28USA%29.png");
    CHECK(p.art(*id, {.kind = api::MediaKind::hero}).value().items.empty());
    CHECK(p.art(*id, {.kind = api::MediaKind::cover, .animated = true}).value().items.empty());
    CHECK_FALSE(p.identify(app::art_game("emu:snes:0", "Doom 3", std::nullopt)).value());
    CHECK_FALSE(p.identify(app::art_game("emu:amigawhddemos:0", "Doom", std::nullopt)).value());
    CHECK_FALSE(p.identify(app::art_game("gog:1", "Doom", std::nullopt)).value());
    CHECK(p.search(doom).value().size() == 2);  // do ręcznego wyboru także „Doom II”
    CHECK(calls == 1);

    const auto again = app::libretro_art(send, t.path / "libretro");  // po restarcie: lista z dysku
    CHECK(again.identify(doom).value() == id);
    CHECK(calls == 1);
}

TEST_CASE("7-9: Libretro - limit i zla odpowiedz to blad, nie brak okladki", "[fast][client]") {
    const es_cli_test::Dir t;
    unsigned status = 403;
    std::string body;
    const auto p = app::libretro_art(
        [&](const net::PublicRequest&) -> net::NetResult<net::Response> {
            net::Response res;
            res.result(status);
            res.body() = body;
            return res;
        },
        t.path);
    const auto game = app::art_game("emu:snes:0", "Doom", std::nullopt);
    REQUIRE_FALSE(p.identify(game));
    CHECK(p.identify(game).error().why == app::ArtFail::Why::unavailable);  // nie „zły klucz”
    status = 200;
    body = "<html>";
    CHECK_FALSE(p.identify(game));
    CHECK(std::filesystem::is_empty(t.path));  // błędna lista nie zostaje na 30 dni
    body = kTree;
    CHECK(p.identify(game).value());
}

TEST_CASE("7-9: Libretro - adres tylko z listy zbiorow", "[fast][client]") {
    CHECK_FALSE(app::art_url(api::ArtProvider::libretro, "obcy/Named_Boxarts/a.png"));
    CHECK_FALSE(app::art_url(api::ArtProvider::libretro, "MAME/Named_Snaps/a.png"));
    CHECK_FALSE(app::art_url(api::ArtProvider::libretro, "MAME/Named_Boxarts/../a.png"));
    CHECK_FALSE(app::art_url(api::ArtProvider::libretro, "MAME/Named_Boxarts/a/b.png"));
    CHECK_FALSE(app::art_url(api::ArtProvider::libretro, "MAME/Named_Boxarts/a.exe"));
    CHECK(app::art_url(api::ArtProvider::libretro, "MAME/Named_Boxarts/a b.png"));
}
