#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "es/srv/gog/gog_verify.hpp"

#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/inflate.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/infra/settings_store.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace es::srv::gog {

namespace fs = std::filesystem;
using app::JobOutcome;
using app::JobStep;

namespace {

constexpr std::string_view kCheckpoint = "gog_verify";
constexpr std::int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr int kDirs = 256;  // `chunks/<ab>/`

JobStep retry(std::string what) {
    return {JobOutcome::retry, std::move(what)};
}

// Chunki GOG: wszystkie i sprawdzone od `fresh` (status i postęp fazy `content`).
std::optional<std::pair<std::int64_t, std::int64_t>> chunk_counts(infra::Database& db, domain::UnixMs fresh) {
    auto c = db.prepare(
        "SELECT count(*), coalesce(sum(verified_at >= ?1), 0) FROM chunks WHERE loc_kind = 'gog_chunk'");
    if (!c || !c->bind_int(1, fresh) || !c->step()) {
        return std::nullopt;
    }
    return std::pair{c->column_int(0), c->column_int(1)};
}

std::optional<crypto::Md5Digest> md5_name(const std::string& name) {
    if (name.size() != 32) {
        return std::nullopt;
    }
    auto bytes = crypto::from_hex(name);
    if (!bytes || bytes->size() != 16) {
        return std::nullopt;
    }
    crypto::Md5Digest d{};
    std::ranges::copy(*bytes, d.begin());
    return d;
}

std::string dir_name(int dir) {
    constexpr std::string_view kHex = "0123456789abcdef";
    return {kHex[static_cast<std::size_t>(dir) >> 4U], kHex[static_cast<std::size_t>(dir) & 15U]};
}

// Plik w katalogu przeglądu: nazwa chunka i rozmiar z listy katalogu.
struct Listed {
    crypto::Md5Digest md5c{};
    std::uint64_t size = 0;
};

// Pliki katalogu z rozmiarem z listy (bez otwierania plików, ADR 0016 warstwa 2); nazwy inne niż MD5
// pomijane. Win32 zamiast `std::filesystem::file_size` (fałszywy alarm analizatora clang-tidy o enumie, jak w
// `ContentStore::file_mtime_ns`).
void list_files(const fs::path& dir, std::vector<Listed>& out) {
    WIN32_FIND_DATAW d{};
    HANDLE h = FindFirstFileExW((dir / L"*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        if ((d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        std::string name;
        for (const wchar_t* c = d.cFileName; *c != L'\0'; ++c) {  // NOLINT(*-pointer-arithmetic)
            name.push_back(*c < 0x80 ? static_cast<char>(*c) : '?');
        }
        if (const auto md5 = md5_name(name)) {
            out.push_back({*md5, (static_cast<std::uint64_t>(d.nFileSizeHigh) << 32U) | d.nFileSizeLow});
        }
    } while (FindNextFileW(h, &d) != 0);
    FindClose(h);
}

// Zawartość pliku najwyżej `max` bajtów; nullopt = brak, błąd odczytu albo plik większy.
std::optional<std::vector<std::uint8_t>> read_capped(const fs::path& p, std::uint64_t max) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
    if (size < 0 || static_cast<std::uint64_t>(size) > max) {
        return std::nullopt;
    }
    in.seekg(0);
    std::vector<std::uint8_t> out(static_cast<std::size_t>(size));
    if (!in.read(reinterpret_cast<char*>(out.data()),  // NOLINT(*-reinterpret-cast)
                 static_cast<std::streamsize>(out.size()))) {
        return std::nullopt;
    }
    return out;
}

// Pliku nie dało się odczytać, choć jest i nie jest za duży, albo dysk zwraca błąd: to jeszcze nie zła treść.
bool unreadable(const fs::path& p, std::uint64_t max) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (in && static_cast<std::streamoff>(in.tellg()) > static_cast<std::streamoff>(max)) {
        return false;
    }
    std::error_code ec;
    return fs::exists(p, ec) || ec;
}

// SHA-256 treści pliku zlib (najwyżej `max` bajtów przed i po dekompresji); nullopt = brak pliku albo nie
// zlib.
std::optional<crypto::Sha256Digest> micro_content(const fs::path& p, std::uint64_t max) {
    const auto bytes = read_capped(p, max);
    if (!bytes) {
        return std::nullopt;
    }
    auto data = manifest::inflate_document(*bytes, static_cast<std::size_t>(max));
    if (!data) {
        return std::nullopt;
    }
    return crypto::sha256(*data);
}

}  // namespace

