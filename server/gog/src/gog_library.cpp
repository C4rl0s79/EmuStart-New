#include "es/srv/gog/gog_library.hpp"

#include "es/srv/domain/description.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace es::srv::gog {
namespace {

constexpr int kMaxDepth = 3;  // pobrania w łańcuchu (ADR 0012); dalszy klucz → `unresolved` bez żądania

struct Resolution {
    const FullFetch* fetch = nullptr;
    std::vector<std::string> chain;  // produkty na bieżącej ścieżce (cykle)
    std::string from;                // rozwiązane produkty, w kolejności
    bool resolved = false;
    std::optional<api::DescriptionRefState> issue;
};

GogResult<std::string> expand(Resolution& r, const std::string& pid, std::string_view html, int depth) {
    std::string out;
    std::size_t at = 0;
    for (const domain::DescriptionKey& k : domain::find_keys(html)) {
        out.append(html.substr(at, k.pos - at));
        at = k.pos + k.len;
        const std::string& id = k.ref.product_id;
        if (id == pid || k.ref.feature) {
            continue;  // zaślepka albo lista cech innego produktu (decyzja użytkownika 2026-12-08)
        }
        if (std::ranges::find(r.chain, id) != r.chain.end()) {
            r.issue = api::DescriptionRefState::cycle;
            continue;
        }
        if (id.size() < 6 || id.size() > 12 || depth >= kMaxDepth) {
            r.issue = r.issue.value_or(api::DescriptionRefState::unresolved);
            continue;
        }
        auto full = (*r.fetch)(id);
        if (!full) {
            return std::unexpected(full.error());
        }
        if (!*full) {
            r.issue = r.issue.value_or(api::DescriptionRefState::unresolved);
            continue;
        }
        r.chain.push_back(id);
        auto sub = expand(r, id, **full, depth + 1);
        r.chain.pop_back();
        if (!sub) {
            return sub;
        }
        out += *sub;
        r.resolved = true;
        r.from += (r.from.empty() ? "" : ",") + id;
    }
    out.append(html.substr(at));
    return out;
}

}  // namespace

GogResult<app::ResolvedText> resolve_description(const std::string& pid, std::string_view html,
                                                 const FullFetch& fetch) {
    Resolution r;
    r.fetch = &fetch;
    r.chain.push_back(pid);
    auto text = expand(r, pid, html, 0);
    if (!text) {
        return std::unexpected(text.error());
    }
    app::ResolvedText out;
    out.text = std::move(*text);
    if (r.resolved) {
        out.resolved_from = r.from;
    }
    // Z tekstem opis jest pokazywany mimo nierozwiązanego odwołania; bez tekstu `GameService` daje
    // `unresolved`, a `cycle` zostaje jako diagnoza.
    if (domain::sanitize_description(out.text).empty() && r.issue) {
        out.ref_state = *r.issue;
    } else {
        out.ref_state = r.resolved ? api::DescriptionRefState::resolved : api::DescriptionRefState::none;
    }
    return out;
}

GogLibrary::GogLibrary(infra::Database& db, GogApi& api, app::GameService& games,
                       std::function<std::int64_t()> now)
    : library_(db), store_(db), api_(&api), games_(&games), now_(std::move(now)) {}

infra::DbResult<domain::Id> GogLibrary::ensure_game(const std::string& pid, const std::string& title) {
    auto found = store_.game_by_ext_id(api::GameSource::gog, pid);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (*found) {
        return **found;
    }
    // shortcut: gra i identyfikator w dwóch transakcjach (save_game ma własną); przerwa między nimi zostawia
    // grę bez `game_ext_ids` i następna publikacja tworzy drugą — wspólna transakcja, gdy LibraryStore ją
    // przyjmie.
    domain::Game g;
    g.source = api::GameSource::gog;
    g.title = title;
    g.sort_title = title;
    auto saved = library_.save_game(std::move(g));
    if (!saved) {
        return std::unexpected(saved.error());
    }
    if (auto r = store_.save_ext_id(saved->id, api::GameSource::gog, pid); !r) {
        return std::unexpected(r.error());
    }
    return saved->id;
}

GogResult<void> GogLibrary::refresh(const std::string& pid, domain::Id game_id) {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 2> kLangs{
        {{"en-US", "en"}, {"pl-PL", "pl"}}};
    for (const auto& [locale, lang] : kLangs) {
        const FullFetch fetch = [&](const std::string& id) -> GogResult<std::optional<std::string>> {
            auto d = api_->description(id, locale);
            if (!d) {
                return std::unexpected(d.error());
            }
            return *d ? (*d)->full : std::nullopt;
        };
        auto own = fetch(pid);
        if (!own) {
            return std::unexpected(own.error());
        }
        if (!*own) {
            continue;  // 404 albo brak `full`: bez wiersza GOG w tym języku
        }
        auto resolved = resolve_description(pid, **own, fetch);
        if (!resolved) {
            return std::unexpected(resolved.error());
        }
        auto saved = games_->save_description(game_id, api::DescriptionSource::gog, lang, **own, &*resolved);
        if (!saved) {
            return std::unexpected(saved.error());
        }
    }
    return {};
}

GogResult<void> GogLibrary::refresh_if_stale(const std::string& pid) {
    auto game = store_.game_by_ext_id(api::GameSource::gog, pid);
    if (!game) {
        return std::unexpected(api::ErrorCode::internal);
    }
    if (!*game) {
        return {};
    }
    auto rows = store_.descriptions(**game);
    if (!rows) {
        return std::unexpected(api::ErrorCode::internal);
    }
    const std::int64_t now = now_();
    const bool fresh = std::ranges::any_of(*rows, [&](const infra::DescriptionRow& r) {
        return r.source == api::DescriptionSource::gog && r.checked_at && now - *r.checked_at < kRecheckMs;
    });
    return fresh ? GogResult<void>{} : refresh(pid, **game);
}

}  // namespace es::srv::gog
