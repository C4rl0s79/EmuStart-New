#pragma once

// Baza klienta `<root>/data/client.sqlite` (docs/db/client-schema.md) na wspólnym `es_db`: schemat 0001,
// `application_id` „ESC1” (inny niż serwera), ścieżki w bazie zawsze względne wobec `<root>` (ADR 0014).
// `LibraryCache`: lokalna kopia biblioteki (`library`, `meta.library_rev`) zapisywana stronami z `GET
// /library`.

#include "es/api/dto.hpp"
#include "es/db/migrations.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace es::cli::infra {

inline constexpr std::int64_t kClientApplicationId = 0x45534331;  // „ESC1”

[[nodiscard]] std::span<const db::Migration> client_migrations() noexcept;
[[nodiscard]] std::string client_schema_0001_script();
[[nodiscard]] std::string client_schema_0002_script();
[[nodiscard]] std::string client_schema_0003_script();
[[nodiscard]] std::string client_schema_0004_script();
[[nodiscard]] std::string client_schema_0005_script();
[[nodiscard]] std::string client_schema_0006_script();
[[nodiscard]] std::string client_schema_0007_script();
[[nodiscard]] std::string client_schema_0008_script();
[[nodiscard]] std::string client_schema_0009_script();
[[nodiscard]] std::string client_schema_0010_script();
[[nodiscard]] std::string client_schema_0011_script();
[[nodiscard]] std::string client_schema_0012_script();
[[nodiscard]] std::string client_schema_0013_script();
[[nodiscard]] std::string client_schema_0014_script();
[[nodiscard]] std::string client_schema_0015_script();
[[nodiscard]] std::string client_schema_0016_script();
[[nodiscard]] std::string client_schema_0017_script();
[[nodiscard]] std::string client_schema_0018_script();
[[nodiscard]] std::string client_schema_0019_script();
[[nodiscard]] std::string client_schema_0020_script();

// Otwiera i migruje `file` (WAL, klucze obce).
[[nodiscard]] db::DbResult<db::Database> open_client_db(const std::filesystem::path& file);

class LibraryCache {
public:
    explicit LibraryCache(db::Database& database) noexcept : db_(&database) {}

    // Zapis strony w jednej transakcji: upserty, usunięcia, a dla ostatniej strony (`next_cursor` puste)
    // także `meta.library_rev = page.rev`. `clear_first` = pierwsza strona migawki: czyści bibliotekę
    // (zainstalowane gry zostają do ostatniej strony) i
    // `library_rev` (przerwana migawka nie zostawia starego `rev` przy niepełnych danych).
    [[nodiscard]] db::DbResult<void> apply(const api::LibraryPage& page, bool clear_first);
    // Biblioteka innego serwera (nowa rejestracja urządzenia): pusta, bez `rev` — następna synchronizacja to
    // pełna migawka. Bez tego `since` starego serwera mieści się w dzienniku nowego i zostają stare gry.
    // Czyści grafiki i wybory poprzedniego konta. Fizyczne instalacje, ich powiązania i zapisy zostają.
    [[nodiscard]] db::DbResult<void> forget();
    // Bieżący serwer. Pobrane gry bez zapisanego pochodzenia dostają serwer, który zaczął ich pobieranie;
    // starsze (sprzed zapisu pochodzenia) `id`, a przy `mixed` (gracze z różnych serwerów) zostają bez niego.
    [[nodiscard]] db::DbResult<void> server(const std::string& id, bool mixed = false);
    // Gry zainstalowane przez Steam (8-22): są tylko na tym komputerze, więc zmiany z serwera ich nie
    // ruszają. Wynik: czy lista się zmieniła.
    [[nodiscard]] db::DbResult<bool> set_steam(const std::vector<api::LibraryItem>& games);
    // `rev` ostatniej zakończonej synchronizacji; nullopt = jeszcze żadnej.
    [[nodiscard]] db::DbResult<std::optional<std::int64_t>> rev();
    [[nodiscard]] db::DbResult<std::int64_t> count();
    [[nodiscard]] db::DbResult<std::optional<api::LibraryItem>> find(const std::string& game_id);
    // Cała biblioteka do UI (bez okładek i flag), posortowana po `sort_title`, potem `game_id`.
    // `installed_only`: tylko gry zainstalowane na tym komputerze (klient bez połączenia; Deck zawsze).
    [[nodiscard]] db::DbResult<std::vector<api::LibraryItem>> all(bool installed_only = false);
    // Wydania dołączone do innych gier (8-11): cała lista naraz, ważna dla biblioteki o tym `rev`.
    [[nodiscard]] db::DbResult<void> set_releases(const std::vector<api::GameRelease>& items,
                                                  std::int64_t rev);
    [[nodiscard]] db::DbResult<bool> releases_current(std::int64_t rev);
    // Czy któraś z gier była dotąd wydaniem dołączonym do innej.
    [[nodiscard]] db::DbResult<bool> has_release(const std::vector<api::LibraryItem>& items);
    // Klucz gry → tytuły jej innych wydań, każdy w osobnej linii (szukanie).
    [[nodiscard]] db::DbResult<std::map<std::string, std::string>> release_titles();
    // Wydania dołączone do gry, według tytułu.
    [[nodiscard]] db::DbResult<std::vector<api::GameRelease>> releases_of(const std::string& main);

private:
    db::DbResult<void> clear();  // w transakcji wołającego
    db::DbResult<void> upsert(const api::LibraryItem& item);
    db::Database* db_;
};

// Sesje gry (`play_sessions`): zapis przy końcu gry, wysyłka do serwera paczkami, oznaczenie przyjętych.
struct Played {
    std::int64_t last = 0;  // koniec ostatniej gry
    std::int64_t time = 0;  // razem, w tej samej jednostce
    friend bool operator==(const Played&, const Played&) = default;
};

class PlayLog {
public:
    explicit PlayLog(db::Database& database) noexcept : db_(&database) {}

    // Id sesji = `client_session_id` po stronie serwera.
    [[nodiscard]] db::DbResult<std::int64_t> add(const std::string& game_id, std::int64_t started_at,
                                                 std::int64_t ended_at);
    [[nodiscard]] db::DbResult<std::map<std::string, Played>> played();  // gry uruchomione na tym komputerze
    [[nodiscard]] db::DbResult<std::vector<api::PlaySession>> pending(std::size_t limit);
    [[nodiscard]] db::DbResult<void> mark_uploaded(const std::vector<std::int64_t>& ids);

private:
    db::Database* db_;
};

}  // namespace es::cli::infra
