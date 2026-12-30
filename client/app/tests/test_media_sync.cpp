// MediaSync przeciw prawdziwemu es-server: plan, pobranie z kontrolą ETag, zapis, raport, brak wariantu.
#include "server_fixture.hpp"

#include "es/cli/app/media_sync.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/media_store.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>

#include <chrono>
#include <fstream>
#include <iterator>

using namespace es::cli;
using namespace es_cli_test;
namespace srv = es::srv;
namespace api = es::api;
namespace crypto = es::crypto;

namespace {

srv::infra::ReencodedImage webp(const std::string& source, const std::string& bytes) {
    srv::infra::ReencodedImage img;
    img.source_sha256 = crypto::sha256(source);
    img.mime = "image/webp";
    img.w = 300;
    img.h = 400;
    img.variants.push_back({api::MediaVariant::orig, {bytes.begin(), bytes.end()}});
    return img;
}

std::string read_all(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

TEST_CASE("MediaSync: okladki pobrane, sprawdzone, zgloszone; druga synchronizacja nic nie pobiera",
          "[fast][client][media]") {
    Fixture f;
    es::db::Database sdb = open_server_db(f);
    srv::infra::LibraryStore lib(sdb);
    srv::infra::MediaStore store(f.dir.path / "server" / "media", sdb);
    srv::domain::Game g;
    g.title = "Gra";
    g.sort_title = "gra";
    const auto game = lib.save_game(g, "7").value().id;
    const auto cover = store.add(webp("okladka", "bajty-okladki")).value();
    const auto bg = store.add(webp("tlo", "bajty-tla")).value();
    REQUIRE(store.link(game, api::MediaKind::cover, cover, api::MediaSource::gog, true).has_value());
    REQUIRE(store.link(game, api::MediaKind::background, bg, api::MediaSource::gog, true).has_value());

    app::Session session(enrolled(f), quick());
    es::db::Database cdb = infra::open_client_db(f.dir.path / "client.sqlite").value();
    const auto dir = f.dir.path / "client-images";
    app::MediaSync sync(session, cdb, dir);

    std::size_t last_done = 0;
    std::size_t last_total = 0;
    const auto got = sync.sync([&](std::size_t d, std::size_t t) {
        last_done = d;
        last_total = t;
    });
    INFO((got ? std::string("ok") : got.error().message));
    REQUIRE(got.value() == 2);
    CHECK(last_done == 2);
    CHECK(last_total == 2);
    const std::string cover_hex = crypto::to_hex(crypto::sha256(std::string("okladka")));
    CHECK(read_all(dir / cover_hex) == "bajty-okladki");
    const auto covers = sync.covers().value();
    REQUIRE(covers.size() == 1);
    CHECK(covers.at("gog:7") == cover_hex);
    CHECK(cdb.query_text("SELECT count(*) FROM images WHERE reported = 1").value().value() == "2");

    // Raport przyjęty: plan pusty, nic do pobrania.
    CHECK(sync.sync().value() == 0);

    // Brak pliku na serwerze (wariant zniknął): pozycja pominięta, bez pętli i bez błędu.
    const auto other = store.add(webp("inna", "bajty-innej")).value();
    REQUIRE(store.link(game, api::MediaKind::logo, other, api::MediaSource::gog, true).has_value());
    const auto file =
        store.find(crypto::sha256(std::string("inna")), api::MediaVariant::orig).value().value();
    std::filesystem::remove(file.path);
    CHECK(sync.sync().value() == 0);
}

TEST_CASE("MediaSync 5c-20: serwer mysli, ze urzadzenie ma grafike, a pliku nie ma - forget pobiera ja znowu",
          "[fast][client][media]") {
    Fixture f;
    es::db::Database sdb = open_server_db(f);
    srv::infra::LibraryStore lib(sdb);
    srv::infra::MediaStore store(f.dir.path / "server" / "media", sdb);
    srv::domain::Game g;
    g.title = "Gra";
    g.sort_title = "gra";
    const auto game = lib.save_game(g, "7").value().id;
    const auto bg = store.add(webp("tlo", "bajty-tla")).value();
    REQUIRE(store.link(game, api::MediaKind::background, bg, api::MediaSource::gog, true).has_value());

    app::Session session(enrolled(f), quick());
    const auto dir = f.dir.path / "client-images";
    {
        es::db::Database cdb = infra::open_client_db(f.dir.path / "client.sqlite").value();
        app::MediaSync sync(session, cdb, dir);
        REQUIRE(sync.sync().value() == 1);
    }
    // Baza klienta odtworzona od zera i katalog grafik pusty; serwer nadal ma wpis „urządzenie ma”.
    std::filesystem::remove(f.dir.path / "client.sqlite");
    std::filesystem::remove_all(dir);
    es::db::Database cdb = infra::open_client_db(f.dir.path / "client.sqlite").value();
    app::MediaSync sync(session, cdb, dir);
    CHECK(sync.sync().value() == 0);  // bez forget serwer nic nie proponuje (stary błąd)
    REQUIRE(sync.forget().has_value());
    CHECK(sync.sync().value() == 1);
    CHECK(sync.images("background").value().at("gog:7") ==
          crypto::to_hex(crypto::sha256(std::string("tlo"))));
    // Odbudowa powiązania przy istniejącym pliku i odczyt bez sesji.
    REQUIRE(cdb.execute("DELETE FROM images").has_value());
    REQUIRE(cdb.execute("INSERT INTO images(game_id, kind, reported) VALUES('gog:8','logo',0)").has_value());
    REQUIRE(sync.forget().has_value());
    const auto items = sync.plan().value();
    const auto batch = sync.fetch(items).value();
    CHECK(batch.downloaded == 0);
    CHECK(batch.changed == 1);
    CHECK(app::MediaSync::images(cdb, dir, "background").value().contains("gog:7"));
    CHECK(cdb.query_text("SELECT reported FROM images WHERE game_id = 'gog:8'").value() == "0");
    CHECK(sync.fetch(items).value().changed == 0);
    CHECK(sync.plan().value().empty());
    // Po potwierdzeniu kompletnego indeksu kolejny start nie zeruje raportu serwera.
    REQUIRE(sync.remember_report().has_value());
    REQUIRE(sync.reconcile().has_value());
    CHECK(sync.plan().value().empty());
    // Wiersz, którego serwer już nie proponuje, nie powoduje zgłaszania wszystkiego od nowa.
    REQUIRE(cdb.execute("INSERT INTO images(game_id, kind, sha256, source, reported) "
                        "VALUES('gog:9', 'logo', randomblob(32), 'server', 0)")
                .has_value());
    REQUIRE(sync.reconcile().has_value());
    CHECK(sync.plan().value().empty());
    const auto detached = f.dir.path / "odlaczony";
    std::filesystem::rename(dir, detached);
    std::ofstream(dir) << "plik zamiast katalogu";
    CHECK_FALSE(sync.reconcile().has_value());
    CHECK(sync.plan().value().empty());
    std::filesystem::remove(dir);
    std::filesystem::rename(detached, dir);
    REQUIRE(cdb.execute("DELETE FROM images WHERE game_id='gog:7'").has_value());
    REQUIRE(sync.reconcile().has_value());
    REQUIRE(sync.plan().value().size() == 1);
    CHECK(sync.sync().value() == 0);
    REQUIRE(sync.remember_report().has_value());
    std::filesystem::remove(dir / items.front().sha256);
    REQUIRE(sync.reconcile().has_value());
    CHECK(sync.sync().value() == 1);
    // 8-63: usunięty cały folder grafik.
    REQUIRE(sync.remember_report().has_value());
    std::filesystem::remove_all(dir);
    REQUIRE(sync.reconcile().has_value());
    CHECK(sync.sync().value() == 1);
}

TEST_CASE("MediaSync: plan i fetch porcjami daja to samo co sync", "[fast][client][media]") {
    Fixture f;
    es::db::Database sdb = open_server_db(f);
    srv::infra::LibraryStore lib(sdb);
    srv::infra::MediaStore store(f.dir.path / "server" / "media", sdb);
    std::vector<std::int64_t> games;
    for (int i = 0; i < 3; ++i) {
        srv::domain::Game g;
        g.title = "Gra " + std::to_string(i);
        g.sort_title = g.title;
        games.push_back(lib.save_game(g, std::to_string(10 + i)).value().id);
        const auto m = store.add(webp("okladka-" + std::to_string(i), "bajty-" + std::to_string(i))).value();
        REQUIRE(store.link(games.back(), api::MediaKind::cover, m, api::MediaSource::gog, true).has_value());
    }

    app::Session session(enrolled(f), quick());
    es::db::Database cdb = infra::open_client_db(f.dir.path / "client.sqlite").value();
    app::MediaSync sync(session, cdb, f.dir.path / "client-images");
    const auto items = sync.plan().value();
    REQUIRE(items.size() == 3);
    std::size_t downloaded = 0;
    for (std::size_t at = 0; at < items.size();
         ++at) {  // porcje po jednej, jak kolejne przebiegi pętli zdarzeń
        const auto b = sync.fetch(std::span(items).subspan(at, 1)).value();
        CHECK(b.reported == 1);
        downloaded += b.downloaded;
    }
    CHECK(downloaded == 3);
    CHECK(sync.covers().value().size() == 3);
    CHECK(sync.plan().value().empty());  // wszystko zgłoszone
    CHECK(sync.sync().value() == 0);
}

TEST_CASE("A1-3: raport zatrzymany limitem zapytan wraca z ta sama porcja", "[fast][client][media]") {
    Fixture f({}, 600, true, 3);
    auto id = enrolled(f);
    id.endpoints.front().port = f.server->bound().back().port();
    app::Session session(id, quick());
    // Otwarte połączenie, jak kanał zdarzeń: bez niego serwer zeruje licznik adresu po każdym zapytaniu.
    boost::asio::io_context io;
    boost::asio::ip::tcp::socket events(io);
    events.connect({boost::asio::ip::make_address("127.0.0.1"), id.endpoints.front().port});
    es::db::Database sdb = open_server_db(f);
    srv::infra::LibraryStore lib(sdb);
    srv::infra::MediaStore store(f.dir.path / "server" / "media", sdb);
    srv::domain::Game g;
    g.title = "Gra";
    g.sort_title = "gra";
    const auto game = lib.save_game(g, "7").value().id;
    const auto pic = store.add(webp("okladka", "bajty-okladki")).value();
    REQUIRE(store.link(game, api::MediaKind::cover, pic, api::MediaSource::gog, true).has_value());
    es::db::Database cdb = infra::open_client_db(f.dir.path / "client.sqlite").value();
    app::MediaSync sync(session, cdb, f.dir.path / "client-images");
    const auto items = sync.plan().value();
    REQUIRE(items.size() == 1);
    // Plik już jest, więc porcja to sam raport.
    std::filesystem::create_directories(f.dir.path / "client-images");
    std::ofstream(f.dir.path / "client-images" / items.front().sha256, std::ios::binary) << "x";

    std::optional<app::MediaSync::Batch> stopped;
    for (int round = 0; round < 20 && !stopped; ++round) {  // granica sekundy zeruje limit
        for (int i = 0; i < 10; ++i) {
            (void)session.send(
                net::Request{boost::beast::http::verb::get, "/api/v1/me/media-plan?limit=1", {}, {}});
        }
        auto b = sync.fetch(items);
        REQUIRE(b.has_value());  // dawniej błąd kończył całe pobieranie
        if (b->limited) {
            stopped = *b;
        }
    }
    REQUIRE(stopped.has_value());
    CHECK(stopped->done == 0);
    CHECK(stopped->reported == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));  // okno limitu serwera
    CHECK(sync.fetch(items).value().reported == 1);
    CHECK(sync.plan().value().empty());
}

TEST_CASE("MediaSync: limit serwera konczy porcje przed odrzucona grafika, bez pomijania",
          "[fast][client][media]") {
    // Zegar serwera stoi: zmiana minuty w trakcie zerowałaby limit.
    const auto start = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    Fixture f([start] { return start; }, 5);
    app::Session session(enrolled(f), quick());
    es::db::Database cdb = infra::open_client_db(f.dir.path / "client.sqlite").value();
    app::MediaSync sync(session, cdb, f.dir.path / "client-images");
    // Nieznana grafika (404) też liczy się do limitu.
    api::MediaPlanItem item;
    item.game_id = "gog:7";
    item.kind = api::MediaKind::cover;
    item.sha256 = std::string(64, 'a');
    const std::vector<api::MediaPlanItem> items(7, item);
    const auto b = sync.fetch(items).value();
    CHECK(b.limited);
    CHECK(b.done == 5);
    CHECK(b.reported == 0);
}