infra::DbResult<std::int64_t> GogVerify::interval_ms() {
    auto s = infra::SettingsStore(*db_).values();
    if (!s) {
        return std::unexpected(s.error());
    }
    const auto it = s->find("gog.verify_interval");
    const int days = it == s->end() ? api::setting_spec("gog.verify_interval")->def : it->second;
    return days * kDayMs;
}

JobStep GogVerify::step(app::JobContext& ctx) {
    if (!store_->gog_root()) {
        return {JobOutcome::fatal, "brak magazynu GOG"};
    }
    if (!gate_.may_start(ctx.now(), store_->serving())) {
        return {JobOutcome::more, {}, kWaitMs};  // klienci pobierają albo dysk zwolnił
    }
    // Pobieranie GOG pisze na ten sam dysk: weryfikacja czeka na jego koniec (5d-7).
    static constexpr std::array kIngest{api::ServerJobKind::gog_ingest};
    const auto ingesting = jobs_->any_started(kIngest, ctx.now());
    if (!ingesting) {
        return retry("baza danych");
    }
    if (*ingesting) {
        return {JobOutcome::more, {}, kWaitMs};
    }
    auto cp = ctx.checkpoint(kCheckpoint);
    if (!cp) {
        return retry("baza danych");
    }
    // Punkt kontrolny: `scan <katalog> <sieroty> <bajty>` albo `content`.
    std::istringstream in(cp->value_or("scan 0 0 0"));
    std::string phase;
    int dir = 0;
    std::int64_t files = 0;
    std::int64_t bytes = 0;
    in >> phase >> dir >> files >> bytes;
    return phase == "content" ? content(ctx) : scan(ctx, std::clamp(dir, 0, kDirs), files, bytes);
}

