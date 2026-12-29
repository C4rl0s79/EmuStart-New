#include "es/srv/gog/gog_ingest.hpp"

#include "es/common/casefold.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/canonical.hpp"
#include "es/manifest/inflate.hpp"
#include "es/manifest/manifest.hpp"
#include "es/manifest/plan.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/domain/extras.hpp"
#include "es/srv/gog/gog_library.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstring>
#include <format>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>
#include <utility>

namespace es::srv::gog {
namespace {

namespace json = boost::json;
namespace fs = std::filesystem;
using app::JobOutcome;
using app::JobStep;

constexpr std::string_view kStoreFormat = "es-server-gog-store";

JobStep retry(std::string why) {
    return {JobOutcome::retry, std::move(why)};
}

JobStep more() {
    return {JobOutcome::more, {}};
}

std::span<const std::uint8_t> as_u8(std::string_view s) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};  // NOLINT(*-reinterpret-cast)
}

std::optional<std::string> read_all(const fs::path& p, std::uintmax_t max) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
    if (size < 0 || static_cast<std::uintmax_t>(size) > max) {
        return std::nullopt;
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    in.seekg(0);
    if (!in.read(out.data(), size)) {
        return std::nullopt;
    }
    return out;
}

fs::path manifest_rel(const std::string& id) {
    return fs::path("manifests") / "depot" / id.substr(0, 2) / id.substr(2, 2) / (id + ".json");
}

std::string hex_of(const crypto::Md5Digest& d) {
    return crypto::to_hex(d);
}

constexpr std::size_t kRecord =
    1 + sizeof(crypto::Sha256Digest);  // `files.bin`: 0 chunki / 1 wycinek SFC + SHA-256

// Wynik pracy nad jednym brakującym chunkiem bez bazy.
struct Fetched {
    std::optional<infra::GogChunk> chunk;
    api::ErrorCode error = api::ErrorCode::upstream_unavailable;
    std::string what;
    bool gone = false;  // 5d-16: CDN we wszystkich rundach odpowiadał 403/404 — pliku nie wydaje
};

// `n` prac przez `workers` stałych wątków: wolny wątek bierze następną, bez czekania na najwolniejszą z grupy
// (wymaganie użytkownika 2026-12-14: 8 plików jednej gry naraz). Wątek wołający czeka i co sekundę woła
// `tick` (postęp). Wyjątek z pracy wychodzi po zakończeniu wszystkich wątków.
template <class T, class Work>
std::vector<T> run_parallel(std::size_t n, std::size_t workers, Work work,
                            const std::function<void()>& tick) {
    std::vector<T> out(n);
    std::atomic<std::size_t> next{0};
    std::vector<std::future<void>> pool;
    pool.reserve(std::min(workers, n));
    for (std::size_t w = 0; w < std::min(workers, n); ++w) {
        pool.push_back(std::async(std::launch::async, [&] {
            for (std::size_t i = next.fetch_add(1); i < n; i = next.fetch_add(1)) {
                out[i] = work(i);
            }
        }));
    }
    for (std::future<void>& f : pool) {
        while (f.wait_for(std::chrono::seconds(1)) == std::future_status::timeout) {
            if (tick) {
                tick();
            }
        }
    }
    for (std::future<void>& f : pool) {
        f.get();
    }
    return out;
}

// Rekord `files.bin` jednego pliku: gotowy (wycinek SFC, pusty plik) albo do policzenia z chunków.
struct HashIn {
    char kind = 0;
    crypto::Sha256Digest d{};
    std::vector<infra::StoredChunk> chunks;
};

// Skróty plików paczki → dopisane do `files.bin`. Chunki rozpakowywane równolegle w oknach, skrót pliku
// liczony po kolei. Własne kopie danych: działa także w tle, gdy wątek zadania pobiera następną paczkę.
infra::ContentResult<void> hash_files(const infra::ContentStore& store, std::size_t workers,
                                      const std::vector<HashIn>& files, const fs::path& results) {
    std::vector<std::pair<std::size_t, const infra::StoredChunk*>> reads;  // (plik, chunk) w kolejności
    for (std::size_t k = 0; k < files.size(); ++k) {
        if (files[k].chunks.size() == 1) {
            continue;  // 5d-19: plik z jednego chunka — jego skrót to skrót chunka, bez odczytu z dysku
        }
        for (const infra::StoredChunk& c : files[k].chunks) {
            reads.emplace_back(k, &c);
        }
    }
    std::vector<crypto::Sha256> hashers(files.size());
    // 5d-14: okno N+1 czytane (dysk, rozpakowanie) w tle, gdy liczą się skróty okna N, a pliki okna liczone
    // równolegle. Dwa okna po 32 chunki = tyle pamięci, co wcześniej jedno okno 64.
    constexpr std::size_t kWindow = 32;
    using Data = infra::ContentResult<std::vector<std::uint8_t>>;
    using Window = std::vector<std::optional<Data>>;
    const auto read_window = [&](std::size_t w0) {
        const std::size_t n = std::min(kWindow, reads.size() - w0);
        return run_parallel<std::optional<Data>>(
            n, workers,
            [&, w0](std::size_t k) {
                return std::optional<Data>(store.read_chunk_data_trusted(*reads[w0 + k].second));
            },
            {});
    };
    Window data = reads.empty() ? Window{} : read_window(0);
    for (std::size_t w0 = 0; w0 < reads.size(); w0 += kWindow) {
        std::future<Window> next;
        if (w0 + kWindow < reads.size()) {
            next = std::async(std::launch::async, read_window, w0 + kWindow);
        }
        for (const std::optional<Data>& d : data) {
            if (!*d) {
                return std::unexpected((*d).error());  // `next` kończy się w destruktorze przyszłości
            }
        }
        // Granice plików w oknie: każdy plik dostaje swoje chunki po kolei, różne pliki równolegle.
        std::vector<std::pair<std::size_t, std::size_t>> spans;  // [od, do) w oknie
        for (std::size_t k = 0; k < data.size(); ++k) {
            if (k == 0 || reads[w0 + k].first != reads[w0 + k - 1].first) {
                spans.emplace_back(k, k);
            }
            spans.back().second = k + 1;
        }
        std::ignore = run_parallel<char>(  // `char`, nie `bool`: `vector<bool>` pakuje bity (wyścig zapisu)
            spans.size(), workers,
            [&](std::size_t i) {
                for (std::size_t k = spans[i].first; k < spans[i].second; ++k) {
                    hashers[reads[w0 + k].first].update(**data[k]);
                }
                return char{1};
            },
            {});
        data = next.valid() ? next.get() : Window{};
    }
    std::string out;
    for (std::size_t k = 0; k < files.size(); ++k) {
        const crypto::Sha256Digest d = files[k].kind != 0            ? files[k].d
                                       : files[k].chunks.size() == 1 ? files[k].chunks.front().sha256
                                                                     : hashers[k].finalize();
        out.push_back(files[k].kind);
        out.append(reinterpret_cast<const char*>(d.data()), d.size());  // NOLINT(*-reinterpret-cast)
    }
    std::ofstream f(results, std::ios::binary | std::ios::app);
    f.write(out.data(), static_cast<std::streamsize>(out.size()));
    f.close();
    if (!f) {
        return std::unexpected(infra::ContentError{infra::ContentErrc::io_error, "zapis files.bin"});
    }
    return {};
}

using Clock = std::chrono::steady_clock;

std::int64_t ns_between(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count();
}

std::string seconds(std::int64_t ns) {
    return std::format("{:.1f} s", static_cast<double>(ns) / 1e9);
}

// Pomiar 5d-6: jedna linia na paczkę w oknie serwera. Czasy wątków to sumy z `kParallel` wątków.
struct BatchStats {
    std::uint64_t chunks = 0;
    std::uint64_t bytes = 0;
    std::int64_t net_ns = 0;
    std::int64_t verify_ns = 0;
    std::int64_t write_ns = 0;
    std::int64_t link_ns = 0;
    std::int64_t parallel_ns = 0;
    std::int64_t relock_ns = 0;
    std::int64_t record_ns = 0;
    std::int64_t check_ns = 0;
    std::int64_t insert_ns = 0;
    std::int64_t slices_ns = 0;  // rekordy małych plików w bazie
    std::int64_t sfc_ns = 0;     // kontenery małych plików: odczyt, rozpakowanie, skróty wycinków
};

void log_batch(const std::string& pid, const BatchStats& p, std::int64_t wall_ns, std::int64_t wait_ns) {
    const double mb = static_cast<double>(p.bytes) / 1e6;
    const std::string rate =
        std::format("{:.0f} MB/s", wall_ns > 0 ? mb / (static_cast<double>(wall_ns) / 1e9) : 0.0);
    std::cerr << "es-server: GOG " << pid << ": paczka " << p.chunks << " chunkow, "
              << static_cast<std::uint64_t>(mb) << " MB w " << seconds(wall_ns) << " (" << rate
              << "); watki: siec " << seconds(p.net_ns) << ", weryfikacja " << seconds(p.verify_ns)
              << ", zapis " << seconds(p.write_ns) << "; czekanie na skroty poprzedniej paczki "
              << seconds(wait_ns) << "; czas paczki: link " << seconds(p.link_ns) << ", rownolegle "
              << seconds(p.parallel_ns) << ", czekanie na baze " << seconds(p.relock_ns) << ", zapis w bazie "
              << seconds(p.record_ns) << " (w tym transakcja " << seconds(p.insert_ns)
              << "), sprawdzenie w bazie " << seconds(p.check_ns) << ", kontenery " << seconds(p.sfc_ns)
              << ", male pliki w bazie " << seconds(p.slices_ns) << '\n';
}

// Etap pobierania gry poza paczkami (5d-11): start (manifesty), v1, extras (plik na krok), finish
// (publikacja), grafiki; czas kroku i wynik — przerwy między grami w logu.
void log_stage(const std::string& pid, std::string_view stage, std::int64_t ns, const JobStep& step) {
    std::string_view outcome;
    switch (step.outcome) {
        case JobOutcome::done:
            outcome = " — gra gotowa";
            break;
        case JobOutcome::retry:
            outcome = " — ponowienie";
            break;
        case JobOutcome::fatal:
            outcome = " — błąd";
            break;
        case JobOutcome::more:
            break;
    }
    std::cerr << "es-server: GOG " << pid << ": etap " << stage << ' ' << seconds(ns) << outcome
              << (step.outcome == JobOutcome::retry || step.outcome == JobOutcome::fatal ? ": " + step.error
                                                                                         : std::string{})
              << '\n';
}

void log_hash(const std::string& pid, std::int64_t ns, bool background) {
    std::cerr << "es-server: GOG " << pid << ": skroty paczki " << (background ? "w tle " : "") << seconds(ns)
              << '\n';
}

// Klucze jednostek pominiętych w tej wersji gry (5d-16), punkt kontrolny `skipped_units` (linia na klucz).
std::optional<std::set<std::string>> skipped_units(app::JobContext& ctx) {
    auto cp = ctx.checkpoint("skipped_units");
    if (!cp) {
        return std::nullopt;
    }
    std::set<std::string> out;
    std::istringstream in(cp->value_or(std::string{}));
    for (std::string line; std::getline(in, line);) {
        if (!line.empty()) {
            out.insert(line);
        }
    }
    return out;
}

}  // namespace

GogIngest::GogIngest(infra::Database& db, GogApi& api, infra::ContentStore& store, GogTransport cdn,
                     std::function<std::int64_t()> now)
    : gog_(db), api_(&api), store_(&store), cdn_(std::move(cdn)), now_(std::move(now)) {}

