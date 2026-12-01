// Ustawienia serwera (C-17): domyślne, zapis, powrót do domyślnej, klucze spoza listy.
#include "es/srv/infra/migrations.hpp"
#include "es/srv/infra/settings_store.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::srv::infra;

TEST_CASE("SettingsStore: wartosci domyslne, zmiana, powrot do domyslnej i odrzucenia", "[fast][settings]") {
    auto db = Database::open_memory().value();
    REQUIRE(migrate(db, server_migrations()).has_value());
    SettingsStore store(db);
    auto v = store.values().value();
    CHECK(v.size() == es::api::kSettings.size());
    CHECK(v.at("library.tombstone_days") == 90);

    REQUIRE(store.set("library.tombstone_days", 30).has_value());
    CHECK(store.values().value().at("library.tombstone_days") == 30);
    REQUIRE(store.set("library.tombstone_days", std::nullopt).has_value());
    CHECK(store.values().value().at("library.tombstone_days") == 90);

    CHECK(store.set("library.tombstone_days", 1).error().code == DbErrc::misuse);
    CHECK(store.set("server.id", 1).error().code == DbErrc::misuse);
    // Inne klucze tabeli `settings` (np. server.id) nie są ustawieniami panelu.
    auto s = db.prepare("INSERT INTO settings(key, value) VALUES('server.id', 'abc')");
    REQUIRE(s->step().has_value());
    CHECK(store.values().value().count("server.id") == 0);
}
