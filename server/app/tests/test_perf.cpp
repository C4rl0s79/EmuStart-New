// Budżety wydajności serwera (ARCHITECTURE §10, ETAPY Etap 3): pełny sync biblioteki 51 tys. i 100 tys. gier.
// Etykieta CTest `perf` (cmake/EsTargets.cmake), uruchamiane w CI tylko w Release.
#include "es/api/dto.hpp"
#include "es/srv/app/library.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <iostream>
#include <string>

using namespace es::srv;
namespace api = es::api;

namespace {

infra::Database library_of(int games) {
    auto db = infra::Database::open_memory().value();
    REQUIRE(infra::migrate(db, infra::server_migrations()).has_value());
    infra::LibraryStore store(db);
    for (int i = 0; i < games; ++i) {
        domain::Game g;
        g.title = "Gra testowa numer " + std::to_string(i);
        g.sort_title = "gra testowa numer " + std::to_string(i);
        g.year = 1990 + (i % 35);
        REQUIRE(store.save_game(g, std::to_string(1000000 + i)).has_value());  // klucz gry (5c-29)
    }
    return db;
}

}  // namespace

TEST_CASE("Wydajnosc: pelny sync biblioteki po 5000 (51 tys. <= 5 s, 100 tys. <= 10 s)",
          "[budget][library]") {
    for (const auto& [games, budget] :
         {std::pair{51'000, std::chrono::seconds(5)}, std::pair{100'000, std::chrono::seconds(10)}}) {
        infra::Database db = library_of(games);
        infra::LibraryStore store(db);
        app::LibraryService library(store);

        const auto start = std::chrono::steady_clock::now();
        std::size_t received = 0;
        std::size_t pages = 0;
        std::size_t bytes = 0;
        api::LibraryQuery q{std::nullopt, std::nullopt, api::kMaxLibraryPageItems};
        for (;;) {
            const api::LibraryPage page = library.page(q).value();
            const std::string body = api::to_json(page);  // serwer: serializacja
            bytes += body.size();
            const auto parsed = api::parse_library_page(body);  // klient: ścisły odczyt
            REQUIRE(parsed.has_value());
            received += parsed->upserts.size();
            ++pages;
            if (!parsed->next_cursor) {
                break;
            }
            q = api::LibraryQuery{std::nullopt, parsed->next_cursor, api::kMaxLibraryPageItems};
        }
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        std::cout << "sync " << games << " gier: " << pages << " stron, " << bytes / 1024 << " KiB, "
                  << elapsed.count() << " ms (budżet "
                  << std::chrono::duration_cast<std::chrono::milliseconds>(budget).count() << " ms)\n";
        CHECK(received == static_cast<std::size_t>(games));
        CHECK(elapsed <= budget);
    }
}
