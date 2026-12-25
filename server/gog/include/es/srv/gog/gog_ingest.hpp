#pragma once

// Pobieranie gry GOG v2 do magazynu serwera (ARCHITECTURE §6.4 pkt 3, ADR 0016; Etap 5a-4). Zadanie
// `gog_ingest`, `target = pid`, dla buildu Windows w stanie `new`. Paczki, wznawialnie:
// - v1 (tylko build v1, 5a-6): `repository.json` jako meta, pliki z `main.bin` zapytaniami Range pocięte na
//   chunki 1 MiB (zlib), MD5 pliku z manifestu v1 sprawdzone, manifesty depotów w kształcie v2; dalej jak v2;
// - start: meta buildu (`cdn.gog.com`), depoty gry i posiadanych DLC, manifesty depotów (limit 256 MiB,
//   safe_rel, `strip_secrets`) do `<gog_root>/manifests/depot/`, stan w `<gog_root>/work/<pid>/`;
// - chunki: paczka plików; brakujący chunk najpierw z pliku w magazynie, potem z CDN (`secure_link`,
//   do `kParallel` naraz); pełna weryfikacja (`ContentStore::verify_gog_chunk`), zapis, wiersze; SHA-256
//   plików z treści chunków do `files.bin` (32 bajty na plik, kolejność stała);
// - koniec: EsManifest na jednostkę (grupa depotów), EsIndex `gog:<pid>`, wersja `staging` → `current`
//   (poprzednia `retiring` na 24 h), build `ingested`.
// Sieć i dysk z `db_mutex` zwolnionym (`DbLock::unlocked`); baza pod blokadą. Bez magazynu GOG (do przejęcia
// archiwum GogGui w 5b) zadanie kończy się błędem, a `gog_check` go nie kolejkuje.

#include "es/srv/app/jobs.hpp"
#include "es/srv/gog/gog_api.hpp"
#include "es/srv/gog/gog_cdn.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/gog_store.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace es::srv::gog {

class GogLibrary;

class GogIngest {
public:
    // Między paczkami sieć stoi ok. 2–3 s (zapis do bazy, opis gry, podpisane adresy): przy 256 MB i ~85 MB/s
    // średnio ~35 MB/s (pomiar 2026-12-14), przy 1 GB przerwa to ok. 1/5 czasu. Pauza/anulowanie czekają na
    // koniec paczki.
    static constexpr std::size_t kBatchFiles = 1024;
    static constexpr std::uint64_t kBatchBytes = std::uint64_t{1} << 30U;  // suma `csize` chunków paczki
    // Połączenia CDN jednej gry naraz: 8 (wymaganie użytkownika 2026-12-14), 16 od 5d-11 — pomiar 2026-12-21:
    // sieć ~80% czasu wątków, gry z chunkami ~200–400 KB 9–15 MB/s (czekanie na odpowiedź, nie
    // przepustowość).
    static constexpr std::size_t kParallel = 16;
    // Rundy zapytań o chunk po wszystkich adresach CDN i odstęp przed kolejną rundą (×numer rundy), 5d-15.
    static constexpr int kChunkAttempts = 3;
    static constexpr std::chrono::milliseconds kChunkRetryBase{500};
    // Odczyt chunków do skrótów plików (dysk, nie sieć): bez zmiany.
    static constexpr std::size_t kHashWorkers = 8;
    static constexpr std::int64_t kGraceMs = std::int64_t{24} * 3600 * 1000;

    // `cdn`: klient bez nagłówka `Authorization` (meta, manifesty, chunki).
    GogIngest(infra::Database& db, GogApi& api, infra::ContentStore& store, GogTransport cdn,
              std::function<std::int64_t()> now);

