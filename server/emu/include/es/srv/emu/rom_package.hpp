#pragma once
// Pakiety `rom:<wersja>` (6b-10b, ADR 0021): sumy plików jednej wersji gry i manifest z ich chunkami. Pliki
// zostają w korzeniu ROM-ów. Sumy są liczone na żądanie, bo cała kolekcja to dni czytania dysku.

#include "es/db/sqlite.hpp"
#include "es/srv/infra/content_store.hpp"

#include <chrono>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::emu {

enum class RomReadiness { missing, preparing, failed, ready };

struct RomState {
    RomReadiness readiness = RomReadiness::missing;
    std::uint64_t done = 0;  // bajty
    std::uint64_t total = 0;
    std::string error;  // `failed`
};

struct RomStep {
    bool finished = false;
    std::uint64_t done = 0;
    std::uint64_t total = 0;
};

// Cel zadania `rom_index` dla jednej wersji: `variant:<id>`.
[[nodiscard]] std::string rom_job_target(std::int64_t variant_id);
[[nodiscard]] std::optional<std::int64_t> rom_job_variant(std::string_view target);

// Wersje z gotowym pakietem, których pliki się zmieniły (po skanie): pakiet do odświeżenia.
[[nodiscard]] std::expected<std::vector<std::int64_t>, std::string> stale_rom_packages(db::Database& db);

// Wołać pod `DbLock`; `step` tylko z wątku zadań (czyta pliki bez blokady).
class RomPackager {
public:
    static constexpr std::int64_t kRetryAfterMs = 60'000;  // po błędzie, zanim żądanie zleci pracę od nowa

    RomPackager(db::Database& db, infra::ContentStore& store) noexcept;
    ~RomPackager();
    RomPackager(const RomPackager&) = delete;
    RomPackager& operator=(const RomPackager&) = delete;

    [[nodiscard]] std::expected<RomState, std::string> state(std::int64_t variant_id, std::int64_t now_ms);
    // Paczka pracy trwająca ok. `budget`; po błędzie następna próba zaczyna od początku.
    [[nodiscard]] std::expected<RomStep, std::string> step(std::int64_t variant_id, std::int64_t now_ms,
                                                           std::chrono::milliseconds budget);

private:
    struct Build;
    struct Active {
        std::unique_ptr<Build> build;  // tylko wątek zadań
        std::uint64_t done = 0;        // pod blokadą bazy
        std::uint64_t total = 0;
    };

    [[nodiscard]] std::expected<void, std::string> publish_build(std::int64_t variant_id, Build& build,
                                                                 std::int64_t now_ms);

    db::Database* db_;
    infra::ContentStore* store_;
    std::map<std::int64_t, Active> active_;
    std::map<std::int64_t, std::pair<std::string, std::int64_t>> failed_;  // błąd i kiedy
};

}  // namespace es::srv::emu
