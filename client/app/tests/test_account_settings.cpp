// 6d-2: ustawienia gracza przeciw prawdziwemu es-server.
#include "server_fixture.hpp"

#include "es/cli/app/account_settings.hpp"
#include "es/cli/infra/client_db.hpp"

using namespace es::cli;
using namespace es_cli_test;

TEST_CASE("Ustawienia gracza: drugi komputer dostaje wybor, ekran zostaje osobny", "[fast][client]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    auto a = infra::open_client_db(f.dir.path / "a.sqlite").value();
    auto b = infra::open_client_db(f.dir.path / "b.sqlite").value();
    const auto value = [](es::db::Database& db, es::db::Sql sql) {
        return db.query_text(sql).value().value_or("-");
    };
    const auto sort = [&](es::db::Database& db) {
        return value(db, es::db::Sql("SELECT value FROM settings WHERE key = 'library.sort'"));
    };
    const auto any = [](const std::string&, const std::string&) { return true; };

    // Zapisane przed 6d-2 (bez wpisu „do wysłania”) też trafia na serwer.
    REQUIRE(a.execute("INSERT INTO settings(key, value) VALUES('library.sort', 'new'), ('profile', 'tv')")
                .has_value());
    CHECK_FALSE(app::sync_settings(session, a, any).value());
    CHECK(app::sync_settings(session, b, any).value());
    CHECK(sort(b) == "new");
    CHECK(value(b, es::db::Sql("SELECT value FROM settings WHERE key = 'profile'")) == "-");
    CHECK_FALSE(app::sync_settings(session, b, any).value());

    // Zmiana bez połączenia wygrywa ze starszą wartością serwera.
    REQUIRE_OK(app::save_setting(b, "library.sort", "old"));
    CHECK(value(b, es::db::Sql("SELECT count(*) FROM setting_pending")) == "1");
    CHECK_FALSE(app::sync_settings(session, b, any).value());
    CHECK(sort(b) == "old");
    CHECK(value(b, es::db::Sql("SELECT count(*) FROM setting_pending")) == "0");

    // Wartości, której program nie rozumie, nie przyjmuje.
    CHECK_FALSE(
        app::sync_settings(session, a, [](const std::string&, const std::string&) { return false; }).value());
    CHECK(sort(a) == "new");
    CHECK(app::sync_settings(session, a, any).value());
    CHECK(sort(a) == "old");

    // Za duża zostaje tutaj, a reszta idzie dalej.
    REQUIRE_OK(app::save_setting(a, "deck.layout", std::string(200'000, 'x')));
    REQUIRE_OK(app::save_setting(a, "library.sort", "title"));
    REQUIRE(app::sync_settings(session, a, any).has_value());
    REQUIRE(app::sync_settings(session, b, any).value());
    CHECK(sort(b) == "title");
    CHECK(value(b, es::db::Sql("SELECT value FROM settings WHERE key = 'deck.layout'")) == "-");
    CHECK(value(a, es::db::Sql("SELECT length(value) FROM settings WHERE key = 'deck.layout'")) == "200000");
}

TEST_CASE("Ustawienia gracza: inne konto nie dostaje danych poprzedniego", "[fast][client]") {
    const Dir dir;
    auto db = infra::open_client_db(dir.path / "a.sqlite").value();
    REQUIRE_OK(app::save_setting(db, "library.hidden", "ps1"));
    REQUIRE(db.execute("INSERT INTO settings(key, value) VALUES('dir.games', 'D:/gry')").has_value());
    REQUIRE_OK(app::forget_account(db));
    const auto count = [&](es::db::Sql sql) { return db.query_text(sql).value().value_or("-"); };
    CHECK(count("SELECT count(*) FROM setting_pending") == "0");
    CHECK(count("SELECT group_concat(key) FROM settings") == "dir.games");
}