bool GogIngest::store_ready(const fs::path& root) {
    const auto text = read_all(root / "archive.json", 4096);
    if (!text) {
        return false;
    }
    boost::system::error_code ec;
    const json::value v = json::parse(*text, ec);
    const json::object* o = ec ? nullptr : v.if_object();
    const json::value* format = o == nullptr ? nullptr : o->if_contains("format");
    const json::value* version = o == nullptr ? nullptr : o->if_contains("version");
    return format != nullptr && format->is_string() && format->get_string() == kStoreFormat &&
           version != nullptr && version->is_int64() && version->get_int64() == 1;
}

bool GogIngest::create_store(const fs::path& root) {
    std::error_code ec;
    fs::create_directories(root, ec);
    std::ofstream out(root / "archive.json", std::ios::binary | std::ios::trunc);
    out << R"({"format":"es-server-gog-store","version":1})";
    out.close();
    return out.good() && store_ready(root);
}

bool GogIngest::ready() const {
    return store_->gog_root() && store_ready(*store_->gog_root());
}

bool GogIngest::prepare_store() {
    if (!store_->gog_root()) {
        return false;
    }
    if (!store_ready(*store_->gog_root()) && !create_store(*store_->gog_root())) {
        return false;
    }
    return ready();
}

fs::path GogIngest::work_dir(const std::string& pid) const {
    return *store_->gog_root() / "work" / pid;
}

JobStep GogIngest::fail(const std::string& pid, api::ErrorCode code, const std::string& what) {
    if (code == api::ErrorCode::upstream_unavailable) {
        return retry("GOG niedostępny: " + what);
    }
    work_.reset();
    open_sfc_.reset();
    if (auto r = gog_.set_error(pid, what); !r) {
        return retry("baza: " + r.error().message);
    }
    if (code == api::ErrorCode::gog_auth_required) {
        return {JobOutcome::fatal, "konto GOG wymaga logowania"};
    }
    return {JobOutcome::fatal, what};
}

infra::ContentResult<void> GogIngest::join_pending(std::int64_t job) {
    if (!pending_) {
        return {};
    }
    auto done = app::DbLock::unlocked([&] { return pending_->done.get(); });
    const bool mine = pending_->job == job;
    pending_.reset();
    if (!done && !mine) {
        return {};  // paczka innego zadania: jego `files.bin` bez niej, przy wznowieniu liczona od nowa
    }
    return done;
}

JobStep GogIngest::ingest(app::JobContext& ctx) {
    const std::string pid = ctx.job().target;
    if (!ready()) {
        return {JobOutcome::fatal, "brak magazynu GOG"};
    }
    auto phase = ctx.checkpoint("phase");
    if (!phase) {
        return retry("baza: " + phase.error().message);
    }
    if (pending_ && (pending_->job != ctx.job().id || *phase != std::optional<std::string>("chunks"))) {
        if (auto prev = join_pending(ctx.job().id); !prev) {
            return retry("chunki: " + prev.error().message);
        }
    }
    // 5c-27: grafiki gry na początku pobierania (także po wznowieniu), nie po nim — logo bieżącego pobierania
    // w panelu od razu, gdy synchronizacja jeszcze ich nie pobrała. Raz na grę w uruchomieniu serwera.
    if (library_ != nullptr && media_tried_.insert(pid).second) {
        const auto t0 = Clock::now();
        std::ignore = library_->prefetch_media(pid);  // błąd: grafiki po pobraniu, jak dotąd
        log_stage(pid, "grafiki", ns_between(t0, Clock::now()), {JobOutcome::more, {}, 0});
    }
    const std::string stage = phase->value_or("start");
    const auto t0 = Clock::now();
    JobStep step = !*phase             ? start(ctx, pid)
                   : stage == "v1"     ? convert(ctx, pid)
                   : stage == "chunks" ? chunks(ctx, pid)
                   : stage == "extras" ? extras(ctx, pid)
                                       : finish(ctx, pid);
    // Paczki chunków mają własną linię (`log_batch`); ich porażka — tutaj, z powodem (5d-15).
    if (stage != "chunks" || step.outcome == JobOutcome::retry || step.outcome == JobOutcome::fatal) {
        log_stage(pid, stage, ns_between(t0, Clock::now()), step);
    }
    return step;
}

// ------------------------------------------------------------------------------------------------- start
JobStep GogIngest::start(app::JobContext& ctx, const std::string& pid) {
    work_.reset();
    open_sfc_.reset();
    if (auto r = ctx.set_progress(0, 0, "start"); !r) {
        return retry("baza: " + r.error().message);
    }
    auto product = gog_.product(pid);
    if (!product) {
        return retry("baza: " + product.error().message);
    }
    if (!*product || !(*product)->owned || (*product)->kind != "game") {
        return {JobOutcome::fatal, "produkt nie jest posiadaną grą"};
    }
    auto build_id = gog_.new_build(pid);
    if (!build_id) {
        return retry("baza: " + build_id.error().message);
    }
    if (!*build_id) {
        return to_extras(ctx, pid);  // bez nowego buildu: tylko extras (lista mogła się zmienić)
    }
    auto builds = api_->builds(pid);
    if (!builds) {
        return fail(pid, builds.error(), "lista buildów");
    }
    const auto build = std::ranges::find(*builds, **build_id, &infra::GogBuild::build_id);
    if (build == builds->end()) {
        return fail(pid, api::ErrorCode::unsupported_format, "build zniknął z listy GOG");
    }
    const bool v1 = build->generation == 1;
    std::string meta_url = build->link;
    if (!v1) {
        auto url = v2_meta_url(build->link);  // host z odpowiedzi bez znaczenia (np. `*.gcdn.co`)
        if (!url) {
            return fail(pid, api::ErrorCode::unsupported_format, "niepoprawny adres meta buildu");
        }
        meta_url = std::move(*url);
    }
    // Wszystkie posiadane DLC, nie tylko z `base_product_id` = gra: biblioteka przypina część DLC do pakietu
    // sklepu (np. edycja Deluxe), a depoty i tak pochodzą tylko z meta buildu tej gry (5c-9).
    auto dlcs = gog_.owned_dlcs();
    if (!dlcs) {
        return retry("baza: " + dlcs.error().message);
    }

    // Sieć i dysk bez blokady: meta, manifesty depotów, zapis do magazynu.
    struct Fetch {
        std::optional<BuildMeta> meta;
        std::string meta_text;
        std::vector<std::string> depots;  // wybrane manifesty
        std::string v1_ts;
        std::vector<std::pair<std::string, std::string>> v1_manifests;  // id → manifest v1 bez sekretów
        api::ErrorCode error = api::ErrorCode::upstream_unavailable;
        std::string what;
    };
    const Fetch got = app::DbLock::unlocked([&]() -> Fetch {
        Fetch f;
        const auto get = [&](const std::string& url, std::size_t limit) -> GogResult<json::value> {
            net::PublicRequest req;
            req.connection_group = pid;  // utrzymane połączenia tylko w obrębie jednej gry
            req.url = url;
            auto res = cdn_(req);
            if (!res || res->result_int() != 200) {
                return std::unexpected(api::ErrorCode::upstream_unavailable);
            }
            return decode_document(as_u8(res->body()), limit);
        };
        auto meta_doc = get(meta_url, kMaxMetaBytes);
        if (!meta_doc) {
            f.error = meta_doc.error();
            f.what = "meta buildu";
            return f;
        }
        std::optional<V1Repository> repo;
        if (v1) {
            auto r = parse_v1_repository(strip_secrets(*meta_doc), build->link, pid);
            if (!r) {
                f.error = r.error();
                f.what = "repository.json buildu v1";
                return f;
            }
            repo = std::move(*r);
        }
        const json::value clean_meta = repo ? json::value(repo->meta) : strip_secrets(*meta_doc);
        auto meta = parse_meta(clean_meta);
        if (!meta) {
            f.error = meta.error();
            f.what = "meta buildu";
            return f;
        }
        for (MetaDepot& d : owned_depots(*meta, pid, *dlcs)) {
            f.depots.push_back(std::move(d.manifest));
        }
        if (repo) {
            for (const std::string& id : f.depots) {
                const auto mit = repo->manifests.find(id);
                if (mit == repo->manifests.end()) {
                    f.error = api::ErrorCode::unsupported_format;
                    f.what = "brak manifestu depotu v1 " + id;
                    return f;
                }
                auto doc = get(repo->base + "/" + mit->second, kMaxDepotManifestBytes);
                if (!doc) {
                    f.error = doc.error();
                    f.what = "manifest depotu v1 " + id;
                    return f;
                }
                const json::value clean = strip_secrets(*doc);
                const auto d = std::ranges::find(meta->depots, id, &MetaDepot::manifest);
                if (d == meta->depots.end()) {
                    f.error = api::ErrorCode::unsupported_format;
                    f.what = "brak opisu depotu v1 " + id;
                    return f;
                }
                if (auto files = parse_v1_manifest(clean, d->product_id); !files) {
                    f.error = files.error();
                    f.what = "manifest depotu v1 " + id;
                    return f;
                }
                f.v1_manifests.emplace_back(id, json::serialize(clean));
            }
            f.v1_ts = repo->timestamp;
            f.meta_text = json::serialize(clean_meta);
            f.meta = std::move(*meta);
            return f;
        }
        for (const std::string& id : f.depots) {
            // Postęp przygotowania: manifesty depotów (w dużych grach dziesiątki MB, bez tego „0 z 0”).
            app::DbLock::relocked([&] {
                std::ignore = ctx.set_progress(std::ranges::find(f.depots, id) - f.depots.begin(),
                                               static_cast<std::int64_t>(f.depots.size()), "start");
            });
            auto doc = get(std::string(kManifestBase) + *galaxy_path(id), kMaxDepotManifestBytes);
            if (!doc) {
                f.error = doc.error();
                f.what = "manifest depotu " + id;
                return f;
            }
            const json::value clean = strip_secrets(*doc);
            if (auto files = parse_depot_manifest(clean); !files) {
                f.error = files.error();
                f.what = "manifest depotu " + id;
                return f;
            }
            const std::string text = json::serialize(clean);
            if (!store_->write_gog_file(manifest_rel(id), as_u8(text))) {
                f.error = api::ErrorCode::internal;
                f.what = "zapis manifestu depotu";
                return f;
            }
        }
        f.meta_text = json::serialize(clean_meta);
        f.meta = std::move(*meta);
        return f;
    });
    if (!got.meta) {
        return fail(pid, got.error, got.what);
    }

    // Zależności (5a-7): adres repozytorium pod blokadą (`GogApi`), dokumenty bez blokady. `internal`
    // pomijane.
    std::string dep_list;  // `id:manifest:i|f:bitness+…` po przecinku
    if (!got.meta->dependencies.empty()) {
        auto repo_url = api_->dependency_repository();
        if (!repo_url) {
            return fail(pid, repo_url.error(), "repozytorium zależności");
        }
        struct Deps {
            std::vector<Dependency> chosen;
            api::ErrorCode error = api::ErrorCode::upstream_unavailable;
            std::string what;
            bool ok = false;
        };
        const Deps deps = app::DbLock::unlocked([&]() -> Deps {
            Deps d;
            const auto get = [&](const std::string& url, std::size_t limit) -> GogResult<json::value> {
                net::PublicRequest req;
                req.connection_group = pid;  // utrzymane połączenia tylko w obrębie jednej gry
                req.url = url;
                auto res = cdn_(req);
                if (!res || res->result_int() != 200) {
                    return std::unexpected(api::ErrorCode::upstream_unavailable);
                }
                return decode_document(as_u8(res->body()), limit);
            };
            auto doc = get(*repo_url, kMaxMetaBytes);
            auto all = doc ? parse_dependency_repository(*doc)
                           : GogResult<std::vector<Dependency>>(std::unexpected(doc.error()));
            if (!all) {
                d.error = all.error();
                d.what = "repozytorium zależności";
                return d;
            }
            for (const std::string& id : got.meta->dependencies) {
                const auto it = std::ranges::find(*all, id, &Dependency::id);
                if (it == all->end()) {
                    d.error = api::ErrorCode::unsupported_format;
                    d.what = "zależność " + id.substr(0, 64) + " nieznana w repozytorium GOG";
                    return d;
                }
                if (std::ranges::contains(kGalaxyTools, it->id)) {
                    continue;
                }
                auto mdoc = get(std::string(kDependencyMetaBase) + *galaxy_path(it->manifest),
                                kMaxDepotManifestBytes);
                const json::value clean = mdoc ? strip_secrets(*mdoc) : json::value{};
                auto files = mdoc ? parse_depot_manifest(clean)
                                  : GogResult<DepotContent>(std::unexpected(mdoc.error()));
                if (!files) {
                    d.error = files.error();
                    d.what = "manifest zależności " + id;
                    return d;
                }
                if (!store_->write_gog_file(manifest_rel(it->manifest), as_u8(json::serialize(clean)))) {
                    d.error = api::ErrorCode::internal;
                    d.what = "zapis manifestu zależności";
                    return d;
                }
                d.chosen.push_back(*it);
            }
            d.ok = true;
            return d;
        });
        if (!deps.ok) {
            return fail(pid, deps.error, deps.what);
        }
        for (const Dependency& d : deps.chosen) {
            std::string bits;
            for (const std::string& b : d.bitness) {
                bits += bits.empty() ? b : "+" + b;
            }
            dep_list += (dep_list.empty() ? "" : ",") + d.id + ":" + d.manifest + ":" +
                        (d.installer ? "i" : "f") + ":" + bits;
        }
    }
    const fs::path work = work_dir(pid);
    std::error_code ec;
    fs::remove_all(work, ec);
    if (!store_->write_gog_file(fs::path("work") / pid / "meta.json", as_u8(got.meta_text))) {
        return retry("zapis stanu pobierania");
    }
    for (const auto& [id, text] : got.v1_manifests) {
        if (!store_->write_gog_file(fs::path("work") / pid / "v1" / (id + ".json"), as_u8(text))) {
            return retry("zapis stanu pobierania");
        }
    }
    v1_urls_.clear();
    std::string list;
    for (const std::string& id : got.depots) {
        list += list.empty() ? id : "," + id;
    }
    for (const auto& [k, v] : {std::pair<std::string_view, std::string_view>{"build", **build_id},
                               {"depots", list},
                               {"label", build->version_name},
                               {"v1ts", got.v1_ts},
                               {"deps", dep_list},
                               {"phase", v1 ? "v1" : "chunks"}}) {
        if (auto r = ctx.set_checkpoint(k, v); !r) {
            return retry("baza: " + r.error().message);
        }
    }
    return more();
}

