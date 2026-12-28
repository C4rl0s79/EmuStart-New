#pragma once

// Lokalna kopia grafik (ADR 0020): plan `GET /me/media-plan`, każda pozycja `GET /media/{sha256}?v=`, bajty
// sprawdzone z ETag (SHA-256 wariantu), plik `<dir>/<sha256>` (nazwa = identyfikator grafiki, więc
// `image://es/<sha256>` nie potrzebuje bazy), wiersz w `images`, raport `PUT /devices/me/media`.

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/db/sqlite.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

// Zapis przez plik tymczasowy i zmianę nazwy: pod docelową nazwą jest zawsze cała treść.
[[nodiscard]] bool write_atomic(const std::filesystem::path& file, std::string_view body);

class MediaSync {
public:
    using Progress = std::function<void(std::size_t done, std::size_t total)>;

    MediaSync(Session& session, db::Database& db, std::filesystem::path dir) noexcept
        : session_(&session), db_(&db), dir_(std::move(dir)) {}

    struct Batch {
        std::size_t done = 0;        // pozycje obsłużone od początku porcji, razem z pominiętymi
        bool limited = false;        // serwer odmówił (429): reszta porcji później
        std::size_t reported = 0;    // pozycje zapisane i zgłoszone (nowe pliki i już obecne)
        std::size_t downloaded = 0;  // nowe pliki
        std::size_t changed = 0;     // zmienione powiązania widoczne w bibliotece
    };

    // Pozycje do pobrania (najwyżej `kMaxMediaPlanItems`); pusty = urządzenie ma wszystko.
    [[nodiscard]] ClientResult<std::vector<api::MediaPlanItem>> plan();
    // `DELETE /devices/me/media`: serwer zapomina, co urządzenie ma (następny plan = wszystkie grafiki).
    [[nodiscard]] ClientResult<void> forget();
    // Pierwszy plan sesji: odbuduj raport tylko dla nowego urządzenia lub niepełnego indeksu.
    [[nodiscard]] ClientResult<void> reconcile();
    // Po wyczerpaniu planu zwiąż potwierdzone wpisy z tym urządzeniem.
    [[nodiscard]] ClientResult<void> remember_report();
    // Pobranie, zapis i raport części planu (porcje dla wątku z pętlą zdarzeń). Limit serwera (`limited`)
    // kończy porcję przed odrzuconą pozycją.
    [[nodiscard]] ClientResult<Batch> fetch(std::span<const api::MediaPlanItem> items);
    // Całość: `plan` + `fetch` w rundach; liczba nowych plików. Pozycja bez wariantu albo ze złym hashem jest
    // pomijana (runda bez zgłoszeń kończy synchronizację); błąd sieci albo bazy przerywa, następne wywołanie
    // zaczyna od planu.
    [[nodiscard]] ClientResult<std::size_t> sync(const Progress& progress = {});
    // Grafiki danego rodzaju (`cover`, `background`, `logo`) zapisane lokalnie: game_id → sha256 (hex).
    [[nodiscard]] static ClientResult<std::map<std::string, std::string>> images(
        db::Database& db, const std::filesystem::path& dir, std::string_view kind);
    [[nodiscard]] ClientResult<std::map<std::string, std::string>> images(std::string_view kind) {
        return images(*db_, dir_, kind);
    }
    [[nodiscard]] ClientResult<std::map<std::string, std::string>> covers() { return images("cover"); }

private:
    Session* session_;
    db::Database* db_;
    std::filesystem::path dir_;
};

}  // namespace es::cli::app
