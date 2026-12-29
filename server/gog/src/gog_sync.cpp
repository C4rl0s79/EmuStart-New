#include "es/srv/gog/gog_sync.hpp"

#include "es/crypto/hash.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/domain/extras.hpp"
#include "es/srv/gog/gog_cdn.hpp"
#include "es/srv/gog/gog_ingest.hpp"
#include "es/srv/gog/gog_library.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/settings_store.hpp"

#include <algorithm>
#include <future>
#include <map>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace es::srv::gog {
namespace {

constexpr std::int64_t kMinuteMs = 60'000;
constexpr std::int64_t kDayMinutes = std::int64_t{24} * 60;

// Pozycja za grą `after` (punkt kontrolny faz synchronizacji) na liście w kolejności tytułów; gry nie ma już
// na liście → od początku (powtórzenie jest nieszkodliwe).
std::vector<std::string>::iterator resume_after(std::vector<std::string>& games,
                                                const std::optional<std::string>& after) {
    if (!after) {
        return games.begin();
    }
    const auto at = std::ranges::find(games, *after);
    return at == games.end() ? games.begin() : at + 1;
}

// Następne okresowe sprawdzenie gry właśnie sprawdzonej (ręcznie albo synchronizacją): za `days` dni.
std::int64_t next_check_after(std::int64_t now, std::int64_t days) {
    return now + days * kDayMinutes * kMinuteMs;
}
// Durable check intent: periodic=0, manual check=1, explicit download discovery=2.
constexpr int kManualCheckPriority = 1;
constexpr int kDownloadCheckPriority = 2;
constexpr std::size_t kPlanParallelDepots = 4;
constexpr const char* kStopping = "serwer się zamyka";

std::optional<std::map<crypto::Md5Digest, std::uint64_t>> fetch_v2_plan_chunks(
    const GogTransport& cdn, const std::string& meta_url, std::string_view pid,
    std::span<const std::string> dlcs) {
    const auto fetch = [&](const std::string& url) -> std::optional<std::string> {
        net::PublicRequest req;
        req.method = boost::beast::http::verb::get;
        req.url = url;
        const auto res = cdn(req);
        if (!res || res->result_int() != 200) {
            return std::nullopt;
        }
        return res->body();
    };
    const auto meta_body = fetch(meta_url);
    if (!meta_body) {
        return std::nullopt;
    }
    const auto meta_doc =
        decode_document(std::span<const std::uint8_t>(
                            reinterpret_cast<const std::uint8_t*>(meta_body->data()), meta_body->size()),
                        kMaxMetaBytes);
    if (!meta_doc) {
        return std::nullopt;
    }
    const auto meta = parse_meta(*meta_doc);
    if (!meta) {
        return std::nullopt;
    }
    std::vector<std::string> urls;
    for (const MetaDepot& d : owned_depots(*meta, pid, dlcs)) {
        const std::string& m = d.manifest;
        if (m.size() == 32) {
            urls.push_back(std::string(kManifestBase) + m.substr(0, 2) + "/" + m.substr(2, 2) + "/" + m);
        }
    }
    std::map<crypto::Md5Digest, std::uint64_t> chunks;
    for (std::size_t base = 0; base < urls.size(); base += kPlanParallelDepots) {
        const std::size_t end = std::min(urls.size(), base + kPlanParallelDepots);
        std::vector<std::future<GogResult<DepotContent>>> futs;
        futs.reserve(end - base);
        for (std::size_t i = base; i < end; ++i) {
            const std::string& url = urls[i];
            futs.push_back(std::async(std::launch::async, [&fetch, url]() -> GogResult<DepotContent> {
                const auto body = fetch(url);
                if (!body) {
                    return std::unexpected(api::ErrorCode::internal);
                }
                const auto doc =
                    decode_document(std::span<const std::uint8_t>(
                                        reinterpret_cast<const std::uint8_t*>(body->data()), body->size()),
                                    kMaxDepotManifestBytes);
                if (!doc) {
                    return std::unexpected(doc.error());
                }
                return parse_depot_manifest(*doc);
            }));
        }
        for (auto& fut : futs) {
            const auto content = fut.get();
            if (!content) {
                return std::nullopt;
            }
            for (const CdnChunk& c : content->sfc) {
                chunks.emplace(c.md5c, c.csize);
            }
            for (const CdnFile& f : content->files) {
                if (f.sfc) {
                    continue;
                }
                for (const CdnChunk& c : f.chunks) {
                    chunks.emplace(c.md5c, c.csize);
                }
            }
        }
    }
    return chunks;
}

std::optional<std::int64_t> fetch_v1_plan_bytes(const GogTransport& cdn, const std::string& repo_link,
                                                std::string_view pid, std::span<const std::string> dlcs) {
    if (!cdn || repo_link.empty()) {
        return std::nullopt;
    }
    const auto fetch = [&](const std::string& url) -> std::optional<std::string> {
        net::PublicRequest req;
        req.method = boost::beast::http::verb::get;
        req.url = url;
        const auto res = cdn(req);
        if (!res || res->result_int() != 200 || res->body().empty()) {
            return std::nullopt;
        }
        return res->body();
    };
    const auto raw_repo = fetch(repo_link);
    if (!raw_repo) {
        return std::nullopt;
    }
    const auto jrepo =
        decode_document(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(raw_repo->data()),
                                                      raw_repo->size()),
                        kMaxMetaBytes);
    if (!jrepo) {
        return std::nullopt;
    }
    const auto v1 = parse_v1_repository(*jrepo, repo_link, pid);
    if (!v1) {
        return std::nullopt;
    }
    const auto meta = parse_meta(v1->meta);
    if (!meta) {
        return std::nullopt;
    }
    std::int64_t total = 0;
    std::set<std::string> seen_paths;
    for (const MetaDepot& depot : owned_depots(*meta, pid, dlcs)) {
        const auto it = v1->manifests.find(depot.manifest);
        if (it == v1->manifests.end() || it->second.empty()) {
            continue;
        }
        const auto raw_m = fetch(v1->base + "/" + it->second);
        if (!raw_m) {
            return std::nullopt;  // bez jednego opisu suma byłaby zaniżona
        }
        const auto jm =
            decode_document(std::span<const std::uint8_t>(
                                reinterpret_cast<const std::uint8_t*>(raw_m->data()), raw_m->size()),
                            kMaxDepotManifestBytes);
        if (!jm) {
            return std::nullopt;
        }
        const auto files = parse_v1_manifest(*jm, depot.product_id);
        if (!files) {
            return std::nullopt;
        }
        for (const auto& f : *files) {
            if (seen_paths.insert(f.path).second) {
                total += static_cast<std::int64_t>(f.size);
            }
        }
    }
    return total > 0 ? std::optional<std::int64_t>(total) : std::nullopt;
}