JobStep GogVerify::scan(app::JobContext& ctx, int dir, std::int64_t files, std::int64_t bytes) {
    if (dir < kDirs) {
        if (dir == 0) {
            std::ignore = ctx.set_progress(0, kDirs, "scan");
        }
        const fs::path root = *store_->gog_root() / "chunks" / dir_name(dir);
        // Lista katalogu bez blokady bazy; pliki o nazwie innej niż MD5 (np. `.tmp`) pomijane.
        std::vector<Listed> listed = app::DbLock::unlocked([&] {
            std::vector<Listed> out;
            // Układ stały `<ab>/<cd>/<md5c>`; recursive_directory_iterator tu dawał LNK1163 (MSVC, vftable
            // COMDAT).
            std::error_code ec;
            for (fs::directory_iterator sub(root, ec), end; !ec && sub != end; sub.increment(ec)) {
                list_files(sub->path(), out);
            }
            return out;
        });
        std::vector<crypto::Sha256Digest> bad;
        std::vector<Listed> orphans;
        for (const Listed& f : listed) {
            auto known = store_->gog_chunk_named(f.md5c);
            if (!known) {
                return retry("baza: " + known.error().message);
            }
            if (!*known) {
                orphans.push_back(f);
            } else if ((*known)->csize != f.size) {
                bad.push_back((*known)->sha256);
            }
        }
        if (!repair(bad, ctx.now())) {
            return retry("baza danych");
        }
        // Mikrochunki GogGui (5b-4b): mała sierota, której treść po rozpakowaniu jest wycinkiem SFC w bazie.
        // shortcut: małe sieroty starszych buildów są czytane w każdym przeglądzie; pamiętać sprawdzone, gdy
        // pomiar na serwerze pokaże, że to wydłuża przegląd.
        std::vector<std::optional<crypto::Sha256Digest>> contents(orphans.size());
        constexpr std::size_t kOrphanBatch = 256;
        constexpr std::size_t kOrphanWorkers = 4;
        const fs::path gog_root = *store_->gog_root();
        auto last_report = std::chrono::steady_clock::now();
        for (std::size_t base = 0; base < orphans.size(); base += kOrphanBatch) {
            const std::size_t end = std::min(orphans.size(), base + kOrphanBatch);
            app::DbLock::unlocked([&] {
                const std::size_t count = end - base;
                const std::size_t workers = std::min(kOrphanWorkers, count);
                std::vector<std::future<void>> futs;
                futs.reserve(workers);
                for (std::size_t w = 0; w < workers; ++w) {
                    const std::size_t lo = base + (count * w) / workers;
                    const std::size_t hi = base + (count * (w + 1)) / workers;
                    futs.push_back(std::async(std::launch::async, [&, lo, hi] {
                        for (std::size_t idx = lo; idx < hi; ++idx) {
                            const Listed& f = orphans[idx];
                            if (f.size <= kMicroMax) {
                                contents[idx] = micro_content(
                                    gog_root / infra::ContentStore::gog_chunk_rel(f.md5c), kMicroMax);
                            }
                        }
                    }));
                }
                for (auto& fut : futs) {
                    fut.get();
                }
            });
            const auto now_t = std::chrono::steady_clock::now();
            if (now_t - last_report >= std::chrono::milliseconds(500) || end == orphans.size()) {
                last_report = now_t;
                const std::int64_t scaled =
                    static_cast<std::int64_t>(dir) * 1000 +
                    static_cast<std::int64_t>((end * 1000) / std::max<std::size_t>(1, orphans.size()));
                std::ignore = ctx.set_progress(scaled, static_cast<std::int64_t>(kDirs) * 1000, "scan");
            }
        }
        std::int64_t micro = 0;
        std::int64_t micro_bytes = 0;
        for (std::size_t i = 0; i < orphans.size(); ++i) {
            const Listed& f = orphans[i];
            auto in_sfc =
                contents[i] ? store_->is_sfc_slice(*contents[i]) : infra::ContentResult<bool>(false);
            if (!in_sfc) {
                return retry("baza: " + in_sfc.error().message);
            }
            std::error_code ec;
            if (*in_sfc && fs::remove(*store_->gog_root() / infra::ContentStore::gog_chunk_rel(f.md5c), ec)) {
                ++micro;
                micro_bytes += static_cast<std::int64_t>(f.size);
                continue;
            }
            ++files;
            bytes += static_cast<std::int64_t>(f.size);
        }
        if (micro > 0) {
            auto m = db_->prepare(
                "UPDATE gog_verify_state SET micro_deleted = micro_deleted + ?1, micro_bytes = micro_bytes + "
                "?2 "
                "WHERE id = 1");
            if (!m || !m->bind_int(1, micro) || !m->bind_int(2, micro_bytes) || !m->step()) {
                return retry("baza danych");
            }
        }
        ++dir;
        const std::string next =
            "scan " + std::to_string(dir) + " " + std::to_string(files) + " " + std::to_string(bytes);
        if (!ctx.set_checkpoint(kCheckpoint, next) || !ctx.set_progress(dir, kDirs, "scan")) {
            return retry("baza danych");
        }
        return {JobOutcome::more, {}};
    }
    auto s = db_->prepare(
        "UPDATE gog_verify_state SET scanned_at = ?1, orphan_files = ?2, orphan_bytes = ?3 WHERE id = 1");
    const bool saved = s && s->bind_int(1, ctx.now()) && s->bind_int(2, files) && s->bind_int(3, bytes) &&
                       s->step().has_value();
    if (!saved || !ctx.set_checkpoint(kCheckpoint, "content")) {
        return retry("baza danych");
    }
    return {JobOutcome::more, {}};
}