// --------------------------------------------------------------------------------------- stan z dysku
GogResult<const GogIngest::Work*> GogIngest::load(app::JobContext& ctx, const std::string& pid) {
    if (work_ && work_->job == ctx.job().id) {
        return &*work_;
    }
    work_.reset();
    auto build = ctx.checkpoint("build");
    auto depots = ctx.checkpoint("depots");
    auto deps = ctx.checkpoint("deps");
    if (!build || !depots || !deps || !*build || !*depots) {
        return std::unexpected(api::ErrorCode::internal);
    }
    const std::string dep_list = deps->value_or(std::string{});
    Work w;
    w.job = ctx.job().id;
    w.build = **build;
    auto loaded = app::DbLock::unlocked([&]() -> GogResult<void> {
        const auto meta_text = read_all(work_dir(pid) / "meta.json", kMaxMetaBytes);
        boost::system::error_code ec;
        const json::value meta_doc = meta_text ? json::parse(*meta_text, ec) : json::value{};
        auto meta =
            meta_text && !ec ? parse_meta(meta_doc) : std::unexpected(api::ErrorCode::unsupported_format);
        if (!meta) {
            return std::unexpected(meta.error());
        }
        w.install_dir = meta->install_dir;
        w.title = pid;
        for (const auto& [p, name] : meta->product_names) {
            if (!name.empty()) {
                w.names[p] = name;
            }
            if (p == pid && !name.empty()) {
                w.title = name;
            }
        }
        std::map<std::string, Unit> units;
        std::string_view rest = **depots;
        while (!rest.empty()) {
            const std::string id(rest.substr(0, rest.find(',')));
            rest = rest.find(',') == std::string_view::npos ? std::string_view{}
                                                            : rest.substr(rest.find(',') + 1);
            const auto d = std::ranges::find(meta->depots, id, &MetaDepot::manifest);
            const auto text = read_all(*store_->gog_root() / manifest_rel(id), kMaxDepotManifestBytes);
            if (d == meta->depots.end() || !text) {
                return std::unexpected(api::ErrorCode::unsupported_format);
            }
            const json::value doc = json::parse(*text, ec);
            auto content =
                ec ? std::unexpected(api::ErrorCode::unsupported_format) : parse_depot_manifest(doc);
            if (!content) {
                return std::unexpected(content.error());
            }
            const std::size_t box = w.containers.size();
            if (!content->sfc.empty()) {
                w.containers.push_back(std::move(content->sfc));
            }
            for (CdnFile& f : content->files) {
                f.container = box;  // każdy depot ma własny kontener (offsety `sfcRef` wskazują w niego)
            }
            const std::string key = unit_key(*d);
            auto [it, fresh] = units.try_emplace(key);
            if (fresh) {
                it->second.depot = *d;
                it->second.key = key;
            }
            std::ranges::move(content->files, std::back_inserter(it->second.files));
        }
        for (auto& [k, u] : units) {
            w.units.push_back(std::move(u));
        }
        // Zależności: jednostka na zależność; v1 przenosi pliki pod `targetDir` (`v1RedistTargets` w meta).
        const json::object* mo = meta_doc.if_object();
        const json::value* targets = mo == nullptr ? nullptr : mo->if_contains("v1RedistTargets");
        std::string_view dl = dep_list;
        while (!dl.empty()) {
            const std::string entry(dl.substr(0, dl.find(',')));
            dl = dl.find(',') == std::string_view::npos ? std::string_view{} : dl.substr(dl.find(',') + 1);
            std::vector<std::string> part;
            for (std::size_t at = 0;;) {
                const auto next = entry.find(':', at);
                part.push_back(entry.substr(at, next - at));
                if (next == std::string::npos) {
                    break;
                }
                at = next + 1;
            }
            if (part.size() != 4) {
                return std::unexpected(api::ErrorCode::internal);
            }
            const auto text = read_all(*store_->gog_root() / manifest_rel(part[1]), kMaxDepotManifestBytes);
            const json::value doc = text ? json::parse(*text, ec) : json::value{};
            auto content =
                !text || ec ? std::unexpected(api::ErrorCode::unsupported_format) : parse_depot_manifest(doc);
            if (!content) {
                return std::unexpected(content.error());
            }
            const std::size_t box = w.containers.size();
            if (!content->sfc.empty()) {
                w.containers.push_back(std::move(content->sfc));
            }
            for (CdnFile& f : content->files) {
                f.container = box;
            }
            const json::value* t = targets != nullptr && targets->is_object()
                                       ? targets->get_object().if_contains(part[0])
                                       : nullptr;
            move_under(content->files, t != nullptr && t->is_string() ? std::string_view(t->get_string())
                                                                      : std::string_view{});
            Unit u;
            u.depot.manifest = part[1];
            for (std::string_view b = part[3]; !b.empty();) {
                u.depot.bitness.emplace_back(b.substr(0, b.find('+')));
                b = b.find('+') == std::string_view::npos ? std::string_view{} : b.substr(b.find('+') + 1);
            }
            u.key = "dep:" + part[0];
            u.redist = part[0];
            u.installer = part[2] == "i";
            u.files = std::move(content->files);
            w.units.push_back(std::move(u));
        }
        for (std::size_t i = 0; i < w.units.size(); ++i) {
            for (std::size_t j = 0; j < w.units[i].files.size(); ++j) {
                w.order.emplace_back(i, j);
            }
        }
        return {};
    });
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    work_ = std::move(w);
    return &*work_;
}

// --------------------------------------------------------------------------------------------- build v1
namespace {

json::object chunk_json(const CdnChunk& c) {
    json::object o{{"compressedMd5", crypto::to_hex(c.md5c)}, {"compressedSize", c.csize}, {"size", c.size}};
    if (c.md5) {
        o["md5"] = crypto::to_hex(*c.md5);
    }
    return o;
}

// Wynik jednego zapytania (albo kilku dla dużego pliku) bez bazy.
struct V1Out {
    std::map<V1Key, std::vector<CdnChunk>> done;
    std::vector<infra::GogChunk> stored;
    api::ErrorCode error = api::ErrorCode::upstream_unavailable;
    std::string what;
    bool ok = false;
};

}  // namespace