app::JobStep retry(std::string error) {
    return {app::JobOutcome::retry, std::move(error)};
}

// Błąd API → wynik zadania: brak logowania nie minie sam (takt wznowi pracę po zalogowaniu), sieć tak.
app::JobStep from_error(api::ErrorCode e) {
    if (e == api::ErrorCode::gog_auth_required) {
        return {app::JobOutcome::fatal, "konto GOG wymaga logowania"};
    }
    if (e == api::ErrorCode::unsupported_format) {
        return {app::JobOutcome::fatal, "niezrozumiała odpowiedź GOG"};
    }
    return retry("GOG niedostępny");
}

int setting(const api::Settings& s, std::string_view key) {
    const auto it = s.find(key);
    return it == s.end() ? api::setting_spec(key)->def : it->second;
}

}  // namespace

GogSync::GogSync(infra::Database& db, GogAuth& auth, GogApi& api, infra::JobStore& jobs,
                 std::function<std::int64_t()> now)
    : db_(&db), store_(db), auth_(&auth), api_(&api), jobs_(&jobs), now_(std::move(now)) {}

std::int64_t GogSync::slot_of(std::string_view product_id, std::int64_t days) {
    const auto d = crypto::sha256(product_id);
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < 8; ++i) {
        v = (v << 8U) | d[i];
    }
    return static_cast<std::int64_t>(v % static_cast<std::uint64_t>(days * kDayMinutes));
}

std::int64_t GogSync::slot_time(std::int64_t slot, std::int64_t days, std::int64_t from) {
    const std::int64_t period = days * kDayMinutes * kMinuteMs;
    std::int64_t t = from - (from % period) + slot * kMinuteMs;
    if (t < from) {
        t += period;
    }
    return t;
}

infra::DbResult<std::int64_t> GogSync::interval_days() {
    const auto s = infra::SettingsStore(*db_).values();
    if (!s) {
        return std::unexpected(s.error());
    }
    return std::max<std::int64_t>(setting(*s, "gog.check_interval"), kMinCheckIntervalDays);
}

