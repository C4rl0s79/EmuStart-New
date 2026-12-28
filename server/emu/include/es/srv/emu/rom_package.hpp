#pragma once
// Pakiety `rom:<wersja>` (6b-10b, ADR 0021): sumy plików jednej wersji gry i manifest z ich chunkami. Pliki
// zostają w korzeniu ROM-ów. Sumy są liczone na żądanie, bo cała kolekcja to dni czytania dysku.

#include "es/db/sqlite.hpp"
#include "es/srv/infra/content_store.hpp"

#include <array>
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

// Source snapshot for direct transfers. Only pkg_path and opaque version leave the server.
struct RomFile {
    std::string pkg_path;
    std::int64_t object_id = 0;
    std::optional<crypto::Sha256Digest> sha256;
    std::uint64_t size = 0;
    std::uint64_t skip = 0;  // początek pliku, którego klient nie dostaje (`skip_video`)
    std::filesystem::path path;
    std::filesystem::path root;  // folder biblioteki, w którym leży `path`
    std::int64_t mtime_ns = 0;
    std::uint64_t volume = 0;
    std::array<std::byte, 16> file_id{};
    [[nodiscard]] bool unchanged() const;
    [[nodiscard]] std::string version() const;
};

[[nodiscard]] std::expected<std::vector<RomFile>, std::string> rom_files(db::Database& db,
                                                                         std::int64_t variant_id,
                                                                         std::int64_t object_id = 0);

// Kopia całej płyty z Xboxa idzie do klienta od miejsca, w którym zaczyna się gra; plik na serwerze zostaje
// cały, żeby zgadzał się z Redump. Czyta pliki, więc wołane bez blokady bazy.
void skip_video(std::vector<RomFile>& files);

// Plik zmieniony po skanie dostaje bieżący rozmiar, datę i numer, więc gra pobiera się od razu (8-63).
void refresh_rom_files(db::Database& db, std::vector<RomFile>& files, std::int64_t now_ms);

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

// Wołać pod `DbLock`; `step` tylko z wątku zadań (czyta pliki bez blokady).
class RomPackager {
public:
    static constexpr std::int64_t kRetryAfterMs = 60'000;  // po błędzie, zanim żądanie zleci pracę od nowa

    RomPackager(db::Database& db, infra::ContentStore& store) noexcept;
    ~RomPackager();
    // Po skanie: przegląd od początku listy; plik w trakcie liczy się dalej.
    void restart_checksums() noexcept { cursor_ = 0; }
    // Sumy plików nowych i zmienionych, bez pakowania; postęp w bajtach.
    [[nodiscard]] std::expected<RomStep, std::string> checksum_step(std::int64_t now_ms,
                                                                    std::chrono::milliseconds budget);
    RomPackager(const RomPackager&) = delete;
    RomPackager& operator=(const RomPackager&) = delete;

    [[nodiscard]] std::expected<RomState, std::string> state(std::int64_t variant_id, std::int64_t now_ms);
    // Paczka pracy trwająca ok. `budget`; po błędzie następna próba zaczyna od początku.
    [[nodiscard]] std::expected<RomStep, std::string> step(std::int64_t variant_id, std::int64_t now_ms,
                                                           std::chrono::milliseconds budget);

private:
    struct Build;
    std::unique_ptr<Build> checksum_;
    std::int64_t cursor_ = 0;
    std::uint64_t checksum_done_ = 0;  // pliki zakończone i pominięte
    std::uint64_t checksum_total_ = 0;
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
