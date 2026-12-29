#include "es/srv/gog/gog_library.hpp"

#include "es/srv/domain/description.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <iostream>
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
    : library_(db), store_(db), gog_(db), api_(&api), games_(&games), now_(std::move(now)) {}

infra::DbResult<domain::Id> GogLibrary::ensure_game(const std::string& pid, const std::string& title) {
    auto found = store_.game_by_ext_id(api::GameSource::gog, pid);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (*found) {
        return **found;
    }
    domain::Game g;
    g.source = api::GameSource::gog;
    g.title = title;
    g.sort_title = title;
    auto saved = library_.save_game(std::move(g), pid);  // gra i numer GOG w jednej transakcji
    if (!saved) {
        return std::unexpected(saved.error());
    }
    return saved->id;
}

GogResult<std::vector<std::pair<std::string_view, std::string_view>>> GogLibrary::description_locales() {
    const auto accounts = store_.account_languages();
    if (!accounts) {
        return std::unexpected(api::ErrorCode::internal);
    }
    std::vector<std::pair<std::string_view, std::string_view>> out;
    for (const auto& l : kDescriptionLocales) {
        if (l.second == "en" || std::ranges::any_of(*accounts, [&](const std::string& a) {
                return std::string_view(a).substr(0, a.find('-')) == l.second;
            })) {
            out.push_back(l);
        }
    }
    return out;
}

GogResult<void> GogLibrary::refresh(const std::string& pid, domain::Id game_id) {
    const auto locales = description_locales();
    if (!locales) {
        return std::unexpected(locales.error());
    }
    const auto one = [&](std::string_view locale, std::string_view lang) -> GogResult<void> {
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
            return {};  // 404 albo brak `full`: bez wiersza GOG w tym języku
        }
        auto resolved = resolve_description(pid, **own, fetch);
        if (!resolved) {
            return std::unexpected(resolved.error());
        }
        auto saved = games_->save_description(game_id, api::DescriptionSource::gog, lang, **own, &*resolved);
        if (!saved) {
            return std::unexpected(saved.error());
        }
        return {};
    };
    for (const auto& [locale, lang] : *locales) {
        // Dodatkowy język jednego konta nie może odebrać innym opisu i metadanych gry.
        if (auto r = one(locale, lang);
            !r && (lang == "en" || r.error() == api::ErrorCode::gog_auth_required ||
                   r.error() == api::ErrorCode::internal)) {
            return r;
        }
    }
    return refresh_game(pid, game_id);
}

GogResult<void> GogLibrary::refresh_game(const std::string& pid, domain::Id game_id) {
    auto info = api_->game_v2(pid);
    if (!info) {
        return std::unexpected(info.error());
    }
    if (!*info) {
        return {};  // 404: gra bez danych v2
    }
    const GogGameV2& v = **info;
    auto meta = store_.meta(game_id);
    if (!meta) {
        return std::unexpected(api::ErrorCode::internal);
    }
    api::GameMeta m = meta->value_or(api::GameMeta{});
    m.developer = v.developer ? v.developer : m.developer;
    m.publisher = v.publisher ? v.publisher : m.publisher;
    if (!v.genres.empty()) {
        m.genres = v.genres;
    }
    m.release_date = v.release_date ? v.release_date : m.release_date;
    const api::GameMeta was = meta->value_or(api::GameMeta{});
    const bool relist = m.genres != was.genres || m.developer != was.developer;  // są na liście klientów
    if (m != meta->value_or(api::GameMeta{})) {
        if (auto r = store_.save_meta(game_id, m); !r) {
            return std::unexpected(api::ErrorCode::internal);
        }
    }

    std::optional<crypto::Sha256Digest> cover;
    if (media_.store != nullptr) {
        for (const auto& [kind, url] : images_of(pid, v)) {
            if (auto c = fetch_image(pid, game_id, kind, url); c && kind == api::MediaKind::cover) {
                cover = c;
            }
        }
    }
    std::optional<int> year;
    if (v.release_date) {
        int y = 0;
        const char* b = v.release_date->data();
        if (std::from_chars(b, b + 4, y).ec == std::errc{} && y >= 1950 && y <= 2100) {
            year = y;
        }
    }
    auto game = library_.find_game(game_id);
    if (!game || !*game) {
        return std::unexpected(api::ErrorCode::internal);
    }
    domain::Game g = **game;
    g.year = year ? year : g.year;
    g.cover_sha256 = cover ? cover : g.cover_sha256;
    if (g != **game || relist) {
        if (auto r = library_.save_game(std::move(g));
            !r) {  // nowy `rev`: klienci dostają zmianę synchronizacją
            return std::unexpected(api::ErrorCode::internal);
        }
    }
    return {};
}

std::vector<std::pair<api::MediaKind, std::string>> GogLibrary::images_of(const std::string& pid,
                                                                          const GogGameV2& v) {
    auto out = v.images;
    if (std::ranges::none_of(out, [](const auto& i) { return i.first == api::MediaKind::logo; })) {
        if (auto p = api_->product(pid); p && *p && (*p)->logo) {
            out.emplace_back(api::MediaKind::logo, *(*p)->logo);
        }
    }
    return out;
}