infra::DbResult<int> GogSync::auto_mode() {
    const auto s = infra::SettingsStore(*db_).values();
    if (!s) {
        return std::unexpected(s.error());
    }
    return setting(*s, "gog.auto_download");
}

infra::DbResult<void> GogSync::apply_auto_download() {
    if (!ingest_ready_ || !ingest_ready_()) {
        return {};
    }
    const auto mode = auto_mode();
    if (!mode) {
        return std::unexpected(mode.error());
    }
    const auto waiting = store_.waiting_new();
    if (!waiting) {
        return std::unexpected(waiting.error());
    }
    const std::int64_t now = now_();
    for (const infra::GogProduct& g : *waiting) {
        if (!auto_ingest(*mode, g.current_build_id.has_value(), g.download_choice)) {
            continue;
        }
        if (auto r = jobs_->enqueue(api::ServerJobKind::gog_ingest, g.product_id, 0, now, now); !r) {
            return std::unexpected(r.error());
        }
    }
    return {};
}

infra::DbResult<void> GogSync::reslot(std::int64_t days, std::int64_t now) {
    auto all = store_.slots();
    if (!all) {
        return std::unexpected(all.error());
    }
    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(tx.error());
    }
    for (const auto& [pid, current] : *all) {
        const std::int64_t slot = slot_of(pid, days);
        if (current != slot) {
            if (auto r = store_.set_slot(pid, slot, slot_time(slot, days, now)); !r) {
                return r;
            }
        }
    }
    if (auto c = tx->commit(); !c) {
        return c;
    }
    slotted_days_ = days;
    return {};
}

bool GogSync::connected() {
    const auto a = store_.account();
    return a && a->state == api::GogAccountState::connected;
}

app::JobStep GogSync::library_refresh(app::JobContext& ctx) {
    const auto phase = ctx.checkpoint("phase");
    if (!phase) {
        return retry("baza: " + phase.error().message);
    }
    if (!*phase) {
        auto owned = api_->owned();
        if (!owned) {
            return from_error(owned.error());
        }
        if (auto r = store_.set_owned(*owned); !r) {
            return retry("baza: " + r.error().message);
        }
        if (auto r = ctx.set_progress(0, static_cast<std::int64_t>(owned->size()), "owned"); !r) {
            return retry("baza: " + r.error().message);
        }
        if (auto r = ctx.set_checkpoint("phase", "meta"); !r) {
            return retry("baza: " + r.error().message);
        }
        return {app::JobOutcome::more, {}};
    }
    if (**phase == "media") {
        return library_media(ctx);
    }
    if (**phase == "plan") {
        return library_plan(ctx);
    }
    auto pending = store_.pending_meta(kMetaBatch);
    if (!pending) {
        return retry("baza: " + pending.error().message);
    }
    // 5d-1: dane gier w `kWorkers` wątkach (GogGui), zapis po kolei.
    std::vector<GogResult<std::optional<GogProductInfo>>> infos(pending->size());
    app::DbLock::parallel(pending->size(), kWorkers,
                          [&](std::size_t i) { infos[i] = api_->product((*pending)[i]); });
    std::optional<api::ErrorCode> failed;
    for (std::size_t i = 0; i < pending->size(); ++i) {
        const std::string& pid = (*pending)[i];
        const auto& info = infos[i];
        if (!info && info.error() != api::ErrorCode::unsupported_format) {
            failed = info.error();  // zapisane zostają udane; ta gra wraca w następnej paczce
            continue;
        }
        // 404 albo niezrozumiała odpowiedź: produkt oznaczony, żeby nie blokował reszty.
        const GogProductInfo* known = info && *info ? &**info : nullptr;
        auto r = known != nullptr
                     ? store_.set_meta(pid, known->kind, known->title, known->dlc_ids, known->slug)
                     : store_.set_meta(pid, "unavailable", std::nullopt, {});
        if (!r) {
            return retry("baza: " + r.error().message);
        }
    }
    if (failed) {
        return from_error(*failed);
    }
    const auto meta = store_.meta_progress();
    if (!meta || !ctx.set_progress(meta->first, meta->second, "meta")) {
        return retry("baza danych");
    }
    if (!pending->empty()) {
        return {app::JobOutcome::more, {}};
    }
    if (auto r = ctx.set_checkpoint("phase", "plan"); !r) {
        return retry("baza: " + r.error().message);
    }
    return {app::JobOutcome::more, {}};
}