JobStep GogIngest::convert(app::JobContext& ctx, const std::string& pid) {
    auto depots = ctx.checkpoint("depots");
    auto ts = ctx.checkpoint("v1ts");
    if (!depots || !ts) {
        return retry("baza: stan pobierania v1");
    }
    if (!*depots || !*ts || (*ts)->empty()) {
        return fail(pid, api::ErrorCode::internal, "stan pobierania v1");
    }
    const fs::path dir = work_dir(pid) / "v1";

    // Bez blokady: manifesty v1 i gotowe paczki (`done-<n>.json`: manifest v2, ścieżka = `gid/offset/size`).
    struct Depot {
        std::string id;
        std::vector<V1File> files;
    };
    struct State {
        std::vector<Depot> depots;
        std::map<V1Key, std::vector<CdnChunk>> done;
        std::size_t batches = 0;
        bool ok = false;
    };
    State st = app::DbLock::unlocked([&] {
        State s;
        const auto meta_text = read_all(work_dir(pid) / "meta.json", kMaxMetaBytes);
        boost::system::error_code ec;
        const json::value meta_doc = meta_text ? json::parse(*meta_text, ec) : json::value{};
        auto meta =
            meta_text && !ec ? parse_meta(meta_doc) : std::unexpected(api::ErrorCode::unsupported_format);
        if (!meta) {
            return s;
        }
        std::string_view rest = **depots;
        while (!rest.empty()) {
            const std::string id(rest.substr(0, rest.find(',')));
            rest = rest.find(',') == std::string_view::npos ? std::string_view{}
                                                            : rest.substr(rest.find(',') + 1);
            const auto d = std::ranges::find(meta->depots, id, &MetaDepot::manifest);
            const auto text = read_all(dir / (id + ".json"), kMaxDepotManifestBytes);
            const json::value doc = text ? json::parse(*text, ec) : json::value{};
            auto files = d == meta->depots.end() || !text || ec
                             ? std::unexpected(api::ErrorCode::unsupported_format)
                             : parse_v1_manifest(doc, d->product_id);
            if (!files) {
                return s;
            }
            s.depots.push_back({id, std::move(*files)});
        }
        for (;; ++s.batches) {
            const auto text =
                read_all(dir / ("done-" + std::to_string(s.batches) + ".json"), kMaxDepotManifestBytes);
            const json::value doc = text ? json::parse(*text, ec) : json::value{};
            auto got =
                !text || ec ? std::unexpected(api::ErrorCode::unsupported_format) : parse_depot_manifest(doc);
            if (!got) {
                break;  // brak albo urwany zapis: ta paczka od nowa
            }
            for (CdnFile& f : got->files) {
                const auto a = f.path.find('/');
                const auto b = a == std::string::npos ? std::string::npos : f.path.find('/', a + 1);
                if (a == std::string::npos || b == std::string::npos) {
                    continue;
                }
                std::uint64_t off = 0;
                std::uint64_t len = 0;
                const auto r1 = std::from_chars(f.path.data() + a + 1, f.path.data() + b, off);
                const auto r2 = std::from_chars(f.path.data() + b + 1, f.path.data() + f.path.size(), len);
                if (r1.ec != std::errc{} || r1.ptr != f.path.data() + b || r2.ec != std::errc{} ||
                    r2.ptr != f.path.data() + f.path.size()) {
                    continue;
                }
                s.done[{f.path.substr(0, a), off, len}] = std::move(f.chunks);
            }
        }
        s.ok = true;
        return s;
    });
    if (!st.ok) {
        return fail(pid, api::ErrorCode::internal, "stan pobierania v1");
    }
    std::map<V1Key, std::vector<crypto::Md5Digest>> expect;  // MD5 z manifestów v1 dla zakresu
    for (const Depot& d : st.depots) {
        for (const V1File& f : d.files) {
            if (f.size > 0) {
                auto& e = expect[{f.gid, f.offset, f.size}];
                if (f.md5) {
                    e.push_back(*f.md5);
                }
            }
        }
    }
    std::vector<V1Key> todo;
    for (const auto& [k, md5s] : expect) {
        if (!st.done.contains(k)) {
            todo.push_back(k);
        }
    }

    if (todo.empty()) {  // wszystko pobrane: manifesty depotów w kształcie v2 i dalej jak v2
        for (const Depot& d : st.depots) {
            json::array items;
            for (const V1File& f : d.files) {
                json::array chunks;
                if (f.size > 0) {
                    const auto dit = st.done.find({f.gid, f.offset, f.size});
                    if (dit == st.done.end()) {
                        return retry("brak pocietych chunkow v1 " + f.path);
                    }
                    for (const CdnChunk& c : dit->second) {
                        chunks.push_back(chunk_json(c));
                    }
                }
                json::object it{{"type", "DepotFile"}, {"path", f.path}, {"chunks", std::move(chunks)}};
                if (f.support) {
                    it["flags"] = json::array{"support"};
                }
                items.push_back(std::move(it));
            }
            const std::string text = json::serialize(
                json::object{{"version", 2}, {"depot", json::object{{"items", std::move(items)}}}});
            if (!store_->write_gog_file(manifest_rel(d.id), as_u8(text))) {
                return retry("zapis manifestu depotu");
            }
        }
        if (auto r = ctx.set_checkpoint("phase", "chunks"); !r) {
            return retry("baza: " + r.error().message);
        }
        return more();
    }

    // Paczka: zapytania po kolei, aż suma plików ≥ `kBatchBytes` albo `kBatchFiles` plików.
    std::vector<V1Unit> batch;
    std::uint64_t bytes = 0;
    std::size_t files = 0;
    for (V1Unit& u : v1_units(todo)) {
        if (!batch.empty() && (bytes >= kBatchBytes || files >= kBatchFiles)) {
            break;
        }
        for (const auto& [off, size] : u.files) {
            bytes += size;
        }
        files += u.files.size();
        batch.push_back(std::move(u));
    }
    std::map<std::string, std::vector<std::vector<std::string>>> candidates;  // gid → adresy dla `tail`
    for (const V1Unit& u : batch) {
        if (v1_urls_.contains(u.gid) || candidates.contains(u.gid)) {
            continue;
        }
        for (const std::string& tail : {std::string("main.bin"), u.gid + "/main.bin"}) {
            auto links = api_->secure_link_v1(u.gid, **ts, tail);
            if (!links) {
                return fail(pid, links.error(), "secure_link v1");
            }
            candidates[u.gid].push_back(std::move(*links));
        }
    }

    // Bez blokady: wybór wariantu adresu, zapytania Range, cięcie na chunki, zapis plików chunków.
    const auto range = [this, &pid](const std::string& url, std::uint64_t start,
                                    std::uint64_t len) -> std::optional<std::string> {
        net::PublicRequest req;
        req.connection_group = pid;  // utrzymane połączenia tylko w obrębie jednej gry
        req.url = url;
        const std::string want = std::to_string(start) + "-" + std::to_string(start + len - 1);
        req.headers.emplace_back("Range", "bytes=" + want);
        auto res = cdn_(req);
        if (!res || res->result_int() != 206 || res->body().size() != len ||
            !std::string_view((*res)[boost::beast::http::field::content_range])
                 .starts_with("bytes " + want + "/")) {
            return std::nullopt;  // bez prawdziwego 206 nie wiadomo, które bajty przyszły
        }
        return std::move(res->body());
    };
    std::vector<V1Out> outs = app::DbLock::unlocked([&] {
        for (const auto& [gid, lists] : candidates) {
            for (const auto& list : lists) {
                for (const std::string& url : list) {
                    if (!v1_urls_.contains(gid) && range(url, 0, 1)) {
                        v1_urls_[gid] = url;
                    }
                }
            }
        }
        const auto one = [&](const V1Unit& u) -> V1Out {
            V1Out out;
            const auto url = v1_urls_.find(u.gid);
            if (url == v1_urls_.end()) {
                out.what = "main.bin produktu " + u.gid + " niedostępny na CDN";
                return out;
            }
            const auto cut = [&](std::string_view data, std::vector<CdnChunk>& chunks, crypto::Md5& whole) {
                for (std::size_t at = 0; at < data.size(); at += kV1Chunk) {
                    const auto piece = as_u8(data.substr(at, kV1Chunk));
                    const auto comp = manifest::deflate_chunk(piece);
                    const auto md5c = crypto::md5(comp);
                    if (comp.empty() || !store_->write_gog_chunk(md5c, comp)) {
                        return false;
                    }
                    out.stored.push_back({md5c, comp.size(), piece.size(), crypto::sha256(piece)});
                    chunks.push_back({md5c, crypto::md5(piece), piece.size(), comp.size()});
                    whole.update(piece);
                }
                return true;
            };
            const std::uint64_t first = u.files.front().first;
            std::optional<std::string> body;
            if (u.files.size() > 1) {  // pliki z przerwami w jednym zapytaniu (≤ kV1Span)
                body = range(url->second, first, u.files.back().first + u.files.back().second - first);
                if (!body) {
                    out.what = "zakres main.bin produktu " + u.gid;
                    return out;
                }
            }
            for (const auto& [off, size] : u.files) {
                std::vector<CdnChunk> chunks;
                crypto::Md5 whole;
                for (std::uint64_t pos = 0; pos < size; pos += kV1Span) {  // duży plik: kilka zapytań
                    const std::uint64_t len = std::min(kV1Span, size - pos);
                    std::optional<std::string> part;
                    if (!body) {
                        part = range(url->second, off + pos, len);
                        if (!part) {
                            out.what = "zakres main.bin produktu " + u.gid;
                            return out;
                        }
                    }
                    const std::string_view data =
                        body ? std::string_view(*body).substr(off - first + pos, len) : *part;
                    if (!cut(data, chunks, whole)) {
                        out.error = api::ErrorCode::internal;
                        out.what = "zapis chunka v1";
                        return out;
                    }
                }
                const auto md5 = whole.finalize();
                const auto eit = expect.find({u.gid, off, size});
                if (eit != expect.end()) {
                    for (const crypto::Md5Digest& e : eit->second) {
                        if (e != md5) {
                            out.error = api::ErrorCode::unsupported_format;
                            out.what =
                                "MD5 pliku z main.bin produktu " + u.gid + " niezgodny z manifestem v1";
                            return out;
                        }
                    }
                }
                out.done[{u.gid, off, size}] = std::move(chunks);
            }
            out.ok = true;
            return out;
        };
        return run_parallel<V1Out>(batch.size(), kParallel, [&](std::size_t i) { return one(batch[i]); }, {});
    });
    json::array items;
    for (const V1Out& o : outs) {
        if (!o.ok) {
            v1_urls_.clear();  // podpis adresu mógł wygasnąć: przy ponowieniu nowy
            return fail(pid, o.error, o.what);
        }
        if (auto r = store_->record_gog_chunks(o.stored, now_()); !r) {
            return retry("baza: " + r.error().message);
        }
        for (const auto& [k, chunks] : o.done) {
            json::array cs;
            for (const CdnChunk& c : chunks) {
                cs.push_back(chunk_json(c));
            }
            items.push_back(json::object{{"type", "DepotFile"},
                                         {"path", std::get<0>(k) + "/" + std::to_string(std::get<1>(k)) +
                                                      "/" + std::to_string(std::get<2>(k))},
                                         {"chunks", std::move(cs)}});
        }
    }
    const std::string text =
        json::serialize(json::object{{"depot", json::object{{"items", std::move(items)}}}});
    if (!store_->write_gog_file(
            fs::path("work") / pid / "v1" / ("done-" + std::to_string(st.batches) + ".json"), as_u8(text))) {
        return retry("zapis stanu pobierania v1");
    }
    const auto all = static_cast<std::int64_t>(expect.size());
    const auto now_done = all - static_cast<std::int64_t>(todo.size()) + static_cast<std::int64_t>(files);
    if (auto r = ctx.set_progress(std::min(now_done, all), all, "v1"); !r) {
        return retry("baza: " + r.error().message);
    }
    return more();
}

