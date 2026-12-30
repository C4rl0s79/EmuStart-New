#pragma once

// Zapisy gier na koncie (6c-1, ADR 0022): wersje paczek w bazie, treść w kawałkach
// `<dane>/saves/<konto>/<xx>/<sha256>`. Metody z bazą wymagają blokady; `write` jej nie używa.
// shortcut: po usunięciu konta jego pliki zostają na dysku; sprzątać, gdy usuwanie kont będzie częste.

#include "es/api/dto.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::infra {

enum class SaveErrc : std::uint8_t { conflict, limit, invalid, internal };

template <class T>
using SaveResult = std::expected<T, SaveErrc>;

struct SaveChunkFile {
    std::filesystem::path path;
    std::uint64_t size = 0;
};

class SaveStore {
public:
    static constexpr std::int64_t kMaxUserBytes = 20LL << 30U;  // treść i spisy plików jednego konta

    SaveStore(Database& db, std::filesystem::path dir, std::int64_t max_user_bytes = kMaxUserBytes)
        : db_(&db), dir_(std::move(dir)), max_user_bytes_(max_user_bytes) {}

    [[nodiscard]] SaveResult<api::SaveChanges> changes(std::int64_t user, std::int64_t since);
    [[nodiscard]] SaveResult<api::SaveList> list(std::int64_t user, std::string_view game);
    // Spis plików wersji; nullopt = nie ma jej w tej grze tego konta.
    [[nodiscard]] SaveResult<std::optional<std::string>> files(std::int64_t user, std::string_view game,
                                                               std::int64_t version);
    // `conflict`, gdy `base` nie jest bieżącą wersją; `invalid`, gdy kawałki nie składają się na rozmiar
    // pliku. Brakujące kawałki w wyniku = niczego nie zapisano.
    [[nodiscard]] SaveResult<api::SaveCommitResult> commit(std::int64_t user, std::int64_t device,
                                                           std::string_view game, const api::SaveCommit& c,
                                                           std::int64_t now);

    // Późniejszy wybór wygrywa; wynik = obowiązujący slot.
    [[nodiscard]] SaveResult<api::SaveSlot> set_slot(std::int64_t user, std::string_view game,
                                                     const api::SaveSlot& s, std::int64_t now);

    // Wysłanie kawałka: `needs_chunk` (false = już jest) → `write` bez blokady bazy → `add_chunk`.
    [[nodiscard]] SaveResult<bool> needs_chunk(std::int64_t user, const std::string& sha, std::int64_t size,
                                               std::int64_t now);
    [[nodiscard]] bool write(std::int64_t user, const std::string& sha, std::string_view bytes) const;
    [[nodiscard]] SaveResult<void> add_chunk(std::int64_t user, const std::string& sha, std::int64_t size,
                                             std::int64_t now);
    [[nodiscard]] SaveResult<std::optional<SaveChunkFile>> chunk(std::int64_t user, const std::string& sha);

private:
    [[nodiscard]] SaveResult<api::SaveSlot> slot(std::int64_t user, std::string_view game);
    [[nodiscard]] std::filesystem::path path_of(std::int64_t user, const std::string& sha) const;
    [[nodiscard]] SaveResult<void> make_room(std::int64_t user, std::int64_t need, std::int64_t now,
                                             std::vector<std::string>& gone);
    void remove_files(std::int64_t user, const std::vector<std::string>& gone) const;

    Database* db_;
    std::filesystem::path dir_;
    std::int64_t max_user_bytes_;
};

}  // namespace es::srv::infra
