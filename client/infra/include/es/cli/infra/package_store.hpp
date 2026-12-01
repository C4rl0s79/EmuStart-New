#pragma once

// Stan pakietów w bazie klienta (docs/db/client-schema.md): `packages_installed` (stan „zainstalowane” tylko
// stąd, nigdy z obecności folderu) i zadanie instalacji `jobs` + `job_files` (gotowe pliki do wznowienia).

#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <optional>
#include <set>
#include <string>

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

class PackageStore {
public:
    explicit PackageStore(db::Database& database) noexcept : db_(&database) {}

    // Wpis `installing` i zadanie instalacji; to samo zadanie (ten sam indeks) przy wznowieniu. Wynik: id
    // zadania.
    [[nodiscard]] db::DbResult<std::int64_t> begin(const InstalledPackage& package, std::int64_t bytes_total,
                                                   std::int64_t now_ms);
    [[nodiscard]] db::DbResult<void> file_done(std::int64_t job_id, std::int64_t file_idx,
                                               const std::string& path);
    [[nodiscard]] db::DbResult<std::set<std::int64_t>> done_files(std::int64_t job_id);
    // `installed` i usunięcie zadania, w jednej transakcji.
    [[nodiscard]] db::DbResult<void> finish(const std::string& package_id, std::int64_t job_id,
                                            std::int64_t now_ms);
    [[nodiscard]] db::DbResult<std::optional<InstalledPackage>> find(const std::string& package_id);
    // Wpis pakietu i jego zadania.
    [[nodiscard]] db::DbResult<void> remove(const std::string& package_id);

private:
    db::Database* db_;
};

}  // namespace es::cli::infra