// ------------------------------------------------------------------------------------------------ chunki
std::optional<JobStep> GogIngest::ensure(const std::string& pid, const std::vector<CdnChunk>& want,
                                         std::map<ChunkKey, infra::StoredChunk>& known,
                                         const std::string& owner, Progress& progress) {
    // Pod blokadą: co już jest w bazie, czego brak.
    const auto check_t0 = Clock::now();
    std::vector<CdnChunk> missing;
    for (const CdnChunk& c : want) {
        if (known.contains(key_of(c)) || std::ranges::find(missing, key_of(c), [](const CdnChunk& m) {
                                             return key_of(m);
                                         }) != missing.end()) {
            continue;
        }
        auto sha = store_->find_gog_chunk(c.md5c, c.csize, c.size);
        if (!sha) {
            return retry("baza: " + sha.error().message);
        }
        auto stored =
            *sha ? store_->find_chunk(**sha) : infra::ContentResult<std::optional<infra::StoredChunk>>{};
        if (!stored) {
            return retry("baza: " + stored.error().message);
        }
        if (*stored) {
            known.emplace(key_of(c), **stored);
        } else {
            missing.push_back(c);
        }
    }
    if (missing.empty()) {
        return std::nullopt;
    }
    const bool dependency = owner.empty();
    progress.check_ns += ns_between(check_t0, Clock::now());
    const auto link_t0 = Clock::now();
    auto links = dependency ? api_->dependency_links() : api_->secure_link(owner);
    progress.link_ns += ns_between(link_t0, Clock::now());
    if (!links) {
        return fail(pid, links.error(), dependency ? "open_link zależności" : "secure_link " + owner);
    }
    if (links->empty()) {
        return fail(pid, api::ErrorCode::unsupported_format, "secure_link bez adresu https");
    }
    const std::vector<std::string> bases = std::move(*links);

    // Bez blokady: plik w magazynie albo CDN, weryfikacja, zapis; `kParallel` wątków.
    Clock::time_point par_end{};
    std::vector<Fetched> fetched = app::DbLock::unlocked([&] {
        const auto one = [&](const CdnChunk& c) -> Fetched {
            Fetched f;
            const std::string hex = hex_of(c.md5c);
            if (const auto local =
                    read_all(*store_->gog_root() / infra::ContentStore::gog_chunk_rel(c.md5c), c.csize)) {
                if (auto ok = infra::ContentStore::verify_gog_chunk(as_u8(*local), c.md5c, c.size, c.md5)) {
                    f.chunk = *ok;
                    return f;
                }
            }
            // 5d-15: do `kChunkAttempts` rund po wszystkich adresach CDN, zanim paczka się nie uda (przy 16
            // połączeniach pojedyncze odmowy CDN); powód ostatniej porażki w komunikacie i logu.
            std::string last = "brak adresu CDN";
            bool gone = !bases.empty();  // każda odpowiedź 403/404
            for (int attempt = 0; attempt < kChunkAttempts; ++attempt) {
                if (stopping_ && stopping_()) {
                    last = "serwer się zamyka";
                    gone = false;  // to nie wycofany plik
                    break;
                }
                if (attempt > 0) {
                    std::this_thread::sleep_for(kChunkRetryBase * attempt);  // odstęp ponowienia sieci
                }
                bool blocked = false;
                std::size_t damaged = 0;  // adresy ze złą treścią; na każdym = zły manifest, nie kopia
                for (const std::string& base : bases) {
                    net::PublicRequest req;
                    req.connection_group = pid;  // utrzymane połączenia tylko w obrębie jednej gry
                    req.url = base + "/" + *galaxy_path(hex);
                    const auto t0 = Clock::now();
                    auto res = cdn_(req);
                    const auto t1 = Clock::now();
                    progress.net_ns += ns_between(t0, t1);
                    if (!res || res->result_int() != 200) {
                        const std::string_view rest = std::string_view(base).substr(base.find("//") + 2);
                        const std::string host(rest.substr(0, rest.find('/')));
                        last = res ? "HTTP " + std::to_string(res->result_int()) + " z " + host
                                   : "sieć (" + host + "): " + res.error().message;
                        gone = gone && res && (res->result_int() == 403 || res->result_int() == 404);
                        blocked = blocked || (!res && res.error().code == net::NetErrc::blocked);
                        continue;
                    }
                    if (res->body().size() != c.csize) {
                        last = "rozmiar niezgodny z manifestem";
                        gone = false;
                        ++damaged;
                        continue;
                    }
                    auto ok =
                        infra::ContentStore::verify_gog_chunk(as_u8(res->body()), c.md5c, c.size, c.md5);
                    const auto t2 = Clock::now();
                    progress.verify_ns += ns_between(t1, t2);
                    if (!ok) {
                        last = ok.error().message;
                        gone = false;
                        ++damaged;
                        continue;
                    }
                    const bool written = store_->write_gog_chunk(c.md5c, as_u8(res->body())).has_value();
                    progress.write_ns += ns_between(t2, Clock::now());
                    if (!written) {
                        f.error = api::ErrorCode::internal;
                        f.what = "zapis chunka " + hex;
                        return f;
                    }
                    progress.got += c.csize;
                    ++progress.count;
                    f.chunk = *ok;
                    return f;
                }
                if (damaged != 0 && damaged == bases.size()) {
                    f.error = api::ErrorCode::unsupported_format;
                    f.what = "chunk ";
                    f.what.append(hex).append(": ").append(last);
                    return f;
                }
                if (blocked) {
                    break;  // host spoza listy dozwolonych: ponowienie nic nie da
                }
            }
            f.what = "chunk " + hex + ": " + last;
            f.gone = gone;
            return f;
        };
        const auto par_t0 = Clock::now();
        auto out = run_parallel<Fetched>(
            missing.size(), kParallel, [&](std::size_t i) { return one(missing[i]); }, progress.tick);
        par_end = Clock::now();
        progress.parallel_ns += ns_between(par_t0, par_end);
        return out;
    });
    const auto record_t0 = Clock::now();
    progress.relock_ns += ns_between(par_end, record_t0);  // powrót blokady bazy (inne zadania)
    const auto record_ns = [&] { progress.record_ns += ns_between(record_t0, Clock::now()); };
    std::vector<infra::GogChunk> got;
    got.reserve(fetched.size());
    for (std::size_t i = 0; i < fetched.size(); ++i) {
        if (!fetched[i].chunk) {
            if (fetched[i].gone) {
                progress.gone = missing[i];
            }
            return fail(pid, fetched[i].error, fetched[i].what);
        }
        got.push_back(*fetched[i].chunk);
    }
    const auto insert_t0 = Clock::now();
    if (auto r = store_->record_gog_chunks(got, now_()); !r) {
        return retry("baza: " + r.error().message);
    }
    progress.insert_ns += ns_between(insert_t0, Clock::now());
    for (std::size_t i = 0; i < got.size(); ++i) {
        auto stored = store_->find_chunk(got[i].sha256);
        if (!stored || !*stored) {
            return retry("baza: chunk po zapisie");
        }
        known.emplace(key_of(missing[i]), **stored);
    }
    record_ns();
    return std::nullopt;
}

JobStep GogIngest::chunks(app::JobContext& ctx, const std::string& pid) {
    auto loaded = load(ctx, pid);
    if (!loaded) {
        return fail(pid, loaded.error(), "stan pobierania");
    }
    const Work& w = **loaded;
    const auto skipped = skipped_units(ctx);
    if (!skipped) {
        return retry("baza danych");
    }
    const auto skip_file = [&](std::size_t i) { return skipped->contains(w.units[w.order[i].first].key); };
    const auto file_at = [&w](std::size_t i) -> const CdnFile& {
        return w.units[w.order[i].first].files[w.order[i].second];
    };
    const fs::path results = work_dir(pid) / "files.bin";
    std::size_t pos = 0;
    if (pending_ && pending_->job == ctx.job().id) {
        pos = pending_->end;  // poprzednia paczka liczona w tle: `files.bin` jeszcze bez niej
    } else {
        std::string done =
            read_all(results, std::uintmax_t{manifest::kMaxFiles} * kRecord).value_or(std::string{});
        if (done.size() % kRecord != 0) {  // urwany zapis: ostatni plik liczony od nowa
            done.resize(done.size() - (done.size() % kRecord));
            std::ofstream(results, std::ios::binary | std::ios::trunc)
                .write(done.data(), static_cast<std::streamsize>(done.size()));
        }
        pos = done.size() / kRecord;
    }
    const std::size_t total = w.order.size();
    std::size_t end = pos;
    std::uint64_t bytes = 0;
    while (end < total && end - pos < kBatchFiles && (end == pos || bytes < kBatchBytes)) {
        if (!file_at(end).sfc) {
            for (const CdnChunk& c : file_at(end).chunks) {
                bytes += c.csize;
            }
        }
        ++end;
    }

    // Chunki zwykłych plików i kontenerów SFC paczki (mikrochunki plików z `sfcRef` nie są pobierane).
    std::vector<std::size_t> boxes;
    std::map<std::string, std::vector<CdnChunk>> want;  // produkt (secure_link) → chunki; "" = zależności
    const auto owner_of = [&w](std::size_t i) {
        const Unit& u = w.units[w.order[i].first];
        return u.redist.empty() ? u.depot.product_id : std::string{};
    };
    for (std::size_t i = pos; i < end; ++i) {
        if (skip_file(i)) {
            continue;  // 5d-16: język pominięty w tej wersji gry
        }
        const CdnFile& f = file_at(i);
        auto& into = want[owner_of(i)];
        if (!f.sfc) {
            into.insert(into.end(), f.chunks.begin(), f.chunks.end());
        } else if (f.sfc->size > 0 && std::ranges::find(boxes, f.container) == boxes.end()) {
            boxes.push_back(f.container);
            into.insert(into.end(), w.containers[f.container].begin(), w.containers[f.container].end());
        }
    }
    // Postęp w bajtach (skompresowane chunki z manifestu, kontener SFC raz): pliki gotowe + pobrane w paczce,
    // zapis co sekundę (wymaganie użytkownika 2026-12-14: widać, że pobieranie trwa).
    const auto bytes_until = [&](std::size_t k) {
        std::uint64_t sum = 0;
        std::vector<bool> box_seen(w.containers.size(), false);
        for (std::size_t i = 0; i < k; ++i) {
            const CdnFile& f = file_at(i);
            if (!f.sfc) {
                for (const CdnChunk& c : f.chunks) {
                    sum += c.csize;
                }
            } else if (f.sfc->size > 0 && !box_seen[f.container]) {
                box_seen[f.container] = true;
                for (const CdnChunk& c : w.containers[f.container]) {
                    sum += c.csize;
                }
            }
        }
        return sum;
    };
    const std::uint64_t all_bytes = bytes_until(total);
    const std::uint64_t base_bytes = bytes_until(pos);
    const std::uint64_t end_bytes = bytes_until(end);
    Progress progress;
    progress.tick = [&] {
        const std::uint64_t now_bytes = std::min(base_bytes + progress.got.load(), end_bytes);
        app::DbLock::relocked([&] {
            std::ignore = ctx.set_progress(static_cast<std::int64_t>(now_bytes),
                                           static_cast<std::int64_t>(all_bytes), "chunks");
        });
    };
    const auto batch_start = Clock::now();
    std::map<ChunkKey, infra::StoredChunk> known;
    for (const auto& [owner, chunks] : want) {
        if (auto failed = ensure(pid, chunks, known, owner, progress)) {
            if (progress.gone) {
                if (auto skip = skip_language(ctx, pid, w, pos, end, *progress.gone, *skipped)) {
                    return *skip;
                }
            }
            return *failed;
        }
    }

    std::int64_t sfc_ns = 0;
    const auto sfc_t0 = Clock::now();
    // Bez blokady: kontener po kontenerze rozpakowany w pamięci, wycinki sprawdzone z manifestem.
    struct Box {
        crypto::Sha256Digest id{};
        std::uint64_t size = 0;
        std::vector<crypto::Sha256Digest> parts;
        std::vector<infra::SfcSlice> slices;
    };
    std::map<std::size_t, std::optional<crypto::Sha256Digest>>
        slice_of;  // plik → SHA-256 wycinka (brak = zapas)
    auto opened = app::DbLock::unlocked([&]() -> infra::ContentResult<std::vector<Box>> {
        std::vector<Box> out;
        for (const std::size_t b : boxes) {
            Box box;
            std::vector<const infra::StoredChunk*> stored;
            for (const CdnChunk& c : w.containers[b]) {
                const auto kit = known.find(key_of(c));
                if (kit == known.end()) {
                    return std::unexpected(
                        infra::ContentError{infra::ContentErrc::invalid, "brak chunka kontenera SFC"});
                }
                stored.push_back(&kit->second);
                box.parts.push_back(kit->second.sha256);
            }
            if (!open_sfc_ || open_sfc_->parts != box.parts) {
                open_sfc_.reset();  // najpierw zwolnij poprzedni: w pamięci jest najwyżej jeden kontener
                OpenSfc next{box.parts, {}, {}};
                for (const infra::StoredChunk* sc : stored) {
                    auto part = store_->read_chunk_data(*sc);
                    if (!part) {
                        return std::unexpected(part.error());
                    }
                    next.data.insert(next.data.end(), part->begin(), part->end());
                }
                next.id = crypto::sha256(next.data);
                open_sfc_ = std::move(next);
            }
            const std::vector<std::uint8_t>& data = open_sfc_->data;
            box.size = data.size();
            box.id = open_sfc_->id;
            for (std::size_t i = pos; i < end; ++i) {
                const CdnFile& f = file_at(i);
                if (!f.sfc || f.sfc->size == 0 || f.container != b) {
                    continue;
                }
                if (!slice_matches(f, data)) {
                    slice_of[i] = std::nullopt;
                    continue;
                }
                const auto sha = crypto::sha256(std::span(data).subspan(f.sfc->offset, f.sfc->size));
                box.slices.push_back({sha, f.sfc->offset, f.sfc->size});
                slice_of[i] = sha;
            }
            out.push_back(std::move(box));
        }
        return out;
    });
    sfc_ns += ns_between(sfc_t0, Clock::now());
    if (end == total) {
        open_sfc_.reset();
    }
    if (!opened) {
        return retry("kontener SFC: " + opened.error().message);
    }
    const auto slices_t0 = Clock::now();
    for (const Box& box : *opened) {
        if (box.slices.empty()) {
            continue;
        }
        if (auto r = store_->record_sfc(box.id, box.size, box.parts, box.slices); !r) {
            return retry("baza: " + r.error().message);
        }
    }
    const std::int64_t slices_ns = ns_between(slices_t0, Clock::now());
    // Wycinek niezgodny z manifestem: ten plik dostaje swoje mikrochunki (decyzja użytkownika 2026-12-08).
    std::map<std::string, std::vector<CdnChunk>> spare;
    for (const auto& [i, sha] : slice_of) {
        if (sha) {
            continue;
        }
        if (file_at(i).chunks.empty()) {
            return fail(pid, api::ErrorCode::unsupported_format, "wycinek SFC niezgodny: " + file_at(i).path);
        }
        std::cerr << "es-server: GOG " << pid
                  << ": wycinek SFC niezgodny, plik pobierany osobno: " << file_at(i).path << '\n';
        auto& into = spare[owner_of(i)];
        into.insert(into.end(), file_at(i).chunks.begin(), file_at(i).chunks.end());
    }
    for (const auto& [owner, chunks] : spare) {
        if (auto failed = ensure(pid, chunks, known, owner, progress)) {
            if (progress.gone) {
                if (auto skip = skip_language(ctx, pid, w, pos, end, *progress.gone, *skipped)) {
                    return *skip;
                }
            }
            return *failed;
        }
    }

    // Rekordy plików paczki: wycinek SFC albo SHA-256 z treści chunków (sprawdzanych przy odczycie). Liczone
    // w tle, gdy pobiera się następna paczka (decyzja użytkownika 2026-12-14: przy pliku ~16 GB sieć stała 36
    // s); ostatnia paczka od razu. Zapis do `files.bin` po zapisie poprzedniej paczki.
    std::vector<HashIn> files(end - pos);
    for (std::size_t i = pos; i < end; ++i) {
        const CdnFile& f = file_at(i);
        const auto slice = slice_of.find(i);
        HashIn& h = files[i - pos];
        if (skip_file(i)) {
            h.kind = 2;  // pominięty (5d-16): miejsce w `files.bin` zostaje, plik nie trafia do indeksu
        } else if (f.sfc && f.sfc->size == 0) {
            h.kind = 1;
            h.d = crypto::sha256(std::string_view{});
        } else if (slice != slice_of.end() && slice->second) {
            h.kind = 1;
            h.d = *slice->second;
        } else {
            for (const CdnChunk& c : f.chunks) {
                const auto kit = known.find(key_of(c));
                if (kit == known.end()) {
                    return retry("brak chunka paczki");
                }
                h.chunks.push_back(kit->second);
            }
        }
    }
    const auto downloaded = Clock::now();
    if (auto prev = join_pending(ctx.job().id); !prev) {
        return retry("chunki: " + prev.error().message);
    }
    log_batch(pid,
              {progress.count.load(), progress.got.load(), progress.net_ns.load(), progress.verify_ns.load(),
               progress.write_ns.load(), progress.link_ns, progress.parallel_ns, progress.relock_ns,
               progress.record_ns, progress.check_ns, progress.insert_ns, slices_ns, sfc_ns},
              ns_between(batch_start, downloaded), ns_between(downloaded, Clock::now()));
    if (end < total) {
        std::vector<infra::ChunkLease> leases;
        for (const HashIn& f : files) {
            for (const infra::StoredChunk& c : f.chunks) {
                leases.push_back(store_->lease_stored(c));
            }
        }
        pending_ = Pending{ctx.job().id, end,
                           std::async(std::launch::async, [store = store_, files = std::move(files), results,
                                                           leases = std::move(leases), pid] {
                               const auto t0 = Clock::now();
                               auto r = hash_files(*store, kHashWorkers, files, results);
                               log_hash(pid, ns_between(t0, Clock::now()), true);
                               return r;
                           })};
    } else {
        const auto t0 = Clock::now();
        auto written =
            app::DbLock::unlocked([&] { return hash_files(*store_, kHashWorkers, files, results); });
        log_hash(pid, ns_between(t0, Clock::now()), false);
        if (!written) {
            return retry("chunki: " + written.error().message);
        }
    }
    if (auto r = ctx.set_progress(static_cast<std::int64_t>(end_bytes), static_cast<std::int64_t>(all_bytes),
                                  "chunks");
        !r) {
        return retry("baza: " + r.error().message);
    }
    if (end == total) {
        if (auto r = ctx.set_checkpoint("phase", "finish"); !r) {
            return retry("baza: " + r.error().message);
        }
    }
    return more();
}