// Faza „plan” synchronizacji (5d-1): buildy, manifesty i plan pobierania każdej posiadanej gry tą samą
// funkcją co `gog_check` (`check_game`), paczkami po `kPlanBatch` w `kWorkers` wątkach.
app::JobStep GogSync::library_plan(app::JobContext& ctx) {
    const auto after = ctx.checkpoint("plan_after");
    auto games = store_.owned_games();
    if (!after || !games) {
        return retry("baza danych");
    }
    const std::int64_t now = ctx.now();
    if (!after->has_value()) {
        // Sloty nowych gier przed sprawdzaniem: inaczej `reslot` w `library_done` nadpisałby przesunięty
        // niżej termin terminem slotu (pierwsza synchronizacja: „następne sprawdzenie za 5 minut”).
        const auto days = interval_days();
        if (!days) {
            return retry("baza: " + days.error().message);
        }
        if (auto r = reslot(*days, now); !r) {
            return retry("baza: " + r.error().message);
        }
    }
    auto it = resume_after(*games, *after);
    const auto n = std::min<std::size_t>(kPlanBatch, static_cast<std::size_t>(games->end() - it));
    std::vector<app::JobStep> steps(n);
    app::DbLock::parallel(n, kWorkers, [&](std::size_t i) {
        // `now + i` ms: gry paczki trafiają do kolejki pobierania w kolejności tytułów (`claim_due`: termin,
        // id).
        steps[i] = check_game(*(it + static_cast<std::ptrdiff_t>(i)), now + static_cast<std::int64_t>(i),
                              std::nullopt);
    });
    if (stopping()) {
        return retry(kStopping);  // punkt kontrolny zostaje: ta sama paczka po starcie
    }
    // Cała paczka nieudana (np. GOG odrzuca zapytania): ponowienie od tej samej gry; pojedyncze błędy
    // zapisuje `record_check`, a grę sprawdzi okresowe sprawdzenie.
    if (n > 0 && std::ranges::all_of(
                     steps, [](const app::JobStep& s) { return s.outcome != app::JobOutcome::done; })) {
        return steps.front();
    }
    // Sprawdzone gry: okresowe sprawdzenie dopiero za interwał (jak po ręcznym „sprawdź”).
    const auto days = interval_days();
    if (!days) {
        return retry("baza: " + days.error().message);
    }
    for (std::size_t i = 0; i < n; ++i) {
        if (steps[i].outcome != app::JobOutcome::done) {
            continue;
        }
        if (auto r =
                store_.set_next_check(*(it + static_cast<std::ptrdiff_t>(i)), next_check_after(now, *days));
            !r) {
            return retry("baza: " + r.error().message);
        }
    }
    it += static_cast<std::ptrdiff_t>(n);
    if (it != games->begin()) {
        if (auto r = ctx.set_checkpoint("plan_after", *(it - 1)); !r) {
            return retry("baza: " + r.error().message);
        }
    }
    const auto done = static_cast<std::int64_t>(it - games->begin());
    if (auto r = ctx.set_progress(done, static_cast<std::int64_t>(games->size()), "plan"); !r) {
        return retry("baza: " + r.error().message);
    }
    if (it != games->end()) {
        return {app::JobOutcome::more, {}};
    }
    if (library_ != nullptr) {
        if (auto r = ctx.set_checkpoint("phase", "media"); !r) {
            return retry("baza: " + r.error().message);
        }
        return {app::JobOutcome::more, {}};
    }
    return library_done(ctx);
}

// Faza „grafiki” synchronizacji (5c-27): posiadane gry jeszcze niepobrane dostają grafiki od razu (logo w
// panelu przy pobieraniu), paczkami po `kMediaBatch`, od miejsca zapisanego w `media_after`.
app::JobStep GogSync::library_media(app::JobContext& ctx) {
    const auto after = ctx.checkpoint("media_after");
    auto games = store_.owned_games();
    if (!after || !games) {
        return retry("baza danych");
    }
    auto it = resume_after(*games, *after);
    // 5d-1: grafiki w `kWorkers` wątkach; błąd jednej gry: następna synchronizacja.
    const auto n = std::min<std::size_t>(kMediaBatch, static_cast<std::size_t>(games->end() - it));
    app::DbLock::parallel(n, kWorkers, [&](std::size_t i) {
        std::ignore = library_->prefetch_media(*(it + static_cast<std::ptrdiff_t>(i)));
    });
    if (stopping()) {
        return retry(kStopping);
    }
    it += static_cast<std::ptrdiff_t>(n);
    if (n > 0) {
        if (auto r = ctx.set_checkpoint("media_after", *(it - 1)); !r) {
            return retry("baza: " + r.error().message);
        }
    }
    const auto done = static_cast<std::int64_t>(it - games->begin());
    if (auto r = ctx.set_progress(done, static_cast<std::int64_t>(games->size()), "media"); !r) {
        return retry("baza: " + r.error().message);
    }
    if (it != games->end()) {
        return {app::JobOutcome::more, {}};
    }
    return library_done(ctx);
}