    // Magazyn GOG gotowy: `ContentStore::gog_root()` z `archive.json` w formacie `es-server-gog-store` v1.
    [[nodiscard]] bool ready() const;
    [[nodiscard]] static bool store_ready(const std::filesystem::path& root);
    // Pusty magazyn GOG (`archive.json`); dla testów i przyszłego tworzenia z panelu.
    [[nodiscard]] static bool create_store(const std::filesystem::path& root);
    // 5c-1c: ręczne POBIERZ na serwerze bez przejęcia GogGui. Zakłada pusty magazyn, gdy go nie ma, katalog
    // jest ustawiony i `gate` pozwala (przejęcie nie trwa). Zwraca `ready()`.
    [[nodiscard]] bool prepare_store();

    [[nodiscard]] app::JobStep ingest(app::JobContext& ctx);
    // AUD-01: jawne oczekiwanie na liczenie skrótów w tle przy zatrzymaniu serwera.
    void join_pending() noexcept {
        if (pending_ && pending_->done.valid()) {
            pending_->done.wait();
        }
        pending_.reset();
    }
    // 5a-9: po publikacji `gog:<pid>` gra w bibliotece i jej opisy (błąd opisów nie przerywa zadania).
    void set_library(GogLibrary* library) noexcept { library_ = library; }
    // Zamykanie serwera: chunki przerwanej paczki nie są ponawiane.
    void set_stopping(std::function<bool()> stopping) { stopping_ = std::move(stopping); }

private:
    struct Unit {
        MetaDepot depot;  // opis grupy (pierwszy depot o tym kluczu)
        std::string key;
        std::vector<CdnFile> files;
        std::string redist;      // id zależności GOG (puste = depot gry)
        bool installer = false;  // zależność-instalator: osobny pakiet `gogr:<id>`
    };
    using ChunkKey = std::tuple<crypto::Md5Digest, std::uint64_t, std::uint64_t>;  // (md5c, csize, size)
    [[nodiscard]] static ChunkKey key_of(const CdnChunk& c) { return {c.md5c, c.csize, c.size}; }

    struct Work {
        std::int64_t job = 0;
        std::string build;
        std::string install_dir;
        std::string title;
        std::map<std::string, std::string> names;       // produkt (gra, DLC) → nazwa z meta buildu
        std::vector<Unit> units;                        // posortowane po key
        std::vector<std::vector<CdnChunk>> containers;  // kontenery SFC depotów (`CdnFile::container`)
        std::vector<std::pair<std::size_t, std::size_t>> order;  // (unit, plik) w kolejności `files.bin`
    };