// ------------------------------------------------------------------------------------------------- koniec
std::optional<JobStep> GogIngest::publish(const std::string& pid, const manifest::EsIndex& index,
                                          const std::string& title) {
    if (auto v = manifest::validate(index); !v) {
        return fail(pid, api::ErrorCode::unsupported_format,
                    "indeks " + index.package_id + ": " + v.error().detail);
    }
    const std::string canonical = manifest::serialize(index);
    const std::int64_t now = now_();
    auto version = store_->stage_version(canonical, index.package_id, title, now);
    if (!version) {
        return fail(pid, api::ErrorCode::unsupported_format, "wersja: " + version.error().message);
    }
    auto current = store_->current_index(index.package_id);
    if (!current) {
        return retry("baza: " + current.error().message);
    }
    // Ponowienie po udanym `commit_version` (stage zwraca istniejącą wersję): drugi commit byłby `invalid`.
    if (*current != manifest::document_hash(canonical)) {
        if (auto r = store_->commit_version(*version, now, kGraceMs); !r) {
            return retry("wersja: " + r.error().message);
        }
    }
    return std::nullopt;
}

std::optional<JobStep> GogIngest::skip_language(app::JobContext& ctx, const std::string& pid, const Work& w,
                                                std::size_t pos, std::size_t end, const CdnChunk& gone,
                                                std::set<std::string> skipped) {
    const auto lang_only = [](const Unit& u) {
        return u.redist.empty() && u.depot.languages.size() == 1 && u.depot.languages.front() != "*";
    };
    std::set<std::size_t> hit;  // jednostki z plikiem w tej paczce, który potrzebuje chunka `gone`
    for (std::size_t i = pos; i < end; ++i) {
        const auto [ui, fi] = w.order[i];
        const CdnFile& f = w.units[ui].files[fi];
        const auto uses = [&](const std::vector<CdnChunk>& cs) {
            return std::ranges::any_of(cs, [&](const CdnChunk& c) { return key_of(c) == key_of(gone); });
        };
        if (uses(f.chunks) || (f.sfc && uses(w.containers[f.container]))) {
            hit.insert(ui);
        }
    }
    if (hit.empty()) {
        return std::nullopt;
    }
    for (const std::size_t ui : hit) {
        const Unit& u = w.units[ui];
        if (!lang_only(u)) {
            return std::nullopt;  // depot wspólny albo zależność: bez niego gra nie działa
        }
        const bool other = std::ranges::any_of(w.units, [&](const Unit& o) {
            return lang_only(o) && o.depot.product_id == u.depot.product_id &&
                   !hit.contains(static_cast<std::size_t>(&o - w.units.data())) && !skipped.contains(o.key);
        });
        if (!other) {
            return std::nullopt;  // jedyny pozostały język produktu
        }
    }
    std::string text;
    for (const std::size_t ui : hit) {
        skipped.insert(w.units[ui].key);
        std::cerr << "es-server: GOG " << pid << ": pomijam jezyk " << w.units[ui].depot.languages.front()
                  << " (depot " << w.units[ui].key << "): CDN GOG nie wydaje chunka " << hex_of(gone.md5c)
                  << '\n';
    }
    for (const std::string& k : skipped) {
        text += k + '\n';
    }
    if (auto r = ctx.set_checkpoint("skipped_units", text); !r) {
        return retry("baza: " + r.error().message);
    }
    return JobStep{JobOutcome::more, {}};  // ta sama paczka jeszcze raz, bez pominiętych plików
}

JobStep GogIngest::finish(app::JobContext& ctx, const std::string& pid) {
    if (auto r = ctx.set_progress(0, 0, "finish"); !r) {
        return retry("baza: " + r.error().message);
    }
    auto loaded = load(ctx, pid);
    if (!loaded) {
        return fail(pid, loaded.error(), "stan pobierania");
    }
    const Work& w = **loaded;
    const auto shas = read_all(work_dir(pid) / "files.bin", w.order.size() * kRecord);
    if (!shas || shas->size() != w.order.size() * kRecord) {
        return fail(pid, api::ErrorCode::internal, "niepełny files.bin");
    }
    const auto skipped = skipped_units(ctx);
    if (!skipped) {
        return retry("baza danych");
    }
    std::map<ChunkKey, crypto::Sha256Digest> chunk_sha;
    manifest::EsIndex index;
    index.package_kind = api::PackageKind::gog_game;
    index.package_id = "gog:" + pid;
    auto label = ctx.checkpoint("label");
    index.release_label = label && *label && !(*label)->empty() ? **label : w.build;
    index.source_type = api::ReleaseSourceType::gog_build;
    index.source_fields = json::object{{"build_id", w.build}};
    // Nazwy DLC obecnych w jednostkach (5c-8): klient pokazuje je w wyborze DLC.
    json::object dlc_names;
    for (const Unit& u : w.units) {
        const std::string& p = u.depot.product_id;
        if (u.redist.empty() && p != pid && !p.empty()) {
            const auto name = w.names.find(p);
            dlc_names[p] = name != w.names.end() ? name->second : p;
        }
    }
    if (!dlc_names.empty()) {
        index.source_fields["dlc_names"] = std::move(dlc_names);
    }
    index.install_dir = w.install_dir;
    std::vector<std::pair<manifest::IndexUnit, manifest::EsManifest>>
        language_units;  // depoty gry z 1 językiem
    std::size_t at = 0;
    for (const Unit& u : w.units) {
        if (skipped->contains(u.key)) {
            at += u.files.size();  // 5d-16: język pominięty w tej wersji gry
            std::cerr << "es-server: GOG " << pid << ": wersja bez jezyka "
                      << (u.depot.languages.empty() ? std::string("?") : u.depot.languages.front())
                      << " (depot " << u.key << ": CDN GOG nie wydaje pliku)\n";
            continue;
        }
        std::vector<manifest::File> files;
        files.reserve(u.files.size());
        for (const CdnFile& cf : u.files) {
            manifest::File f;
            f.path = cf.path;
            const char* rec = shas->data() + (at++ * kRecord);       // NOLINT(*-pointer-arithmetic)
            std::memcpy(f.sha256.data(), rec + 1, f.sha256.size());  // NOLINT(*-pointer-arithmetic)
            if (cf.support) {
                f.flags.push_back(api::FileFlag::support);
            }
            if (rec[0] == 1) {  // wycinek SFC: jeden chunk `comp: none` z treścią pliku (es-manifest-v1 §3)
                f.size = cf.sfc ? cf.sfc->size : 0;
                if (f.size > 0) {
                    f.chunks.push_back({f.sha256, 0, f.size, f.size, api::ChunkCompression::none});
                }
                files.push_back(std::move(f));
                continue;
            }
            for (const CdnChunk& c : cf.chunks) {
                auto it = chunk_sha.find(key_of(c));
                if (it == chunk_sha.end()) {
                    auto sha = store_->find_gog_chunk(c.md5c, c.csize, c.size);
                    if (!sha || !*sha) {
                        return retry("baza: chunk bez wiersza");
                    }
                    it = chunk_sha.emplace(key_of(c), **sha).first;
                }
                f.chunks.push_back({it->second, f.size, c.size, c.csize, api::ChunkCompression::zlib});
                f.size += c.size;
            }
            files.push_back(std::move(f));
        }
        if (auto r = store_->match_stored(files); !r) {
            return retry("magazyn: " + r.error().message);
        }
        auto m = manifest::make_manifest(
            {u.redist.empty() ? api::UnitKind::depot : api::UnitKind::dependency, u.key}, std::move(files));
        if (!m) {
            return fail(pid, api::ErrorCode::unsupported_format, "manifest jednostki: " + m.error().detail);
        }
        const std::string canonical = manifest::serialize(*m);
        if (auto r = store_->put_manifest(canonical); !r) {
            return fail(pid, api::ErrorCode::unsupported_format, "manifest jednostki: " + r.error().message);
        }
        manifest::IndexUnit unit = manifest::describe_unit(*m, canonical);
        unit.os = "windows";
        unit.bitness = u.depot.bitness;
        if (u.redist.empty()) {
            unit.languages = u.depot.languages;
            unit.product_id = u.depot.product_id;
        }
        if (!u.installer) {
            if (u.redist.empty() && u.depot.product_id == pid && unit.languages.size() == 1) {
                language_units.emplace_back(unit, std::move(*m));
            }
            index.units.push_back(std::move(unit));
            continue;
        }
        // Instalator: osobny pakiet `gogr:<id>`; nowa wersja tylko przy innym manifeście (ten sam indeks).
        manifest::EsIndex redist;
        redist.package_kind = api::PackageKind::gog_redist;
        redist.package_id = "gogr:" + u.redist;
        redist.release_label = u.redist;
        redist.source_type = api::ReleaseSourceType::gog_build;
        redist.source_fields = json::object{{"manifest", u.depot.manifest}};
        redist.install_dir = u.redist;
        redist.units.push_back(std::move(unit));
        if (auto failed = publish(pid, redist, u.redist)) {
            return *failed;
        }
        index.requires_.push_back(redist.package_id);
    }
    // 5c-16: pliki języków nadpisują się nawzajem — klient pozwala wybrać tylko jeden.
    if (manifest::languages_exclusive(language_units)) {
        index.source_fields["single_language"] = true;
    }
    language_units.clear();
    std::ranges::sort(index.units, {}, &manifest::IndexUnit::key);
    std::ranges::sort(index.requires_);
    if (const auto still_running = ctx.running(); still_running && !*still_running) {
        work_.reset();
        return {JobOutcome::done, {}};  // anulowane w trakcie kroku: bez zatwierdzania pakietu
    }
    if (auto failed = publish(pid, index, w.title)) {
        return *failed;
    }
    if (library_ != nullptr) {
        const auto game = library_->ensure_game(pid, w.title);
        if (!game) {
            return retry("baza: " + game.error().message);
        }
        if (auto r = ctx.set_progress(0, 0, "media"); !r) {
            return retry("baza: " + r.error().message);
        }
        std::ignore = library_->refresh(pid, *game);  // błąd sieci: opis i grafiki przy następnym `gog_check`
    }
    if (auto r = gog_.finish_ingest(pid, w.build); !r) {
        return retry("baza: " + r.error().message);
    }
    work_.reset();
    // Pliki robocze znikają dopiero po zapisaniu następnej fazy: wstrzymane albo przerwane wcześniej zadanie
    // powtarza tę fazę i ich potrzebuje.
    JobStep next = to_extras(ctx, pid);
    if (const auto still_running = ctx.running();
        next.outcome != JobOutcome::retry && still_running && *still_running) {
        std::error_code ec;
        fs::remove_all(work_dir(pid), ec);
    }
    return next;
}

