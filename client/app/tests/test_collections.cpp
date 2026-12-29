// 7-7b: kolekcje i poprawki serii przeciw prawdziwemu es-server.
#include "server_fixture.hpp"

#include "es/cli/app/collections.hpp"
#include "es/cli/app/series_sync.hpp"
#include "es/cli/infra/client_db.hpp"

using namespace es::cli;
using namespace es_cli_test;
using Names = std::vector<std::string>;

TEST_CASE("Kolekcje: zmiana bez polaczenia, wysylka i drugi komputer", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    auto a = infra::open_client_db(f.dir.path / "a.sqlite").value();
    auto b = infra::open_client_db(f.dir.path / "b.sqlite").value();
    const auto names = [](es::db::Database& db) {
        return db
            .query_text(
                "SELECT group_concat(name || '=' || game, ' ') FROM (SELECT name, game FROM "
                "collections WHERE member = 1 ORDER BY name, game)")
            .value()
            .value_or("");
    };
    REQUIRE_OK(app::set_collection(a, {"RPG", "gog:1", true}));
    REQUIRE_OK(app::set_collection(b, {"RPG", "gog:2", true}));
    CHECK_FALSE(app::set_collection(a, {" ", "gog:1", true}));
    REQUIRE(
        b.execute("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 499) INSERT INTO "
                  "collections(name, game, member) SELECT 'K' || i, 'gog:9', 1 FROM n")
            .has_value());
    CHECK_FALSE(app::set_collection(b, {"Nowa", "gog:1", true}));  // 501. kolekcja
    CHECK(app::set_collection(b, {"K1", "gog:1", true}));
    REQUIRE(b.execute("DELETE FROM collections WHERE name LIKE 'K%'").has_value());
    CHECK(app::load_collections(a).value().size() == 1);  // widać od razu, przed wysyłką

    REQUIRE(app::sync_collections(session, a).has_value());
    CHECK(app::sync_collections(session, b).value());
    CHECK(app::sync_collections(session, a).value());
    CHECK(names(a) == "RPG=gog:1 RPG=gog:2");
    CHECK(names(b) == names(a));
    CHECK_FALSE(app::sync_collections(session, a).value());

    REQUIRE_OK(app::set_collection(b, {"RPG", "gog:1", false}));
    REQUIRE(app::sync_collections(session, b).has_value());
    REQUIRE(app::sync_collections(session, a).value());
    CHECK(names(a) == "RPG=gog:2");

    // 8-101: numeracja od nowa (baza serwera z kopii) zastępuje kolekcje, a niewysłane zmiany zostają.
    REQUIRE(a.execute("INSERT INTO collections(name, game, member) VALUES('Stara', 'gog:7', 1)").has_value());
    REQUIRE_OK(app::set_collection(a, {"Nowa", "gog:8", true}));
    REQUIRE(infra::LibraryCache(a)
                .apply(es::api::LibraryPage{1, 1, false, {}, {}, std::nullopt}, true)
                .has_value());
    REQUIRE(app::sync_collections(session, a).value());
    CHECK(names(a) == "Nowa=gog:8 RPG=gog:2");
}

TEST_CASE("Serie: poprawka gracza wygrywa, cofnieta oddaje wynik automatyczny", "[fast][client]") {
    Fixture f;
    auto db = infra::open_client_db(f.dir.path / "a.sqlite").value();
    REQUIRE(
        db.execute("INSERT INTO series(target, manual, series, grps, released, pending) VALUES('gog:1', 0, "
                   "'[\"Seria\"]', '[]', 100, 0)")
            .has_value());
    const auto now = [&] { return app::load_series(db).value(); };
    const es::api::GameSeries automatic{"gog:1", Names{"Seria"}, {}, 100, false};
    CHECK(now() == std::vector{automatic});
    REQUIRE_OK(app::set_series(db, "gog:1", Names{"Moja"}));
    CHECK(now() == std::vector{es::api::GameSeries{"gog:1", Names{"Moja"}, {}, 100, true}});
    REQUIRE_OK(app::set_series(db, "gog:1", Names{}));
    CHECK(now() == std::vector{es::api::GameSeries{"gog:1", Names{}, {}, 100, true}});
    REQUIRE_OK(app::set_series(db, "gog:1", std::nullopt));
    CHECK(now() == std::vector{automatic});
}