JobStep GogVerify::content(app::JobContext& ctx) {
    const auto interval = interval_ms();
    if (!interval) {
        return retry("baza danych");
    }
    auto batch = store_->gog_verify_batch(ctx.now() - *interval, kBatchFiles, kBatchBytes);
    if (!batch) {
        return retry("baza: " + batch.error().message);
    }
    if (batch->empty()) {
        return {JobOutcome::done, {}};
    }
    const fs::path root = *store_->gog_root();
    // Bez blokady: `reads()` odczytów naraz, opóźnienie = średni czas pliku.
    enum : char { kBad, kGood, kUnread };
    constexpr int kUnreadTries = 3;
    std::vector<char> ok(batch->size(), kBad);
    const auto started = std::chrono::steady_clock::now();
    app::DbLock::unlocked([&] {
        const auto lanes = static_cast<std::size_t>(std::max(1, gate_.reads()));
        std::vector<std::jthread> threads;
        threads.reserve(lanes);
        for (std::size_t lane = 0; lane < lanes; ++lane) {
            threads.emplace_back([&, lane] {
                for (std::size_t i = lane; i < batch->size(); i += lanes) {
                    const auto& c = (*batch)[i];
                    const fs::path file = root / infra::ContentStore::gog_chunk_rel(c.md5c);
                    const auto bytes = read_capped(file, c.csize);
                    if (bytes) {
                        ok[i] = bytes->size() == c.csize && crypto::md5(*bytes) == c.md5c ? kGood : kBad;
                    } else if (unreadable(file, c.csize)) {
                        ok[i] = kUnread;
                    }
                }
            });
        }
    });
    const auto us =
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started)
            .count();
    gate_.observe(us * gate_.reads() / static_cast<std::int64_t>(batch->size()), ctx.now());

    std::vector<crypto::Sha256Digest> good;
    std::vector<crypto::Sha256Digest> bad;
    bool busy = false;
    for (std::size_t i = 0; i < batch->size(); ++i) {
        const auto& sha = (*batch)[i].sha256;
        if (ok[i] == kUnread && ++unread_[sha] < kUnreadTries) {
            busy = true;
            continue;
        }
        unread_.erase(sha);
        (ok[i] == kGood ? good : bad).push_back(sha);
    }
    if (!store_->mark_verified(good, ctx.now()) || !repair(bad, ctx.now())) {
        return retry("baza danych");
    }
    const auto counts = chunk_counts(*db_, ctx.now() - *interval);
    if (!counts || !ctx.set_progress(counts->second, counts->first, "content")) {
        return retry("baza danych");
    }
    if (busy) {
        return retry("nie da się teraz odczytać pliku gry GOG");
    }
    return {JobOutcome::more, {}};
}

bool GogVerify::repair(std::span<const crypto::Sha256Digest> bad, domain::UnixMs now) {
    for (const auto& sha : bad) {
        auto games = store_->drop_gog_chunk(sha);
        if (!games) {
            return false;
        }
        for (const std::string& pid : *games) {
            auto again = gog_.reingest(pid);
            if (!again || (*again && !jobs_->enqueue(api::ServerJobKind::gog_ingest, pid, 0, now, now))) {
                return false;
            }
        }
        std::cerr << "es-server: GOG: zły chunk usunięty, gry do ponownego pobrania: " << games->size()
                  << '\n';
    }
    if (bad.empty()) {
        return true;
    }
    auto s =
        db_->prepare("UPDATE gog_verify_state SET bad_total = bad_total + ?1, last_bad_at = ?2 WHERE id = 1");
    if (!s || !s->bind_int(1, static_cast<std::int64_t>(bad.size())) || !s->bind_int(2, now)) {
        return false;
    }
    return s->step().has_value();
}

GogResult<api::GogVerifyStatus> GogVerify::status() {
    const domain::UnixMs now = now_();
    const auto interval = interval_ms();
    if (!interval) {
        return std::unexpected(api::ErrorCode::internal);
    }
    api::GogVerifyStatus out;
    const auto counts = chunk_counts(*db_, now - *interval);
    if (!counts) {
        return std::unexpected(api::ErrorCode::internal);
    }
    out.chunks_total = counts->first;
    out.chunks_verified = counts->second;
    auto st = db_->prepare(
        "SELECT bad_total, last_bad_at, orphan_files, orphan_bytes, scanned_at, micro_deleted, micro_bytes "
        "FROM "
        "gog_verify_state WHERE id = 1");
    if (!st) {
        return std::unexpected(api::ErrorCode::internal);
    }
    auto srow = st->step();
    if (!srow) {
        return std::unexpected(api::ErrorCode::internal);
    }
    if (*srow) {
        out.bad_total = st->column_int(0);
        if (!st->column_is_null(1)) {
            out.last_bad_at = st->column_int(1);
        }
        out.orphan_files = st->column_int(2);
        out.orphan_bytes = st->column_int(3);
        if (!st->column_is_null(4)) {
            out.scanned_at = st->column_int(4);
        }
        out.micro_deleted = st->column_int(5);
        out.micro_bytes = st->column_int(6);
    }
    auto j = db_->prepare(
        "SELECT state FROM jobs WHERE kind = 'gog_verify' AND state IN ('queued', 'running', 'paused') LIMIT "
        "1");
    if (!j) {
        return std::unexpected(api::ErrorCode::internal);
    }
    auto jrow = j->step();
    if (!jrow) {
        return std::unexpected(api::ErrorCode::internal);
    }
    if (*jrow) {
        out.job_state = api::parse<api::ServerJobState>(j->column_text(0));
    }
    return out;
}

}  // namespace es::srv::gog