// ------------------------------------------------------------------------------------------------ extras
namespace {

constexpr std::uint64_t kExtraPiece = std::uint64_t{16} << 20U;     // jedno zapytanie Range
constexpr std::uint64_t kMaxExtraBytes = std::uint64_t{64} << 30U;  // plik extras
constexpr std::size_t kMaxExtrasList = std::size_t{1} << 20U;

std::string percent_decode(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F') {
                return c - 'A' + 10;
            }
            return -1;
        };
        if (s[i] == '%' && i + 2 < s.size() && hex(s[i + 1]) >= 0 && hex(s[i + 2]) >= 0) {
            out.push_back(static_cast<char>((hex(s[i + 1]) * 16) + hex(s[i + 2])));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

// Nazwa pliku z adresu CDN (ostatni segment ścieżki): jeden bezpieczny segment albo nullopt.
std::optional<std::string> file_name_of(const std::string& url) {
    const auto path_end = url.find_first_of("?#", 8);
    const std::string_view path = std::string_view(url).substr(0, path_end);
    std::string name = manifest::to_nfc(percent_decode(path.substr(path.rfind('/') + 1))).value_or("");
    auto safe = common::safe_rel(name);
    if (name.empty() || name.size() > 200 || !safe || *safe != name || name.ends_with(".part") ||
        name.ends_with(".part.tag")) {
        return std::nullopt;
    }
    return name;
}

// `bytes <a>-<b>/<total>` → (a, b, total).
std::optional<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> content_range(std::string_view v) {
    std::uint64_t a = 0;
    std::uint64_t b = 0;
    std::uint64_t t = 0;
    if (!v.starts_with("bytes ")) {
        return std::nullopt;
    }
    v.remove_prefix(6);
    const auto dash = v.find('-');
    const auto slash = v.find('/');
    if (dash == std::string_view::npos || slash == std::string_view::npos || dash > slash) {
        return std::nullopt;
    }
    const auto num = [](std::string_view x, std::uint64_t& out) {
        auto [p, ec] = std::from_chars(x.data(), x.data() + x.size(), out);
        return ec == std::errc{} && p == x.data() + x.size() && !x.empty();
    };
    if (!num(v.substr(0, dash), a) || !num(v.substr(dash + 1, slash - dash - 1), b) ||
        !num(v.substr(slash + 1), t) || a > b || b >= t) {
        return std::nullopt;
    }
    return std::tuple{a, b, t};
}

}  // namespace

JobStep GogIngest::to_extras(app::JobContext& ctx, const std::string& pid) {
    auto game = store_->current_index("gog:" + pid);
    if (!game) {
        return retry("baza: " + game.error().message);
    }
    if (!*game) {
        return {JobOutcome::done, {}};
    }
    if (auto r = ctx.set_checkpoint("phase", "extras"); !r) {
        return retry("baza: " + r.error().message);
    }
    return more();
}

