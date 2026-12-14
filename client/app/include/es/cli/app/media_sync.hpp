#pragma once

// Lokalna kopia grafik (ADR 0020): plan `GET /me/media-plan`, każda pozycja `GET /media/{sha256}?v=`, bajty
// sprawdzone z ETag (SHA-256 wariantu), plik `<dir>/<sha256>` (nazwa = identyfikator grafiki, więc
// `image://es/<sha256>` nie potrzebuje bazy), wiersz w `images`, raport `PUT /devices/me/media`.

#include "es/cli/app/enrollment.hpp"
#include "es/db/sqlite.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>

namespace es::cli::app {

class MediaSync {
public:
    using Progress = std::function<void(std::size_t done, std::size_t total)>;

    MediaSync(Session& session, db::Database& db, std::filesystem::path dir) noexcept
        : session_(&session), db_(&db), dir_(std::move(dir)) {}

    // Liczba nowych plików. Pozycja bez wariantu albo ze złym hashem jest pomijana (runda bez pobrań kończy
    // synchronizację); błąd sieci albo bazy przerywa, następne wywołanie zaczyna od planu.
    [[nodiscard]] ClientResult<std::size_t> sync(const Progress& progress = {});
    // Okładki zapisane lokalnie: game_id → sha256 (hex).
    [[nodiscard]] ClientResult<std::map<std::int64_t, std::string>> covers();

private:
    Session* session_;
    db::Database* db_;
    std::filesystem::path dir_;
};

}  // namespace es::cli::app
