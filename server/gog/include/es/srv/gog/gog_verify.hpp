#pragma once

// Weryfikacja magazynu GOG w tle (ADR 0016 „Weryfikacja archiwum GOG w tle”, Etap 5b-4a). Zadanie
// `gog_verify` raz na dobę i ręcznie, dwie fazy z punktem kontrolnym:
// - bramka przed każdym krokiem: przy wysyłce chunków do klientów albo wzroście opóźnienia odczytu
//   (`DiskGate`) zadanie czeka `kWaitMs`;
// - `scan` (warstwa 2): jeden katalog `chunks/<ab>/` na krok; rozmiar z listy katalogu, bez otwierania
// plików;
//   plik bez wiersza w `chunk_md5c` = sierota (tylko liczona), rozmiar różny od `csize` = chunk zły; sierota
//   do `kMicroMax`, której treść po rozpakowaniu jest wycinkiem SFC w bazie (`sfc_slice`), to mikrochunek
//   GogGui: usuwany (5b-4b; treść serwowana z kontenera);
// - `content` (warstwa 3): paczki chunków z `verified_at` starszym niż `gog.verify_interval` dni; MD5
// surowych
//   bajtów = nazwa, rozmiar = `csize` → `verified_at`.
// Zły chunk: wiersze i plik usunięte, gry z tym chunkiem w wersji `current` → build `new` i `gog_ingest`
// (chunki z dysku, brakujący z CDN). Odczyty z dysku bez `db_mutex`.

#include "es/api/dto.hpp"
#include "es/srv/app/jobs.hpp"
#include "es/srv/domain/jobs.hpp"
#include "es/srv/gog/gog_api.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/gog_store.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <utility>

namespace es::srv::gog {

class GogVerify {
public:
    static constexpr std::size_t kBatchFiles = 256;
    static constexpr std::uint64_t kBatchBytes = std::uint64_t{64} << 20U;
    static constexpr domain::UnixMs kWaitMs = 5'000;                      // ponowna próba bramki
    static constexpr std::uint64_t kMicroMax = std::uint64_t{64} << 10U;  // mikrochunek SFC (5b-4b)

    GogVerify(infra::Database& db, infra::ContentStore& store, infra::JobStore& jobs,
              std::function<domain::UnixMs()> now, domain::DiskGate gate = domain::DiskGate{})
        : db_(&db), store_(&store), jobs_(&jobs), gog_(db), now_(std::move(now)), gate_(gate) {}

    [[nodiscard]] app::JobStep step(app::JobContext& ctx);
    // `GET /admin/gog/verify`; błąd bazy → `internal`.
    [[nodiscard]] GogResult<api::GogVerifyStatus> status();

private:
    [[nodiscard]] app::JobStep scan(app::JobContext& ctx, int dir, std::int64_t files, std::int64_t bytes);
    [[nodiscard]] app::JobStep content(app::JobContext& ctx);
    // Złe chunki: usunięcie, gry do ponownego pobrania, licznik w `gog_verify_state`. false = błąd bazy.
    [[nodiscard]] bool repair(std::span<const crypto::Sha256Digest> bad, domain::UnixMs now);
    [[nodiscard]] infra::DbResult<std::int64_t> interval_ms();

    infra::Database* db_;
    infra::ContentStore* store_;
    infra::JobStore* jobs_;
    infra::GogStore gog_;
    std::function<domain::UnixMs()> now_;
    domain::DiskGate gate_;
    std::map<crypto::Sha256Digest, int> unread_;  // chunk na dysku, którego nie dało się odczytać → próby
};

}  // namespace es::srv::gog