app::JobStep GogSync::library_done(app::JobContext& ctx) {
    const auto days = interval_days();
    if (!days) {
        return retry("baza: " + days.error().message);
    }
    if (auto r = reslot(*days, ctx.now()); !r) {
        return retry("baza: " + r.error().message);
    }
    return {};
}

app::JobStep GogSync::check(app::JobContext& ctx) {
    return check_game(ctx.job().target, ctx.now(), ctx.job().id);
}

app::JobStep GogSync::check_game(const std::string& pid, std::int64_t now,
                                 std::optional<std::int64_t> job_id) {
    const auto p = store_.product(pid);
    if (!p) {
        return retry("baza: " + p.error().message);
    }
    if (!*p || !(*p)->owned || (*p)->kind != "game") {
        return {};  // DLC mają depoty w buildzie gry; nieposiadane nie są sprawdzane
    }
    auto builds = api_->builds(pid);
    std::optional<std::string> error;
    std::vector<infra::GogBuild> list;
    if (builds) {
        list = std::move(*builds);
    } else if (builds.error() == api::ErrorCode::unsupported_format) {
        error = "niezrozumiała odpowiedź GOG o buildach";
    } else {
        return from_error(builds.error());
    }
    const infra::GogBuild* picked = GogApi::pick(list);
    if (!picked && !error) {
        error = "brak buildu Windows";
    }
    if (auto r = store_.record_check(pid, list, picked, now, error); !r) {
        return retry("baza: " + r.error().message);
    }
    const auto meta_url =
        picked != nullptr && picked->generation == 2 ? v2_meta_url(picked->link) : std::nullopt;
    const auto dlcs = store_.owned_dlcs();
    if (!dlcs) {
        return retry("baza: " + dlcs.error().message);
    }
    if (meta_url && cdn_transport_) {
        // Blokada oddana tutaj, nie w transporcie: manifesty czytają wątki robocze, a czeka na nie ten wątek.
        const auto plan_chunks = app::DbLock::unlocked(
            [&] { return fetch_v2_plan_chunks(cdn_transport_, *meta_url, pid, *dlcs); });
        if (plan_chunks) {
            std::int64_t dl_bytes = 0;
            std::int64_t reused_bytes = 0;
            const std::optional<std::filesystem::path> root = gog_root_ ? gog_root_() : std::nullopt;
            bool counted = false;
            std::vector<decltype(&*plan_chunks->begin())> unknown;
            if (auto chk = db_->prepare("SELECT 1 FROM chunk_md5c WHERE md5c = ?1 LIMIT 1")) {
                counted = true;
                for (const auto& entry : *plan_chunks) {
                    const auto& md5c = entry.first;
                    bool have = false;
                    if (chk->reset() && chk->bind_blob(1, std::as_bytes(std::span(md5c)))) {
                        const auto row = chk->step();
                        have = row && *row;
                    }
                    if (have) {
                        reused_bytes += static_cast<std::int64_t>(entry.second);
                    } else {
                        unknown.push_back(&entry);
                    }
                }
            }
            if (counted) {
                app::DbLock::unlocked([&] {  // tysiące plików na dysku: bez blokady bazy (8-110)
                    for (const auto* entry : unknown) {
                        std::error_code ec;
                        const bool have =
                            root && std::filesystem::is_regular_file(
                                        *root / infra::ContentStore::gog_chunk_rel(entry->first), ec);
                        (have ? reused_bytes : dl_bytes) += static_cast<std::int64_t>(entry->second);
                    }
                });
                std::ignore = store_.set_plan(pid, dl_bytes, reused_bytes, dl_bytes + reused_bytes);
            }
        }
    } else if (picked != nullptr && picked->generation == 1 && !picked->link.empty() && cdn_transport_) {
        if (const auto total_bytes = fetch_v1_plan_bytes(cdn_transport_, picked->link, pid, *dlcs)) {
            // Ta sama reguła co stan „aktualna” (`GogStore::games`): bieżący build bez stanu `new` (naprawa).
            const auto waiting = store_.new_build(pid);
            if (!waiting) {
                return retry("baza: " + waiting.error().message);
            }
            const bool already_ingested = (*p)->current_build_id == picked->build_id && !*waiting;
            const std::int64_t dl_bytes = already_ingested ? 0 : *total_bytes;
            const std::int64_t reused_bytes = already_ingested ? *total_bytes : 0;
            std::ignore = store_.set_plan(pid, dl_bytes, reused_bytes, *total_bytes);
        }
    }
    if (stopping()) {
        return retry(kStopping);
    }
    if (ingest_ready_ && ingest_ready_()) {  // 5a-4: nowy build do pobrania, gdy jest magazyn GOG
        auto fresh = store_.new_build(pid);
        if (!fresh) {
            return retry("baza: " + fresh.error().message);
        }
        // 5a-8: zmiana listy extras (id, rozmiar z API; gra + posiadane DLC, ta sama reguła co pobieranie)
        // też uruchamia pobranie; błąd API extras = bez zmiany. 5c-12: także pobierana pozycja bez pliku
        // (zaległe).
        bool extras_changed = false;
        auto folder = store_.extras_folder();
        if (!folder) {
            return retry("baza: " + folder.error().message);
        }
        if (!*fresh && *folder) {
            auto owned = store_.owned_dlcs();
            if (!owned) {
                return retry("baza: " + owned.error().message);
            }
            auto extras = api_->extras_with_dlcs(pid, *owned);
            if (stopping()) {
                return retry(kStopping);
            }
            auto saved = store_.extras(pid);
            if (!saved) {
                return retry("baza: " + saved.error().message);
            }
            auto files = store_.extra_files(pid);
            if (!files) {
                return retry("baza: " + files.error().message);
            }
            extras_changed = std::ranges::any_of(*saved, [&](const infra::GogExtraRow& r) {
                return domain::included(r.decision) && !r.unavailable &&
                       std::ranges::none_of(*files,
                                            [&](const auto& f) { return f.extra_id == r.extra_id && f.ok; });
            });
            if (extras && !extras_changed) {
                std::vector<std::pair<std::string, std::uint64_t>> a;
                std::vector<std::pair<std::string, std::uint64_t>> b;
                for (const GogExtra& e : *extras) {
                    a.emplace_back(e.id, e.size);
                }
                for (const infra::GogExtraRow& r : *saved) {
                    b.emplace_back(r.extra_id, r.size);
                }
                std::ranges::sort(a);
                extras_changed = a != b;  // zapisane są posortowane po extra_id
            }
        }
        const auto mode = auto_mode();
        if (!mode) {
            return retry("baza: " + mode.error().message);
        }
        // Re-read intent after unlocked network I/O; manual requests can join a running check. Synchronizacja
        // (bez zadania) sprawdza jak okresowe sprawdzenie (priorytet 0).
        int priority = 0;
        if (job_id) {
            const auto current = jobs_->find(*job_id);
            if (!current) {
                return retry("baza: " + current.error().message);
            }
            if (!*current || (*current)->state != api::ServerJobState::running) {
                return {};
            }
            priority = (*current)->priority;
        }
        const auto latest = store_.product(pid);  // wybór właściciela mógł się zmienić w czasie sieci
        if (!latest) {
            return retry("baza: " + latest.error().message);
        }
        const auto& choice = *latest ? **latest : **p;
        const bool download = priority == kDownloadCheckPriority ||
                              (priority == 0 && auto_ingest(*mode, choice.current_build_id.has_value(),
                                                            choice.download_choice));
        if (download && (*fresh || extras_changed)) {
            if (auto r = jobs_->enqueue(api::ServerJobKind::gog_ingest, pid, 0, now, now); !r) {
                return retry("baza: " + r.error().message);
            }
        }
    }
    if (library_ != nullptr) {
        // Błąd: zapisane opisy zostają, próba przy następnym sprawdzeniu.
        std::ignore = library_->refresh_if_stale(pid);
    }
    return {};
}

