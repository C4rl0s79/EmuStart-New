#pragma once

// Przejęcie archiwum GogGui (ADR 0016, 5b-2): dziennik `gog_adoption` (faza zapisana przed krokiem) i
// operacje Win32 na katalogu archiwum: ten sam wolumin, przeniesienie jedną zmianą nazwy, zapis atomowy
// znacznika, proces po nazwie, blokada `es-server.lock`.

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace es::srv::infra {

struct GogAdoptionRow {
    std::int64_t root_id = 0;
    api::ServerJobState state = api::ServerJobState::queued;
    std::optional<api::GogAdoptPhase> phase;
    std::string source_path;
    std::string target_path;
    std::optional<std::int64_t> started_at;
    std::optional<std::int64_t> finished_at;
};

class GogAdoptionStore {
public:
    explicit GogAdoptionStore(Database& db) noexcept : db_(&db) {}

    [[nodiscard]] DbResult<std::optional<GogAdoptionRow>> get();
    // Pierwsze przejęcie: nowy wiersz `queued`. Ponowienie po `failed`: `queued`, faza bez zmian
    // (wznowienie).
    [[nodiscard]] DbResult<void> begin(std::int64_t root_id, std::string_view source, std::string_view target,
                                       std::int64_t now);
    [[nodiscard]] DbResult<void> set_phase(api::GogAdoptPhase phase);
    [[nodiscard]] DbResult<void> set_state(api::ServerJobState state,
                                           std::optional<std::int64_t> finished_at);
    // Faza `moved` i `library_roots.path` = cel w jednej transakcji.
    [[nodiscard]] DbResult<void> mark_moved();
    // Rekord gry z archiwum (`adopt_records`); ten sam `product_id` drugi raz nadpisuje.
    [[nodiscard]] DbResult<void> put_record(std::string_view product_id, std::string_view build_id,
                                            api::ImportRecordState state);
    // `products_total`, `imported` (gra z pobranym buildem w `gog_products`), `incomplete`, `skipped`.
    [[nodiscard]] DbResult<api::GogAdoptCounts> counts();
    // Koniec: `library_roots.adopted_at`, faza `done`, stan `completed` w jednej transakcji.
    [[nodiscard]] DbResult<void> finish(std::int64_t now);

private:
    Database* db_;
};

// Oba katalogi istnieją i leżą na jednym woluminie (`GetVolumePathNameW` + `VolumeSerialNumber`); nullopt =
// nie da się odczytać.
[[nodiscard]] std::optional<bool> same_volume(const std::filesystem::path& a, const std::filesystem::path& b);

enum class MoveDirErrc { in_use, not_same_volume, other };

// `MoveFileExW(…, MOVEFILE_WRITE_THROUGH)` bez kopiowania. `in_use`: plik w katalogu otwarty przez inny
// program (błąd współdzielenia albo odmowa dostępu).
[[nodiscard]] std::expected<void, MoveDirErrc> move_dir(const std::filesystem::path& from,
                                                        const std::filesystem::path& to);

// Zapis atomowy (plik tymczasowy, `FlushFileBuffers`, podmiana z zapisem przez pamięć podręczną).
[[nodiscard]] bool write_text_atomic(const std::filesystem::path& file, std::string_view text);

// Działa proces o tej nazwie pliku programu (bez wielkości liter), np. `GOGManager.exe`.
[[nodiscard]] bool process_running(std::wstring_view exe_name);

// Plik otwarty bez współdzielenia zapisu i usunięcia przez cały czas życia obiektu; blokuje też zmianę nazwy
// i usunięcie katalogu, w którym leży.
class ExclusiveLock {
public:
    [[nodiscard]] static std::optional<ExclusiveLock> open(const std::filesystem::path& file);
    ExclusiveLock(ExclusiveLock&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
    ExclusiveLock& operator=(ExclusiveLock&& other) noexcept;
    ExclusiveLock(const ExclusiveLock&) = delete;
    ExclusiveLock& operator=(const ExclusiveLock&) = delete;
    ~ExclusiveLock();

private:
    explicit ExclusiveLock(void* handle) noexcept : handle_(handle) {}
    void* handle_;
};

}  // namespace es::srv::infra
