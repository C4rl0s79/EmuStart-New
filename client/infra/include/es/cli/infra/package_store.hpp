#pragma once

// Stan pakietów w bazie klienta (docs/db/client-schema.md): `packages_installed` (stan „zainstalowane” tylko
// stąd, nigdy z obecności folderu) i zadanie instalacji `jobs` + `job_files` (gotowe pliki do wznowienia).

#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace es::cli::infra {

struct InstalledPackage {
    std::string package_id;
    std::string kind;     // api::PackageKind jako tekst
    std::string rel_dir;  // względem <root> (ADR 0014)
    crypto::Sha256Digest index_sha256{};
    crypto::Sha256Digest manifest_sha256{};  // manifest instalacji
    std::string selection_json;
    std::string state;  // installing | installed
};

// Krok dziennika aktualizacji (ARCHITECTURE §6.3 pkt 4–5). `move`: `<path>.es-new` → `path`; `case`: `path` =
// „stara\nnowa”; `remove`: `path`; `commit`: `path` = hex manifestu M′ (indeks w `jobs.target_index_sha256`).
struct JournalStep {
    std::int64_t seq = 0;
    std::string op;
    std::string path;
};

struct PackageRef {
    std::string package_id;
    crypto::Sha256Digest index_sha256{};
};

class PackageStore {
public:
    explicit PackageStore(db::Database& database) noexcept : db_(&database) {}

    // Wpis `installing` i zadanie instalacji; to samo zadanie (ten sam indeks) przy wznowieniu. Wynik: id
    // zadania.
    [[nodiscard]] db::DbResult<std::int64_t> begin(const InstalledPackage& package, std::int64_t bytes_total,
                                                   std::int64_t now_ms);
    // Zadanie `kind` pakietu dla indeksu `index_sha256`: istniejące albo nowe (inny indeks → stare usunięte).
    [[nodiscard]] db::DbResult<std::int64_t> begin_job(const std::string& package_id, const std::string& kind,
                                                       const crypto::Sha256Digest& index_sha256,
                                                       std::int64_t bytes_total, std::int64_t now_ms);
    [[nodiscard]] db::DbResult<void> file_done(std::int64_t job_id, std::int64_t file_idx,
                                               const std::string& path);
    [[nodiscard]] db::DbResult<std::set<std::int64_t>> done_files(std::int64_t job_id);
    // Niedokończony plik: bitmapa pobranych chunków (bit i = chunk i pliku w planie), §6.1 pkt 4.
    [[nodiscard]] db::DbResult<void> save_partial(std::int64_t job_id, std::int64_t file_idx,
                                                  const std::string& path,
                                                  const std::vector<std::uint8_t>& bitmap);
    [[nodiscard]] db::DbResult<std::optional<std::vector<std::uint8_t>>> partial(std::int64_t job_id,
                                                                                 std::int64_t file_idx);
    // Suma gotowego pliku ROM-u, zapisana przez `save_partial` tuż przed `file_done` (serwer mógł jej nie
    // znać).
    [[nodiscard]] db::DbResult<std::optional<crypto::Sha256Digest>> done_digest(std::int64_t job_id,
                                                                                std::int64_t file_idx);
    // `installed` i usunięcie zadania, w jednej transakcji.
    [[nodiscard]] db::DbResult<void> finish(const std::string& package_id, std::int64_t job_id,
                                            std::int64_t now_ms,
                                            const crypto::Sha256Digest* receipt = nullptr);
    [[nodiscard]] db::DbResult<std::optional<InstalledPackage>> find(const std::string& package_id);
    // Pliki zaczęte albo pobrane przez niedokończoną instalację; `second` = gotowy.
    [[nodiscard]] db::DbResult<std::vector<std::pair<std::string, bool>>> downloaded(
        const std::string& package_id);
    // Wpis pakietu i jego zadania.
    [[nodiscard]] db::DbResult<void> remove(const std::string& package_id);
    // Nowy katalog pakietu (po przeniesieniu plików).
    [[nodiscard]] db::DbResult<void> set_rel_dir(const std::string& package_id, const std::string& rel_dir);
    // Pakiety w stanie `installed`, po `package_id`.
    [[nodiscard]] db::DbResult<std::vector<PackageRef>> installed();
    // Pakiety z niedokończoną instalacją.
    [[nodiscard]] db::DbResult<std::vector<std::string>> unfinished();

    // Dziennik aktualizacji (wszystkie kroki `pending`) i nowy wybór pakietu w jednej transakcji: po awarii
    // `recover()` kończy podmianę zgodną z tym wyborem.
    [[nodiscard]] db::DbResult<void> write_journal(std::int64_t job_id, const std::vector<JournalStep>& steps,
                                                   const std::string& package_id,
                                                   const std::optional<std::string>& selection_json);
    [[nodiscard]] db::DbResult<std::vector<JournalStep>> pending_steps(std::int64_t job_id);
    [[nodiscard]] db::DbResult<void> step_done(std::int64_t job_id, std::int64_t seq);
    // Ostatni krok: nowy indeks i manifest pakietu, usunięcie dziennika i zadania — jedna transakcja.
    [[nodiscard]] db::DbResult<void> commit_update(const std::string& package_id, std::int64_t job_id,
                                                   const crypto::Sha256Digest& manifest_sha256,
                                                   std::int64_t now_ms);
    // Zadania aktualizacji z dziennikiem (do `recover`) i bez niego (przerwane przed podmianą).
    struct UpdateJob {
        std::int64_t id = 0;
        std::string package_id;
        bool journaled = false;
    };
    [[nodiscard]] db::DbResult<std::vector<UpdateJob>> update_jobs();
    [[nodiscard]] db::DbResult<void> drop_job(std::int64_t job_id);
    // Porzuca zaczętą podmianę. Pliki mogą być z dwóch wersji, więc pakiet traci znacznik wersji: następne
    // sprawdzenie uzna go za nieaktualny i `update` go naprawi.
    [[nodiscard]] db::DbResult<void> abandon_update(const std::string& package_id, std::int64_t job_id);

private:
    db::Database* db_;
};

// Termin sprawdzania aktualizacji (`update_schedule`) i ustawienia klienta (`settings`).
class UpdateStore {
public:
    explicit UpdateStore(db::Database& database) noexcept : db_(&database) {}

    [[nodiscard]] db::DbResult<std::optional<std::int64_t>> next_check_at();
    [[nodiscard]] db::DbResult<std::optional<std::string>> last_result();
    [[nodiscard]] db::DbResult<void> schedule(std::int64_t next_check_at, const std::string& last_result);
    [[nodiscard]] db::DbResult<std::optional<std::string>> setting(const std::string& key);
    [[nodiscard]] db::DbResult<void> set_setting(const std::string& key, const std::string& value);

private:
    db::Database* db_;
};

}  // namespace es::cli::infra