infra::DbResult<void> GogSync::tick(std::int64_t now) {
    if (last_tick_ && now - *last_tick_ < kTickMs) {
        return {};
    }
    last_tick_ = now;
    if (!connected()) {
        return {};
    }
    const auto settings = infra::SettingsStore(*db_).values();
    if (!settings) {
        return std::unexpected(settings.error());
    }
    const std::int64_t days =
        std::max<std::int64_t>(setting(*settings, "gog.check_interval"), kMinCheckIntervalDays);
    const std::int64_t hours =
        std::max<std::int64_t>(setting(*settings, "gog.library_refresh_interval"), kMinLibraryIntervalHours);
    if (slotted_days_ != days) {
        if (auto r = reslot(days, now); !r) {
            return r;
        }
    }
    const auto last = jobs_->last_finished(api::ServerJobKind::gog_library_refresh, "");
    if (!last) {
        return std::unexpected(last.error());
    }
    if (!*last || now - **last >= hours * 60 * kMinuteMs) {
        if (auto id = jobs_->enqueue(api::ServerJobKind::gog_library_refresh, "", 0, now, now); !id) {
            return std::unexpected(id.error());
        }
    }
    const auto due = store_.due_games(now, kDueBatch);
    if (!due) {
        return std::unexpected(due.error());
    }
    for (const std::string& pid : *due) {
        if (auto id = jobs_->enqueue(api::ServerJobKind::gog_check, pid, 0, now, now); !id) {
            return std::unexpected(id.error());
        }
        if (auto r = store_.set_next_check(pid, slot_time(slot_of(pid, days), days, now + 1)); !r) {
            return r;
        }
    }
    return {};
}