std::optional<crypto::Sha256Digest> GogLibrary::fetch_image(const std::string& pid,
                                                            std::optional<domain::Id> game_id,
                                                            api::MediaKind kind, const std::string& url) {
    const auto fail = [&](std::string_view why) {
        std::cerr << "es-server: GOG " << pid << ": grafika " << api::to_string(kind) << " pominięta: " << why
                  << '\n';
        return std::nullopt;
    };
    auto known = gog_.media_ref(pid, kind);
    if (!known) {
        return fail("baza");
    }
    if (*known && (*known)->url == url) {
        // Ta sama grafika już w magazynie (nazwa GOG = skrót treści), np. z synchronizacji przed powstaniem
        // gry: gra bez domyślnej grafiki tego rodzaju dostaje ją bez ponownego pobrania i dekodowania.
        if (!game_id) {
            return std::nullopt;
        }
        auto current = media_.store->default_source(*game_id, kind);
        // Grafika zapasowa (IGDB) ustępuje sklepowej, tak jak przy nowym adresie.
        if (!current || *current == api::MediaSource::manual || *current == api::MediaSource::gog) {
            return std::nullopt;
        }
        if (auto r = media_.store->link(*game_id, kind, (*known)->media_id, api::MediaSource::gog, true);
            !r) {
            return fail(r.error().message);
        }
        crypto::Sha256Digest sha{};
        if ((*known)->sha256.size() != sha.size()) {
            return std::nullopt;
        }
        std::memcpy(sha.data(), (*known)->sha256.data(), sha.size());
        return sha;
    }
    auto bytes = media_.fetch(url);
    if (!bytes) {
        return fail("pobieranie");
    }
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes->data());  // NOLINT(*-reinterpret-cast)
    auto image = media_.decode(std::span(data, bytes->size()));
    if (!image) {
        return fail(image.error().message);
    }
    auto id = media_.store->add(*image);
    if (!id) {
        return fail(id.error().message);
    }
    if (!game_id) {
        if (auto r = gog_.set_media_url(pid, kind, url, *id); !r) {
            return fail("baza");
        }
        return std::nullopt;
    }
    auto current = media_.store->default_source(*game_id, kind);
    if (!current) {
        return fail(current.error().message);
    }
    const bool is_default = *current != api::MediaSource::manual;  // ADR 0020: manual > gog > launchbox
    if (auto r = media_.store->link(*game_id, kind, *id, api::MediaSource::gog, is_default); !r) {
        return fail(r.error().message);
    }
    if (auto r = gog_.set_media_url(pid, kind, url, *id); !r) {
        return fail("baza");
    }
    return is_default ? std::optional(image->source_sha256) : std::nullopt;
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
    const auto locales = description_locales();
    if (!locales) {
        return std::unexpected(locales.error());
    }
    // Świeża, gdy ma niedawny opis w każdym potrzebnym języku (nowy język konta = pobranie teraz).
    const bool fresh = std::ranges::all_of(*locales, [&](const auto& l) {
        return std::ranges::any_of(*rows, [&](const infra::DescriptionRow& r) {
            return r.source == api::DescriptionSource::gog && r.lang == l.second && r.checked_at &&
                   now - *r.checked_at < kRecheckMs;
        });
    });
    // shortcut: gra, dla której GOG nie podaje logo (ani w v2, ani w produkcie), jest odświeżana przy każdym
    // `gog_check`; znacznik „sprawdzono” w `gog_media`, gdy takich gier okaże się dużo.
    auto has_media = gog_.has_logo(pid);
    if (!has_media) {
        return std::unexpected(api::ErrorCode::internal);
    }
    const bool media_ok = media_.store == nullptr || *has_media;
    return fresh && media_ok ? GogResult<void>{} : refresh(pid, **game);
}

GogResult<void> GogLibrary::prefetch_media(const std::string& pid) {
    if (media_.store == nullptr) {
        return {};
    }
    auto has_media = gog_.has_logo(pid);
    auto game = store_.game_by_ext_id(api::GameSource::gog, pid);
    if (!has_media || !game) {
        return std::unexpected(api::ErrorCode::internal);
    }
    if (*has_media || *game) {
        return {};  // gra w bibliotece: opisy i grafiki odświeża `gog_check`
    }
    auto info = api_->game_v2(pid);
    if (!info) {
        return std::unexpected(info.error());
    }
    if (!*info) {
        return {};  // 404: gra bez danych v2
    }
    // shortcut: gra, dla której GOG nie podaje grafik, jest pytana przy każdej synchronizacji (jedno
    // zapytanie); znacznik „sprawdzono” w `gog_media`, gdy takich gier okaże się dużo.
    for (const auto& [kind, url] : images_of(pid, **info)) {
        std::ignore = fetch_image(pid, std::nullopt, kind, url);
    }
    return {};
}

}  // namespace es::srv::gog
