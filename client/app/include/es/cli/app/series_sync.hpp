#pragma once

// Serie gier na kilku poziomach (7-7c): rozpoznanie w IGDB (kluczem gracza) i w Wikidacie (bez klucza), kopia
// `/me/series` w bazie klienta i kolejka gier do rozpoznania. Zapytania do serwisów (`recognise_series`) nie
// dotykają bazy, więc mogą iść w osobnym wątku.

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/cli/app/igdb.hpp"
#include "es/db/sqlite.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::app {

// Serwis pytany przez `recognise_series` obok IGDB.
inline constexpr std::string_view kWikidataHost = "query-next.wikidata.org";

using SeriesResult = std::expected<SeriesFound, ArtFail>;

// `query` pusta = brak klucza IGDB: tylko gry Steam z Wikidaty. Awaria IGDB = błąd, awaria Wikidaty =
// `partial`.
[[nodiscard]] SeriesResult recognise_series(const IgdbQuery& query, const ArtSend& send,
                                            const std::vector<SeriesGame>& games);

// Obowiązujące wpisy gier i serii: poprawka konta wygrywa z wynikiem automatycznym (7-7b).
[[nodiscard]] ClientResult<std::vector<api::GameSeries>> load_series(db::Database& db);
// Poprawka gracza; brak `series` = z powrotem wynik automatyczny. Wysyła ją najbliższe `begin` albo `save`.
[[nodiscard]] ClientResult<void> set_series(db::Database& db, const std::string& game,
                                            const std::optional<std::vector<std::string>>& series);

class SeriesSync {
public:
    static constexpr std::size_t kBatch = 100;

    SeriesSync(Session& session, db::Database& db, bool igdb, std::function<std::int64_t()> now)
        : session_(&session), db_(&db), igdb_(igdb), now_(std::move(now)) {}

    // Zmiany z serwera i kolejka. false = nie ma czego rozpoznawać.
    [[nodiscard]] ClientResult<bool> begin();
    // Następna paczka; pusta = koniec.
    [[nodiscard]] std::vector<SeriesGame> batch() const;
    // Wynik paczki do bazy i na serwer.
    [[nodiscard]] ClientResult<void> save(const SeriesFound& found);
    // Paczka bez wyniku wraca w następnym przebiegu; false = trzecia awaria z rzędu, kończyć.
    [[nodiscard]] bool skip();

    [[nodiscard]] std::size_t position() const noexcept { return ready_ + at_; }
    [[nodiscard]] std::size_t total() const noexcept { return ready_ + queue_.size(); }

private:
    [[nodiscard]] ClientResult<void> pull();
    [[nodiscard]] ClientResult<void> push();

    Session* session_;
    db::Database* db_;
    bool igdb_;
    std::function<std::int64_t()> now_;
    std::vector<SeriesGame> queue_;
    std::size_t at_ = 0;
    std::size_t ready_ = 0;  // już sprawdzone, liczą się do postępu
    std::size_t failures_ = 0;
    SeriesParents parents_;  // wspólne serie nadrzędne, także z poprzednich paczek i z serwera
};

}  // namespace es::cli::app
