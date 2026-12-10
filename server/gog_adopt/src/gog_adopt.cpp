#include "es/srv/gog_adopt/gog_adopt.hpp"

#include "es/srv/gog_adopt/goggui_archive.hpp"

#include <boost/json.hpp>

#include <algorithm>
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

fs::path path_of(const std::string& utf8) {
    return {std::u8string(utf8.begin(), utf8.end())};
}

std::string utf8_of(const fs::path& p) {
    const std::u8string u = p.u8string();
    return {u.begin(), u.end()};
}

bool present(const fs::path& p) {
    std::error_code ec;
    return fs::exists(p, ec);
}

}  // namespace

GogAdopt::GogAdopt(infra::Database& db, infra::JobStore& jobs, AdoptConfig config,
                   std::function<std::int64_t()> now)
    : store_(db), roots_(db), audit_(db), jobs_(&jobs), config_(std::move(config)), now_(std::move(now)) {}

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
    const fs::path source = path_of(root->path);
    if (!phase || *phase <= GogAdoptPhase::marked) {
        if (auto r = check(source)) {
            return std::unexpected(r->code);
        }
    }
    const std::int64_t now = now_();
    if (!store_.begin(root->id, root->path, utf8_of(config_.target), now) ||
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
    s.finished_at = r.finished_at;
    if (const auto& e = jobs->front().error; r.state == ServerJobState::failed && e) {
        s.error = e->substr(0, 512);
    }
    return s;
}

JobStep GogAdopt::step(app::JobContext& /*ctx*/) {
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
    const fs::path source = path_of((*row)->source_path);
    const fs::path& target = config_.target;
    GogAdoptPhase phase = (*row)->phase.value_or(GogAdoptPhase::checked);
    // Każda faza najpierw w bazie, potem krok (ADR 0016: dziennik przed krokiem).
    const auto enter = [&](GogAdoptPhase p) { return store_.set_phase(p).has_value(); };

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
    }
    if (!lock_store()) {
        return fail("nie można otworzyć es-server.lock w magazynie GOG");
    }
    // shortcut: po `moved` zadanie kończy się, a przejęcie czeka (`paused`) na fazy `cleaned`…`done` z 5b-3.
    if (!store_.set_state(ServerJobState::paused, std::nullopt)) {
        return {JobOutcome::retry, "baza danych"};
    }
    return {JobOutcome::done, {}};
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
    return row && (!*row || (*row)->phase == GogAdoptPhase::done);
}

}  // namespace es::srv::gog_adopt
