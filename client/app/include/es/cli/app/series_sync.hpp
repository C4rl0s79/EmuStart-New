#pragma once

// Serie gier na kilku poziomach (7-7c): IGDB pyta serwer, a klient sam rozpoznaje w Wikidacie tylko gry ze
// Steama; kopia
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

// Obowiązujące wpisy gier i serii: poprawka konta wygrywa z wynikiem automatycznym (7-7b).
[[nodiscard]] ClientResult<std::vector<api::GameSeries>> load_series(db::Database& db);
// Poprawka gracza; brak `series` = z powrotem wynik automatyczny. Wysyła ją najbliższe `begin` albo `save`.
[[nodiscard]] ClientResult<void> set_series(db::Database& db, const std::string& game,
                                            const std::optional<std::vector<std::string>>& series);

class SeriesSync {
public:
    static constexpr std::size_t kBatch = 100;

    SeriesSync(Session& session, db::Database& db, std::function<std::int64_t()> now)
        : session_(&session), db_(&db), now_(std::move(now)) {}

    // Na życzenie gracza (8-84): następny przebieg pobiera wszystkie serie z serwera i pyta o każdą grę
    // Steam.
    [[nodiscard]] static ClientResult<void> forget_answers(db::Database& db);
    // Zmiany z serwera i kolejka. false = nie ma czego rozpoznawać.
    [[nodiscard]] ClientResult<bool> begin();
    // Następna paczka; pusta = koniec.
    [[nodiscard]] std::vector<SeriesGame> batch() const;
    // Wynik paczki do bazy i na serwer.
    [[nodiscard]] ClientResult<void> save(const SeriesFound& found);
    // Paczka bez wyniku wraca w następnym przebiegu; false = trzecia awaria z rzędu, kończyć.
    [[nodiscard]] bool skip();

    // Serwer jeszcze rozpoznaje gry ze Steama: warto zapytać go ponownie.
    [[nodiscard]] bool waiting() const noexcept { return waiting_; }
    [[nodiscard]] std::size_t position() const noexcept { return ready_ + at_; }
    [[nodiscard]] std::size_t total() const noexcept { return ready_ + queue_.size(); }

private:
    [[nodiscard]] ClientResult<void> pull();
    [[nodiscard]] ClientResult<void> push();
    [[nodiscard]] ClientResult<void> lookup();

    Session* session_;
    db::Database* db_;
    std::function<std::int64_t()> now_;
    std::vector<SeriesGame> queue_;
    std::size_t at_ = 0;
    std::size_t ready_ = 0;  // już sprawdzone, liczą się do postępu
    std::size_t failures_ = 0;
    bool waiting_ = false;
    SeriesParents parents_;  // wspólne serie nadrzędne, także z poprzednich paczek i z serwera
};

}  // namespace es::cli::app