    [[nodiscard]] app::JobStep start(app::JobContext& ctx, const std::string& pid);
    [[nodiscard]] app::JobStep chunks(app::JobContext& ctx, const std::string& pid);
    // Build v1: paczka zakresów `main.bin` → chunki 1 MiB; na końcu manifesty depotów w kształcie v2.
    [[nodiscard]] app::JobStep convert(app::JobContext& ctx, const std::string& pid);
    // Chunki `want` w `known`: z bazy, z pliku w magazynie albo z CDN; nullopt = gotowe, inaczej krok błędu.
    // `owner` = produkt depotu (gra albo DLC; secure_link jest podpisany dla jednego produktu), puste =
    // zależność (open_link).
    // Postęp paczki: bajty chunków pobranych z CDN (wątki robocze) i zapis postępu co sekundę (wątek
    // zadania).
    struct Progress {
        std::atomic<std::uint64_t> got{0};
        std::function<void()> tick;
        // Pomiar (5d-6): chunki z CDN i suma czasów wątków na sieć, weryfikację i zapis (ns).
        std::atomic<std::uint64_t> count{0};
        std::atomic<std::int64_t> net_ns{0};
        std::atomic<std::int64_t> verify_ns{0};
        std::atomic<std::int64_t> write_ns{0};
        // Czas zegarowy paczki (5d-12): secure_link, faza równoległa, czekanie na blokadę bazy, zapis do
        // bazy.
        std::int64_t link_ns = 0;
        std::int64_t parallel_ns = 0;
        std::int64_t relock_ns = 0;
        std::int64_t record_ns = 0;
        std::int64_t check_ns = 0;  // 5d-22: zapytania „czy chunk już jest” przed pobraniem
        std::int64_t insert_ns =
            0;  // 5d-22: sama transakcja rekordów (reszta `record_ns` = odczyt po zapisie)
        // 5d-16: chunk, którego CDN nie wydaje (403/404 we wszystkich rundach) — kandydat do pominięcia
        // języka.
        std::optional<CdnChunk> gone;
    };
    [[nodiscard]] std::optional<app::JobStep> ensure(const std::string& pid,
                                                     const std::vector<CdnChunk>& want,
                                                     std::map<ChunkKey, infra::StoredChunk>& known,
                                                     const std::string& owner, Progress& progress);
    [[nodiscard]] app::JobStep finish(app::JobContext& ctx, const std::string& pid);
    // 5d-16 (decyzja użytkownika 2026-12-21): depoty jednego języka z plikiem, którego CDN nie wydaje
    // (`progress.gone`), pominięte w tej wersji gry — gra gotowa bez tego języka, o ile ma inny. Zapis w
    // punkcie kontrolnym `skipped_units`; nullopt = pominąć się nie da (depot wspólny, jedyny język,
    // zależność).
    [[nodiscard]] std::optional<app::JobStep> skip_language(app::JobContext& ctx, const std::string& pid,
                                                            const Work& w, std::size_t pos, std::size_t end,
                                                            const CdnChunk& gone,
                                                            std::set<std::string> skipped);
    // Extras (5a-8): lista z GOG i klasyfikacja, potem jeden plik na krok, na końcu pakiet `gogx:<pid>`.
    [[nodiscard]] app::JobStep extras(app::JobContext& ctx, const std::string& pid);
    [[nodiscard]] app::JobStep extras_publish(const std::string& pid, const boost::json::array& list);
    // Faza `extras` po pakiecie gry (bez gry w magazynie nie ma katalogu instalacji: koniec zadania).
    [[nodiscard]] app::JobStep to_extras(app::JobContext& ctx, const std::string& pid);
    // Indeks jako wersja `staging` → `current` (bez nowej wersji, gdy bieżąca ma te same bajty).
    [[nodiscard]] std::optional<app::JobStep> publish(const std::string& pid, const manifest::EsIndex& index,
                                                      const std::string& title);
    [[nodiscard]] GogResult<const Work*> load(app::JobContext& ctx, const std::string& pid);
    [[nodiscard]] app::JobStep fail(const std::string& pid, api::ErrorCode code, const std::string& what);
    [[nodiscard]] std::filesystem::path work_dir(const std::string& pid) const;

    infra::GogStore gog_;
    GogApi* api_;
    infra::ContentStore* store_;
    GogTransport cdn_;
    std::function<std::int64_t()> now_;
    std::optional<Work> work_;  // stan bieżącego zadania między paczkami
    // Ostatni rozpakowany kontener SFC (do `kMaxSfcBytes`): depot z tysiącami małych plików ma go w każdej
    // paczce. Kluczem są SHA-256 części, więc kontener innej gry nie pasuje.
    struct OpenSfc {
        std::vector<crypto::Sha256Digest> parts;
        std::vector<std::uint8_t> data;
        crypto::Sha256Digest id{};
    };
    std::optional<OpenSfc> open_sfc_;
    // Skróty plików poprzedniej paczki liczone w tle (zapis do `files.bin` zadania `job`, pliki do `end`).
    struct Pending {
        std::int64_t job = 0;
        std::size_t end = 0;
        std::future<infra::ContentResult<void>> done;
    };
    std::optional<Pending> pending_;
    // Czeka na liczenie w tle; błąd tylko dla zadania `job` (inne zadanie liczy swoją paczkę od nowa).
    [[nodiscard]] infra::ContentResult<void> join_pending(std::int64_t job);
    std::map<std::string, std::string> v1_urls_;  // gid → podpisany adres `main.bin` (bieżące zadanie)
    GogLibrary* library_ = nullptr;
    std::function<bool()> stopping_;
    std::set<std::string> media_tried_;  // gry, których grafiki próbowano pobrać w tym uruchomieniu (5c-27)
};

}  // namespace es::srv::gog