GogResult<api::JobsCreated> GogSync::game_action(std::string_view product_id, GameAction action) {
    const std::string pid(product_id);
    const auto p = store_.product(pid);
    if (!p) {
        return std::unexpected(api::ErrorCode::internal);
    }
    if (!*p || !(*p)->owned || (*p)->kind != "game") {
        return std::unexpected(api::ErrorCode::not_found);
    }
    if (action == GameAction::download && prepare_store_ && !ingest_ready()) {
        (void)prepare_store_();  // wynik sprawdza `ingest_ready` niżej
    }
    if (!ingest_ready()) {
        return std::unexpected(
            api::ErrorCode::conflict);  // bez magazynu GOG nie ma czego pobierać ani usuwać
    }
    if (action != GameAction::remove && !connected()) {
        return std::unexpected(api::ErrorCode::gog_auth_required);
    }
    const std::int64_t now = now_();
    api::JobsCreated out;
    const auto enqueue = [&](api::ServerJobKind kind) -> GogResult<void> {
        const int priority = kind == api::ServerJobKind::gog_check && action == GameAction::download
                                 ? kDownloadCheckPriority
                                 : kManualCheckPriority;
        const auto id = jobs_->enqueue(kind, pid, priority, now, now);
        if (!id || !jobs_->raise_priority(*id, priority) || !jobs_->run_now(*id, now)) {
            return std::unexpected(api::ErrorCode::internal);
        }
        out.job_ids.push_back(*id);
        return {};
    };
    switch (action) {
        case GameAction::check: {
            if (auto r = enqueue(api::ServerJobKind::gog_check); !r) {
                return std::unexpected(r.error());
            }
            const auto days = interval_days();
            if (!days) {
                return std::unexpected(api::ErrorCode::internal);
            }
            if (!store_.set_next_check(pid, next_check_after(now, *days))) {
                return std::unexpected(api::ErrorCode::internal);
            }
            return out;
        }
        case GameAction::download: {
            if (!store_.set_choice(pid, "always")) {
                return std::unexpected(api::ErrorCode::internal);
            }
            if (!store_.clear_extras_unavailable(
                    pid)) {  // ręczne pobranie: ponów extras, których GOG nie wydał
                return std::unexpected(api::ErrorCode::internal);
            }
            const auto fresh = store_.new_build(pid);
            if (!fresh) {
                return std::unexpected(api::ErrorCode::internal);
            }
            // Bez znanego nowego buildu najpierw sprawdzenie; ono kolejkuje pobranie (wybór `always`).
            if (auto r = enqueue(*fresh ? api::ServerJobKind::gog_ingest : api::ServerJobKind::gog_check);
                !r) {
                return std::unexpected(r.error());
            }
            return out;
        }
        case GameAction::repair: {
            if (!store_.clear_extras_unavailable(pid)) {
                return std::unexpected(api::ErrorCode::internal);
            }
            const auto again = store_.reingest(pid);
            if (!again) {
                return std::unexpected(api::ErrorCode::internal);
            }
            if (!*again) {
                return std::unexpected(api::ErrorCode::conflict);  // gra nie jest pobrana
            }
            if (auto r = enqueue(api::ServerJobKind::gog_ingest); !r) {
                return std::unexpected(r.error());
            }
            return out;
        }
        case GameAction::remove:
            break;
    }
    if (content_ == nullptr) {
        return std::unexpected(api::ErrorCode::internal);
    }
    const auto running = jobs_->active(api::ServerJobKind::gog_ingest, pid);
    if (!running) {
        return std::unexpected(api::ErrorCode::internal);
    }
    // Trwające pobieranie mogłoby zatwierdzić wersję po usunięciu: najpierw trzeba je anulować.
    if (*running && (*running)->state == api::ServerJobState::running) {
        return std::unexpected(api::ErrorCode::conflict);
    }
    for (const auto kind : {api::ServerJobKind::gog_ingest, api::ServerJobKind::gog_check}) {
        const auto job = jobs_->active(kind, pid);
        if (!job || (*job && !jobs_->cancel((*job)->id, now))) {
            return std::unexpected(api::ErrorCode::internal);
        }
    }
    if (!store_.set_choice(pid, "never") || !store_.forget_ingest(pid) ||
        !content_->retire_package("gog:" + pid, now, GogIngest::kGraceMs)) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return out;
}

