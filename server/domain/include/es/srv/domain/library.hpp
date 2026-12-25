#pragma once

// Biblioteka serwera (docs/db/server-schema.md „Biblioteka”, openapi `getLibrary`): encja gry z tabeli
// `games`, jej odwzorowanie na `LibraryItem` i kursor stronicowania `GET /library`. Bez SQLite i sieci.

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"
#include "es/srv/domain/account.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace es::srv::domain {

using Sha256 = std::array<std::uint8_t, 32>;

// Klucz gry (5c-29) → źródło i numer platformy (`game_ext_ids`); nullopt = niepoprawny klucz.
struct GameKeyParts {
    api::GameSource source = api::GameSource::gog;
    std::string ext_id;
};
[[nodiscard]] std::optional<GameKeyParts> split_game_key(std::string_view key);

struct Game {
    Id id = 0;        // numer wewnętrzny serwera: złączenia tabel, nigdy do klientów
    std::string key;  // klucz gry dla klientów (5c-29), np. `gog:1207666943`
    api::GameSource source = api::GameSource::gog;
    std::optional<std::string> system_id;
    std::string title;
    std::string sort_title;
    std::optional<int> year;
    std::uint32_t flags = 0;  // bitmaska `GameFlag` (`mask_bit`)
    // Tylko do odczytu, z `game_meta`, wersji i pakietów: zapis gry ich nie rusza.
    std::vector<std::string> genres;
    std::optional<int> players;
    std::optional<std::string> developer;
    std::vector<std::string> regions;
    std::optional<std::int64_t> size;
    std::optional<Sha256> cover_sha256;
    std::int64_t rev = 0;
    bool deleted = false;

    friend bool operator==(const Game&, const Game&) = default;
};

// `GameFlag[]` w kolejności enumeratorów; bity spoza `GameFlag` są pomijane.
[[nodiscard]] api::LibraryItem to_item(const Game& game);
[[nodiscard]] std::uint32_t flags_mask(const std::vector<api::GameFlag>& flags) noexcept;

// Kursor `GET /library`: migawka niesie `rev` z pierwszej strony i ostatnie `id`, delta — `rev`, od którego
// czytać dalej. Postać na drodze: `s<rev>-<id>` albo `d<rev>` (liczby dziesiętne bez zer wiodących).
struct SnapshotCursor {
    std::int64_t rev = 0;
    Id after_id = 0;
    friend bool operator==(const SnapshotCursor&, const SnapshotCursor&) = default;
};
struct DeltaCursor {
    std::int64_t after_rev = 0;
    friend bool operator==(const DeltaCursor&, const DeltaCursor&) = default;
};
using LibraryCursor = std::variant<SnapshotCursor, DeltaCursor>;

[[nodiscard]] std::string encode_cursor(const LibraryCursor& cursor);
[[nodiscard]] std::optional<LibraryCursor> decode_cursor(std::string_view text) noexcept;

}  // namespace es::srv::domain
