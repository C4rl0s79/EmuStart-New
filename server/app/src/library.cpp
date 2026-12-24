#include "es/srv/app/library.hpp"

#include "es/srv/domain/library.hpp"

#include <variant>

namespace es::srv::app {

namespace {

using api::ApiError;
using api::ErrorCode;

std::unexpected<ApiError> db_failure() {
    return std::unexpected(ApiError{ErrorCode::internal, "", "błąd bazy biblioteki"});
}

}  // namespace

std::expected<api::ReleasePage, ApiError> LibraryService::releases(std::int64_t since) {
    auto page = store_->releases(since, api::kMaxReleasePage);
    if (!page) {
        return db_failure();
    }
    return std::move(*page);
}

std::expected<api::LibraryPage, ApiError> LibraryService::page(const api::LibraryQuery& query) {
    const auto server_rev = store_->server_rev();
    if (!server_rev) {
        return db_failure();
    }
    api::LibraryPage out;
    out.server_rev = *server_rev;

    std::optional<std::int64_t> since = query.since;
    domain::SnapshotCursor snapshot{*server_rev, 0};
    if (query.cursor) {
        const auto cursor = domain::decode_cursor(*query.cursor);
        if (!cursor) {
            return std::unexpected(ApiError{ErrorCode::validation_failed, "/cursor", "nieznany kursor"});
        }
        if (const auto* d = std::get_if<domain::DeltaCursor>(&*cursor)) {
            since = d->after_rev;
        } else {
            snapshot = std::get<domain::SnapshotCursor>(*cursor);
            // Kursor z innej bazy serwera (rev z przyszłości): klient zaczyna od nowa.
            if (snapshot.rev > *server_rev) {
                out.rev = *server_rev;
                out.reset = true;
                return out;
            }
        }
    }

    if (since) {
        const auto min_rev = store_->min_rev();
        if (!min_rev) {
            return db_failure();
        }
        // Dziennik przycięty poniżej `since` albo `since` z innej bazy (C-8).
        if (*since < *min_rev || *since > *server_rev) {
            out.rev = *server_rev;
            out.reset = true;
            return out;
        }
        auto changes = store_->changes_since(*since, query.limit + 1);
        if (!changes) {
            return db_failure();
        }
        const bool more = changes->size() > query.limit;
        if (more) {
            changes->resize(query.limit);
        }
        out.rev = changes->empty() ? *since : changes->back().rev;
        for (const infra::ChangeRow& c : *changes) {
            if (c.key.empty()) {
                continue;  // gra bez numeru platformy nie istnieje dla klientów (5c-29)
            }
            if (c.game) {
                out.upserts.push_back(domain::to_item(*c.game));
            } else {
                out.deletes.push_back(c.key);
            }
        }
        if (more) {
            out.next_cursor = domain::encode_cursor(domain::DeltaCursor{out.rev});
        }
        return out;
    }

    auto games = store_->snapshot(snapshot.after_id, query.limit + 1);
    if (!games) {
        return db_failure();
    }
    const bool more = games->size() > query.limit;
    if (more) {
        games->resize(query.limit);
    }
    out.rev = snapshot.rev;
    out.upserts.reserve(games->size());
    for (const domain::Game& g : *games) {
        if (!g.key.empty()) {  // gra bez numeru platformy nie istnieje dla klientów (5c-29)
            out.upserts.push_back(domain::to_item(g));
        }
    }
    if (more) {
        out.next_cursor = domain::encode_cursor(domain::SnapshotCursor{snapshot.rev, games->back().id});
    }
    return out;
}

}  // namespace es::srv::app