GogResult<api::JobsCreated> GogSync::sync(const api::GogSyncRequest& req) {
    if (!connected()) {
        return std::unexpected(api::ErrorCode::gog_auth_required);
    }
    const std::int64_t now = now_();
    api::JobsCreated out;
    if (req.job == api::ServerJobKind::gog_library_refresh) {
        const auto id = jobs_->enqueue(req.job, "", 1, now, now);
        if (!id) {
            return std::unexpected(api::ErrorCode::internal);
        }
        out.job_ids.push_back(*id);
        return out;
    }
    std::vector<std::string> targets;
    if (req.product_ids) {
        for (const std::string& pid : *req.product_ids) {
            const auto p = store_.product(pid);
            if (!p) {
                return std::unexpected(api::ErrorCode::internal);
            }
            if (!*p || !(*p)->owned || (*p)->kind != "game") {
                return std::unexpected(api::ErrorCode::validation_failed);
            }
        }
        targets = *req.product_ids;
    } else {
        auto all = store_.owned_games();
        if (!all) {
            return std::unexpected(api::ErrorCode::internal);
        }
        targets = std::move(*all);
    }
    // shortcut: więcej niż 1000 gier naraz → limit_exceeded (maxItems kontraktu); paczkami, gdy będzie
    // potrzeba.
    if (targets.size() > kMaxSyncJobs) {
        return std::unexpected(api::ErrorCode::limit_exceeded);
    }
    const auto days = interval_days();
    if (!days) {
        return std::unexpected(api::ErrorCode::internal);
    }
    const std::int64_t next_check = next_check_after(now, *days);
    const auto ids =
        jobs_->enqueue_batch(api::ServerJobKind::gog_check, targets, kManualCheckPriority, now, now);
    if (!ids) {
        return std::unexpected(api::ErrorCode::internal);
    }
    out.job_ids.insert(out.job_ids.end(), ids->begin(), ids->end());
    if (!req.product_ids) {
        auto upd =
            db_->prepare("UPDATE gog_products SET next_check_at = ?1 WHERE owned = 1 AND kind = 'game'");
        if (!upd || !upd->bind_int(1, next_check) || !upd->step()) {
            return std::unexpected(api::ErrorCode::internal);
        }
    } else {
        auto tx = db_->begin();
        if (!tx) {
            return std::unexpected(api::ErrorCode::internal);
        }
        for (const std::string& pid : targets) {
            if (!store_.set_next_check(pid, next_check)) {
                return std::unexpected(api::ErrorCode::internal);
            }
        }
        if (!tx->commit()) {
            return std::unexpected(api::ErrorCode::internal);
        }
    }
    return out;
}

GogResult<void> GogSync::disconnect(std::string_view actor) {
    if (auto r = auth_->disconnect(actor); !r) {
        return r;
    }
    const std::int64_t now = now_();
    for (const auto kind : {api::ServerJobKind::gog_library_refresh, api::ServerJobKind::gog_check}) {
        if (!jobs_->cancel_kind(kind, now)) {
            return std::unexpected(api::ErrorCode::internal);
        }
    }
    return {};
}

}  // namespace es::srv::gog