JobStep GogIngest::extras(app::JobContext& ctx, const std::string& pid) {
    // 5b-5: extras tylko do folderu wybranego przez administratora; bez wyboru gra jest gotowa, extras
    // czekają.
    auto folder = gog_.extras_folder();
    if (!folder) {
        return retry("baza: " + folder.error().message);
    }
    if (!*folder) {
        std::error_code ec;
        fs::remove_all(work_dir(pid), ec);
        return {JobOutcome::done, {}};
    }
    const fs::path list_rel = fs::path("work") / pid / "extras.json";
    auto pos = ctx.checkpoint("xpos");
    if (!pos) {
        return retry("baza: " + pos.error().message);
    }
    std::error_code missing;
    if (!*pos || !fs::exists(*store_->gog_root() / list_rel, missing)) {
        // Lista z GOG (gra + posiadane DLC) → `gog_extras` (ręczne decyzje zostają) → pliki do pobrania.
        auto owned = gog_.owned_dlcs();
        if (!owned) {
            return retry("baza: " + owned.error().message);
        }
        auto list = api_->extras_with_dlcs(pid, *owned);
        if (!list) {
            return fail(pid, list.error(), "lista extras");
        }
        // Rozmiar gry (jednostki produktu gry w indeksie `gog:`) do reguły „czeka na decyzję” (5c-12).
        std::uint64_t game_size = 0;
        if (auto sha = store_->current_index("gog:" + pid); sha && *sha) {
            if (auto bytes = store_->read_index(**sha)) {
                if (auto idx = manifest::parse_index(*bytes)) {
                    for (const manifest::IndexUnit& u : idx->units) {
                        game_size += u.product_id == pid ? u.size : 0;
                    }
                }
            }
        }
        std::vector<infra::GogExtraRow> rows;
        for (const GogExtra& e : *list) {
            infra::GogExtraRow r{e.id, e.name, e.type, e.size};
            r.cls = domain::classify_extra(e.name, e.type);
            r.decision = domain::default_decision(e.name, e.size, game_size);
            rows.push_back(std::move(r));
        }
        if (auto r = gog_.put_extras(pid, rows); !r) {
            return retry("baza: " + r.error().message);
        }
        auto now_rows = gog_.extras(pid);
        if (!now_rows) {
            return retry("baza: " + now_rows.error().message);
        }
        json::array want;
        for (const GogExtra& e : *list) {
            const auto row = std::ranges::find(*now_rows, e.id, &infra::GogExtraRow::extra_id);
            if (row == now_rows->end() || !domain::included(row->decision) || row->unavailable) {
                continue;
            }
            for (const GogExtraFile& f : e.files) {
                want.push_back(
                    json::object{{"extra", e.id}, {"file", f.id}, {"size", f.size}, {"link", f.downlink}});
            }
        }
        const std::string text = json::serialize(want);
        auto written = app::DbLock::unlocked([&] { return store_->write_gog_file(list_rel, as_u8(text)); });
        if (!written) {
            return retry("zapis listy extras: " + written.error().message);
        }
        if (auto r = ctx.set_checkpoint("xpos", "0"); !r) {
            return retry("baza: " + r.error().message);
        }
        return more();
    }
    const auto text =
        app::DbLock::unlocked([&] { return read_all(*store_->gog_root() / list_rel, kMaxExtrasList); });
    boost::system::error_code ec;
    const json::value doc = text ? json::parse(*text, ec) : json::value{};
    std::uint64_t n = 0;
    const auto [p, perr] = std::from_chars((*pos)->data(), (*pos)->data() + (*pos)->size(), n);
    if (!text || ec || !doc.is_array() || perr != std::errc{} || n > doc.get_array().size()) {
        return {JobOutcome::fatal, "stan pobierania extras uszkodzony"};
    }
    const json::array& list = doc.get_array();
    // Postęp w bajtach (rozmiary z API GOG): przy liczbie plików pasek stał przez cały duży plik.
    const auto bytes_until = [&list](std::size_t k) {
        std::int64_t sum = 0;
        for (std::size_t i = 0; i < k; ++i) {
            const auto* o = list[i].if_object();
            const auto* v = o == nullptr ? nullptr : o->if_contains("size");
            sum += v == nullptr ? 0 : std::max<std::int64_t>(0, v->is_int64() ? v->as_int64() : 0);
        }
        return sum;
    };
    const std::int64_t bytes_before = bytes_until(n);
    const std::int64_t bytes_total = bytes_until(list.size());
    if (auto r = ctx.set_progress(bytes_before, bytes_total, "extras"); !r) {
        return retry("baza: " + r.error().message);
    }
    if (n == list.size()) {
        if (const auto still_running = ctx.running(); still_running && !*still_running) {
            return {JobOutcome::done, {}};
        }
        return extras_publish(pid, list);
    }
    const auto next = [&]() -> JobStep {
        if (auto r = ctx.set_checkpoint("xpos", std::to_string(n + 1)); !r) {
            return retry("baza: " + r.error().message);
        }
        return more();
    };
    if (!list[n].is_object()) {
        return fail(pid, api::ErrorCode::unsupported_format, "zly rekord extras");
    }
    const json::object& e = list[n].as_object();
    const auto* ext_v = e.if_contains("extra");
    const auto* file_v = e.if_contains("file");
    const auto* size_v = e.if_contains("size");
    const auto* link_v = e.if_contains("link");
    if (ext_v == nullptr || !ext_v->is_string() || file_v == nullptr || !file_v->is_string() ||
        size_v == nullptr || (!size_v->is_int64() && !size_v->is_uint64()) ||
        (size_v->is_int64() && size_v->as_int64() < 0) || link_v == nullptr || !link_v->is_string()) {
        return fail(pid, api::ErrorCode::unsupported_format, "niepelny rekord extras");
    }
    const std::string extra_id(ext_v->as_string());
    const std::string file_id(file_v->as_string());
    const auto api_size =
        size_v->is_uint64() ? size_v->as_uint64() : static_cast<std::uint64_t>(size_v->as_int64());
    auto files = gog_.extra_files(pid);
    if (!files) {
        return retry("baza: " + files.error().message);
    }
    const auto have = std::ranges::find_if(*files, [&](const infra::GogExtraFileRow& r) {
        return r.extra_id == extra_id && r.file_id == file_id;
    });
    if (have != files->end() && have->ok && have->api_size == api_size) {
        return next();  // ten sam plik GOG (rozmiar z API) już w magazynie
    }
    auto link = api_->downlink(std::string(link_v->as_string()));
    if (!link && link.error() == api::ErrorCode::not_found) {
        // GOG nie wydaje pliku (5c-14): pozycja oznaczona, reszta extras dalej.
        if (auto r = gog_.set_extra_unavailable(pid, extra_id); !r) {
            return retry("baza: " + r.error().message);
        }
        return next();
    }
    if (!link) {
        return fail(pid, link.error(), "downlink extras");
    }
    auto name = file_name_of(link->url);  // adres z podpisem: nie logować
    if (!name) {
        return fail(pid, api::ErrorCode::unsupported_format, "nazwa pliku extras " + extra_id);
    }
    const auto taken = [&](const std::string& candidate) {
        const auto folded = common::fold_path_utf8(candidate).value_or(candidate);
        return std::ranges::any_of(*files, [&](const infra::GogExtraFileRow& r) {
            return !(r.extra_id == extra_id && r.file_id == file_id) &&
                   common::fold_path_utf8(r.name).value_or(r.name) == folded;
        });
    };
    if (taken(*name)) {
        *name = extra_id + "_" + file_id + "_" + *name;
    }
    // `<folder extras>/<slug>/<plik>`: czytelne dla człowieka; bez bezpiecznego sluga numer gry.
    auto product = gog_.product(pid);
    if (!product) {
        return retry("baza: " + product.error().message);
    }
    const std::string sub = *product && (*product)->slug ? *(*product)->slug : pid;
    const fs::path extras_root = common::path_of(**folder);
    const fs::path dir = extras_root / sub;
    const fs::path final_path = dir / common::path_of(*name);
    const fs::path part = fs::path(final_path).concat(".part");
    const fs::path part_tag = fs::path(final_path).concat(".part.tag");  // rozmiar i ETag pliku z tej części

    struct Got {
        bool ok = false;
        api::ErrorCode error = api::ErrorCode::upstream_unavailable;
        std::string what;
        infra::RootFile file;
    };
    const Got got = app::DbLock::unlocked([&]() -> Got {
        Got g;
        std::error_code fec;
        fs::create_directories(dir, fec);
        // Wznowienie: istniejąca część jest przeliczana (SHA-256 pliku i chunków 1 MiB), potem Range od jej
        // końca.
        crypto::Sha256 whole;
        crypto::Sha256 chunk;
        std::uint64_t in_chunk = 0;
        std::uint64_t at = 0;
        const auto feed = [&](std::string_view data) {
            whole.update(data);
            while (!data.empty()) {
                const auto take =
                    std::min<std::uint64_t>(data.size(), infra::ContentStore::kRootChunk - in_chunk);
                chunk.update(data.substr(0, take));
                in_chunk += take;
                data.remove_prefix(take);
                if (in_chunk == infra::ContentStore::kRootChunk) {
                    g.file.chunks.push_back(chunk.finalize());
                    chunk = crypto::Sha256{};
                    in_chunk = 0;
                }
            }
        };
        std::string kept;
        std::getline(std::ifstream(part_tag, std::ios::binary), kept);
        if (kept.empty()) {
            fs::remove(part, fec);  // nie wiadomo, której wersji pliku to część
        }
        {
            std::ifstream old(part, std::ios::binary);
            std::string buf(std::size_t{1} << 20U, '\0');
            while (old) {
                old.read(buf.data(), static_cast<std::streamsize>(buf.size()));
                const auto got_n = static_cast<std::size_t>(old.gcount());
                feed(std::string_view(buf.data(), got_n));
                at += got_n;
            }
        }
        std::ofstream out(part, std::ios::binary | std::ios::app);
        std::uint64_t total = 0;
        for (bool first = true; first || at < total; first = false) {
            net::PublicRequest req;
            req.connection_group = pid;  // utrzymane połączenia tylko w obrębie jednej gry
            req.url = link->url;
            req.headers.emplace_back(
                "Range", "bytes=" + std::to_string(at) + "-" + std::to_string(at + kExtraPiece - 1));
            auto res = cdn_(req);
            if (!res) {
                g.what = "CDN extras niedostępny";
                return g;
            }
            const auto cr = res->find(boost::beast::http::field::content_range);
            const auto range = cr == res->end() ? std::nullopt : content_range(cr->value());
            if (res->result_int() == 416 && at > 0) {
                g.what = "CDN extras: plik krótszy niż pobrana część";  // inny plik pod tą nazwą: od nowa
                out.close();
                fs::remove(part, fec);
                fs::remove(part_tag, fec);
                return g;
            }
            if (res->result_int() != 206 || !range || std::get<0>(*range) != at ||
                std::get<1>(*range) - at + 1 != res->body().size() || std::get<2>(*range) > kMaxExtraBytes ||
                (total != 0 && std::get<2>(*range) != total)) {
                g.what = "CDN extras: odpowiedź bez poprawnego zakresu";
                return g;
            }
            total = std::get<2>(*range);
            // shortcut: wersja sprawdzana przy wznowieniu, dalej tylko rozmiar; ETag co kawałek, gdy wiadomo,
            // że wszystkie serwery GOG podają ten sam.
            if (first) {
                const std::string now =
                    std::to_string(total) + " " + std::string((*res)[boost::beast::http::field::etag]);
                if (at > 0 && now != kept) {
                    g.what = "CDN extras: plik zmienił się od przerwania";  // od nowa
                    out.close();
                    fs::remove(part, fec);
                    fs::remove(part_tag, fec);
                    return g;
                }
                std::ofstream(part_tag, std::ios::binary) << now;
            }
            out.write(res->body().data(), static_cast<std::streamsize>(res->body().size()));
            if (!out.flush()) {  // np. pełny dysk: reszty nie ma po co pobierać
                g.what = "zapis pliku extras";
                g.error = api::ErrorCode::internal;
                return g;
            }
            feed(res->body());
            at += res->body().size();
            const std::int64_t now_bytes =
                bytes_before + static_cast<std::int64_t>(std::min<std::uint64_t>(at, api_size));
            app::DbLock::relocked([&] { std::ignore = ctx.set_progress(now_bytes, bytes_total, "extras"); });
        }
        out.close();
        if (!out || at != total) {
            g.what = "zapis pliku extras";
            g.error = api::ErrorCode::internal;
            return g;
        }
        if (in_chunk > 0) {
            g.file.chunks.push_back(chunk.finalize());
        }
        fs::remove(part_tag, fec);
        fs::rename(part, final_path, fec);
        const auto mtime = infra::ContentStore::file_mtime_ns(final_path);
        if (fec || !mtime) {
            g.what = "zapis pliku extras";
            g.error = api::ErrorCode::internal;
            return g;
        }
        g.file.root = extras_root;
        g.file.rel = sub + "/" + *name;
        g.file.size = total;
        g.file.mtime_ns = *mtime;
        g.file.sha256 = whole.finalize();
        g.ok = true;
        return g;
    });
    if (!got.ok) {
        return fail(pid, got.error, got.what);
    }
    auto object = store_->record_root_file(got.file, now_());
    if (!object) {
        return retry("magazyn: " + object.error().message);
    }
    infra::GogExtraFileRow row;
    row.extra_id = extra_id;
    row.file_id = file_id;
    row.api_size = api_size;
    row.name = *name;
    row.object_id = *object;
    for (const crypto::Sha256Digest& c : got.file.chunks) {
        const auto* b = reinterpret_cast<const std::byte*>(c.data());  // NOLINT(*-reinterpret-cast)
        row.chunks.insert(row.chunks.end(), b, b + c.size());          // NOLINT(*-pointer-arithmetic)
    }
    if (auto r = gog_.put_extra_file(pid, row); !r) {
        return retry("baza: " + r.error().message);
    }
    return next();
}

JobStep GogIngest::extras_publish(const std::string& pid, const json::array& list) {
    auto files = gog_.extra_files(pid);
    if (!files) {
        return retry("baza: " + files.error().message);
    }
    std::vector<std::pair<std::string, std::string>> keep;
    std::vector<manifest::File> out;
    for (const json::value& v : list) {
        if (!v.is_object()) {
            continue;
        }
        const json::object& e = v.as_object();
        const auto* ext_v = e.if_contains("extra");
        const auto* file_v = e.if_contains("file");
        if (ext_v == nullptr || !ext_v->is_string() || file_v == nullptr || !file_v->is_string()) {
            continue;
        }
        std::pair<std::string, std::string> key{std::string(ext_v->as_string()),
                                                std::string(file_v->as_string())};
        const auto row = std::ranges::find_if(*files, [&](const infra::GogExtraFileRow& r) {
            return r.extra_id == key.first && r.file_id == key.second;
        });
        keep.push_back(std::move(key));
        if (row == files->end() || !row->ok || row->sha256.size() != 32) {
            continue;  // plik wykonywalny (pominięty) albo zmieniony poza serwerem
        }
        manifest::File f;
        f.path = "extras/" + row->name;
        f.size = row->size;
        std::memcpy(f.sha256.data(), row->sha256.data(), 32);
        for (std::size_t i = 0; i * 32 < row->chunks.size(); ++i) {
            manifest::Chunk c;
            std::memcpy(c.sha256.data(), row->chunks.data() + (i * 32), 32);  // NOLINT(*-pointer-arithmetic)
            c.offset = i * infra::ContentStore::kRootChunk;
            c.size = std::min(infra::ContentStore::kRootChunk, f.size - c.offset);
            c.csize = c.size;
            c.comp = api::ChunkCompression::none;
            f.chunks.push_back(c);
        }
        out.push_back(std::move(f));
    }
    if (auto r = gog_.keep_extra_files(pid, keep); !r) {
        return retry("baza: " + r.error().message);
    }
    const auto clean = [&] {  // po ostatnim kroku, który może się nie udać
        std::error_code ec;
        fs::remove_all(work_dir(pid), ec);
    };
    if (out.empty()) {
        clean();
        return {JobOutcome::done,
                {}};  // shortcut: wcześniejsza wersja `gogx:*` zostaje; wycofanie z panelu (5b)
    }
    auto game_sha = store_->current_index("gog:" + pid);
    if (!game_sha || !*game_sha) {
        return retry("baza: brak indeksu gry");
    }
    auto game_text = store_->read_index(**game_sha);
    auto game = game_text ? manifest::parse_index(*game_text) : std::unexpected(manifest::ManifestError{});
    if (!game) {
        return {JobOutcome::fatal, "indeks gry nieczytelny"};
    }
    if (auto r = store_->match_stored(out); !r) {
        return retry("magazyn: " + r.error().message);
    }
    auto m = manifest::make_manifest({api::UnitKind::extras, "extras"}, std::move(out));
    if (!m) {
        return fail(pid, api::ErrorCode::unsupported_format, "manifest extras: " + m.error().detail);
    }
    const std::string canonical = manifest::serialize(*m);
    if (auto put = store_->put_manifest(canonical); !put) {
        return retry("magazyn: " + put.error().message);
    }
    manifest::EsIndex index;
    index.package_kind = api::PackageKind::gog_extras;
    index.package_id = "gogx:" + pid;
    index.release_label = game->release_label;
    index.source_type = game->source_type;
    index.source_fields = game->source_fields;
    index.install_dir = game->install_dir;
    index.units.push_back(manifest::describe_unit(*m, canonical));
    auto product = gog_.product(pid);
    const std::string title = product && *product && (*product)->title ? *(*product)->title : pid;
    if (auto failed = publish(pid, index, title)) {
        return *failed;
    }
    clean();
    return {JobOutcome::done, {}};
}

}  // namespace es::srv::gog
