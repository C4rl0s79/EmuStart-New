#pragma once
// Kategorie i gatunki gier z automatów MAME z plików `catver.ini` i `mature.ini` (A4-14).

#include "es/db/sqlite.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace es::srv::emu {

struct ArcadeCategory {
    std::uint32_t flags = 0;  // bity `api::GameFlag` (mature, casino, mahjong, quiz, non_arcade)
    std::string genre;        // ustandaryzowany gatunek do `game_meta.genres_json`, jeśli brak
};

struct ArcadeCategories {
    std::unordered_map<std::string, ArcadeCategory> sets;
    std::string signature;  // rozmiar + mtime plików w katalogu; puste gdy brak plików
};

// Wczytuje `catver.ini` i `mature.ini` z `dir` (dopasowanie nazw bez względu na wielkość liter).
// Brak plików albo folderu nie jest błędem — zwraca pustą mapę.
[[nodiscard]] ArcadeCategories load_arcade_categories(const std::filesystem::path& dir);

// Aktualizuje flagi kategorii MAME w `games.flags` (zachowując pozostałe flagi) oraz uzupełnia
// puste `game_meta.genres_json` dla gier arcade z `ext_id`.
[[nodiscard]] bool apply_arcade_categories(db::Database& db, const ArcadeCategories& categories);

}  // namespace es::srv::emu
