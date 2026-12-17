#include "es/srv/gog_adopt/gog_adopt.hpp"

#include "es/common/path.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/gog_adopt/goggui_archive.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <map>
#include <system_error>
#include <tuple>
#include <utility>

namespace es::srv::gog_adopt {

namespace {

namespace fs = std::filesystem;
using api::ErrorCode;
using api::GogAdoptPhase;
using api::ServerJobState;
using app::JobOutcome;
using app::JobStep;

bool present(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

}  // namespace

GogAdopt::GogAdopt(infra::Database& db, infra::JobStore& jobs, AdoptConfig config,
                   std::function<std::int64_t()> now)
    : store_(db),
      roots_(db),
      audit_(db),
      gog_(db),
      jobs_(&jobs),
      config_(std::move(config)),
      now_(std::move(now)) {}

std::optional<GogAdopt::Refusal> GogAdopt::check(const fs::path& source) {
    if (auto a = GogGuiArchive::open(source, config_.server_id); !a) {
        return Refusal{
            a.error().code == ArchiveErrc::io_error ? ErrorCode::internal : ErrorCode::unsupported_format,
            a.error().message};
    }
    if (present(config_.target)) {
        return Refusal{ErrorCode::conflict, "katalog docelowy już istnieje"};
    }
    std::error_code ec;
    fs::create_directories(config_.target.parent_path(), ec);
    if (ec) {
        return Refusal{ErrorCode::internal, "nie można utworzyć katalogu magazynu serwera"};
    }
    const auto same = infra::same_volume(source, config_.target.parent_path());
    if (!same) {
        return Refusal{ErrorCode::internal, "nie można odczytać woluminu archiwum"};
    }
    if (!*same) {
        return Refusal{ErrorCode::conflict, "archiwum i katalog danych serwera są na różnych dyskach"};
    }
    if (infra::process_running(config_.goggui_exe)) {
        return Refusal{ErrorCode::conflict, "działa GogGui (GOGManager.exe): zamknij go i ponów przejęcie"};
    }
    return std::nullopt;
}

bool GogAdopt::write_marker(const fs::path& source) {
    if (GogGuiArchive::open(source)) {  // jeszcze archiwum GogGui: kopia oryginału, potem znacznik
        const fs::path backup = source / "archive.json.goggui";
        std::error_code ec;
        if (!present(backup) && !fs::copy_file(source / "archive.json", backup, ec)) {
            return false;
        }
        const std::string marker = boost::json::serialize(boost::json::object{
            {"format", "es-server-gog-store"}, {"server_id", config_.server_id}, {"version", 1}});
        return infra::write_text_atomic(source / "archive.json", marker);
    }
    return GogGuiArchive::open(source, config_.server_id).has_value();  // znacznik już zapisany przed awarią
}

JobStep GogAdopt::fail(std::string message) {
    std::ignore = store_.set_state(ServerJobState::failed, now_());  // błąd bazy: stan z zadania `failed`
    return {JobOutcome::fatal, std::move(message)};
}

gog::GogResult<api::GogAdoptStatus> GogAdopt::start(const api::GogAdoptRequest& req, std::string_view actor) {
    auto roots = roots_.list();
    if (!roots) {
        return std::unexpected(ErrorCode::internal);
    }
    const auto root = std::ranges::find(*roots, req.root_id, &api::LibraryRoot::id);
    if (root == roots->end()) {
        return std::unexpected(ErrorCode::not_found);
    }
    if (root->kind != api::LibraryRootKind::gog) {
        return std::unexpected(ErrorCode::validation_failed);
    }
    auto row = store_.get();
    if (!row) {
        return std::unexpected(ErrorCode::internal);
    }
    std::optional<GogAdoptPhase> phase;
    if (*row) {
        if ((*row)->state != ServerJobState::failed && (*row)->state != ServerJobState::cancelled) {
            return std::unexpected(ErrorCode::conflict);  // trwa albo czeka na kolejne fazy
        }
        phase = (*row)->phase;
    }
    const fs::path source = common::path_of(root->path);
    if (!phase || *phase <= GogAdoptPhase::marked) {
        if (auto r = check(source)) {
            return std::unexpected(r->code);
        }
    }
    const std::int64_t now = now_();
    if (!store_.begin(root->id, root->path, common::utf8_of(config_.target), now) ||
        !jobs_->enqueue(api::ServerJobKind::gog_adopt, "", 0, now, now) ||
        !audit_.record(infra::AuditEntry{now, actor, "gog.adopt", std::nullopt, std::nullopt, ""})) {
        return std::unexpected(ErrorCode::internal);
    }
    return status();
}

gog::GogResult<api::GogAdoptStatus> GogAdopt::status() {
    auto row = store_.get();
    auto jobs = jobs_->list(std::nullopt, api::ServerJobKind::gog_adopt, 1);
    if (!row || !jobs) {
        return std::unexpected(ErrorCode::internal);
    }
    if (!*row || jobs->empty()) {
        return std::unexpected(ErrorCode::not_found);
    }
    const infra::GogAdoptionRow& r = **row;
    api::GogAdoptStatus s;
    s.root_id = r.root_id;
    s.root = r.phase && *r.phase >= GogAdoptPhase::moved ? r.target_path : r.source_path;
    s.state = r.state;
    s.phase = r.phase;
    s.job_id = jobs->front().id;
    s.started_at = r.started_at.value_or(0);
    if (auto c = store_.counts()) {
        s.counts = *c;
    }
    s.finished_at = r.finished_at;
    if (const auto& e = jobs->front().error; r.state == ServerJobState::failed && e) {
        s.error = e->substr(0, 512);
    }
    return s;
}

JobStep GogAdopt::step(app::JobContext& ctx) {
    auto row = store_.get();
    if (!row) {
        return {JobOutcome::retry, "baza danych"};
    }
    if (!*row) {
        return {JobOutcome::fatal, "brak przejęcia w gog_adoption"};
    }
    if (!store_.set_state(ServerJobState::running, std::nullopt)) {
        return {JobOutcome::retry, "baza danych"};
    }
    const fs::path source = common::path_of((*row)->source_path);
    const fs::path& target = config_.target;
    GogAdoptPhase phase = (*row)->phase.value_or(GogAdoptPhase::checked);
    // Każda faza najpierw w bazie, potem krok (ADR 0016: dziennik przed krokiem); postęp = etap z 5 i jego
    // nazwa (events.md §4.7).
    const auto enter = [&](GogAdoptPhase p) {
        static constexpr std::array<std::string_view, 5> kStages{"checking", "moving", "moving", "cleaning",
                                                                 "indexing"};
        const auto i = std::min<std::size_t>(p == GogAdoptPhase::checked   ? 0
                                             : p == GogAdoptPhase::marked  ? 1
                                             : p == GogAdoptPhase::moving  ? 2
                                             : p == GogAdoptPhase::cleaned ? 3
                                                                           : 4,
                                             kStages.size() - 1);
        return store_.set_phase(p).has_value() &&
               ctx.set_progress(static_cast<std::int64_t>(i), static_cast<std::int64_t>(kStages.size()),
                                kStages[i])
                   .has_value();
    };

    if (phase == GogAdoptPhase::checked) {
        if (!enter(GogAdoptPhase::checked)) {
            return {JobOutcome::retry, "baza danych"};
        }
        if (auto r = check(source)) {
            return fail(r->message);
        }
        phase = GogAdoptPhase::marked;
    }
    if (phase == GogAdoptPhase::marked) {
        if (!enter(GogAdoptPhase::marked)) {
            return {JobOutcome::retry, "baza danych"};
        }
        if (!write_marker(source)) {
            return fail("nie można zapisać znacznika archive.json");
        }
        phase = GogAdoptPhase::moving;
    }
    if (phase == GogAdoptPhase::moving) {
        if (!enter(GogAdoptPhase::moving)) {
            return {JobOutcome::retry, "baza danych"};
        }
        const bool src = present(source);
        const bool dst = present(target);
        if (src && !dst) {
            std::expected<void, infra::MoveDirErrc> moved = std::unexpected(infra::MoveDirErrc::in_use);
            if (!infra::process_running(config_.goggui_exe)) {
                moved = infra::move_dir(source, target);
            }
            if (!moved) {
                if (moved.error() == infra::MoveDirErrc::in_use) {
                    std::ignore = store_.set_phase(GogAdoptPhase::marked);  // przeniesienie się nie zaczęło
                    return fail(std::string(kInUse));
                }
                return fail(moved.error() == infra::MoveDirErrc::not_same_volume
                                ? "archiwum i katalog danych serwera są na różnych dyskach"
                                : "przeniesienie archiwum nie powiodło się");
            }
        } else if (src || !dst) {
            // Oba katalogi albo żaden: serwer niczego nie usuwa, decyzja administratora.
            return fail("stan niejednoznaczny: istnieją oba katalogi archiwum albo żaden");
        }
        if (!store_.mark_moved()) {
            return {JobOutcome::retry, "baza danych"};
        }
        phase = GogAdoptPhase::moved;
    }
    if (!lock_store()) {
        return fail("nie można otworzyć es-server.lock w magazynie GOG");
    }
    if (phase == GogAdoptPhase::moved || phase == GogAdoptPhase::cleaned) {
        if (!enter(GogAdoptPhase::cleaned)) {
            return {JobOutcome::retry, "baza danych"};
        }
        if (!cleanup()) {
            return fail("nie można usunąć plików tymczasowych GogGui z magazynu");
        }
        phase = GogAdoptPhase::indexing;
    }
    if (phase == GogAdoptPhase::indexing) {
        if (!enter(GogAdoptPhase::indexing)) {
            return {JobOutcome::retry, "baza danych"};
        }
        if (auto refused = index(ctx.now())) {
            return fail(std::move(*refused));
        }
        if (!store_.finish(ctx.now())) {
            return {JobOutcome::retry, "baza danych"};
        }
    }
    return {JobOutcome::done, {}};
}

bool GogAdopt::cleanup() {
    return app::DbLock::unlocked([&] {
        std::error_code ec;
        fs::recursive_directory_iterator it(config_.target, fs::directory_options::skip_permission_denied,
                                            ec);
        for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (it.depth() == 0 && it->is_directory(ec) && it->path().filename() == "exchange") {
                it.disable_recursion_pending();  // dane pomocnicze GogGui, nie archiwum
                continue;
            }
            const fs::path ext = it->path().extension();
            if ((ext == ".tmp" || ext == ".gogpart") && it->is_regular_file(ec)) {
                fs::remove(it->path(), ec);
            }
        }
        return !ec;
    });
}

std::optional<std::string> GogAdopt::index(std::int64_t now) {
    const auto account = gog_.account();
    auto owned = gog_.owned_games();
    if (!account || !owned) {
        return "baza danych";
    }
    if (account->state != api::GogAccountState::connected || owned->empty()) {
        return std::string(kNoGog);
    }
    const auto archive = GogGuiArchive::open(config_.target, config_.server_id);
    if (!archive) {
        return "archiwum: " + archive.error().message;
    }
    auto scan = archive->scan();
    if (!scan) {
        return "archiwum: " + scan.error().message;
    }
    // Gra → build: kompletny rekord ma pierwszeństwo przed niekompletnym.
    std::map<std::string, std::pair<std::string, bool>> games;
    for (const BuildRecord& r : scan->records) {
        auto [it, added] = games.try_emplace(r.product_id, r.build_id, r.complete);
        if (!added && r.complete && !it->second.second) {
            it->second = {r.build_id, true};
        }
    }
    std::ranges::sort(*owned);
    for (const auto& [pid, build] : games) {
        const bool mine = std::ranges::binary_search(*owned, pid);
        const auto state = !mine          ? api::ImportRecordState::skipped
                           : build.second ? api::ImportRecordState::pending
                                          : api::ImportRecordState::incomplete;
        if (!store_.put_record(pid, build.first, state) ||
            (mine && !jobs_->enqueue(api::ServerJobKind::gog_check, pid, 0, now, now))) {
            return "baza danych";
        }
    }
    return std::nullopt;
}

bool GogAdopt::lock_store() {
    if (lock_) {
        return true;
    }
    auto row = store_.get();
    if (!row || !*row || !(*row)->phase || *(*row)->phase < GogAdoptPhase::moved) {
        return row.has_value();  // nic do zablokowania
    }
    lock_ = infra::ExclusiveLock::open(config_.target / "es-server.lock");
    return lock_.has_value();
}

bool GogAdopt::ingest_allowed() {
    auto row = store_.get();
    if (!row) {
        return false;
    }
    if (!*row || (*row)->phase == GogAdoptPhase::done) {
        return true;
    }
    return (*row)->state == ServerJobState::cancelled &&
           (!(*row)->phase || *(*row)->phase < GogAdoptPhase::moved);
}

}  // namespace es::srv::gog_adopt
