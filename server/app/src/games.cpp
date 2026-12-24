#include "es/srv/app/games.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <utility>

namespace es::srv::app {

namespace {

using api::ErrorCode;

bool usable(api::DescriptionRefState state) noexcept {
    return state == api::DescriptionRefState::none || state == api::DescriptionRefState::resolved;
}

}  // namespace

GameService::GameService(infra::LibraryStore& library, infra::GameStore& games, infra::MediaStore& media,
                         GameConfig config, std::function<domain::UnixMs()> now)
    : library_(&library), games_(&games), media_(&media), config_(std::move(config)), now_(std::move(now)) {}

std::expected<SavedDescription, ErrorCode> GameService::save_description(domain::Id game_id,
                                                                         api::DescriptionSource source,
                                                                         std::string_view lang,
                                                                         std::string_view raw,
                                                                         const ResolvedText* resolved) {
    if (!api::is_language_tag(lang)) {
        return std::unexpected(ErrorCode::validation_failed);
    }
    const auto game = library_->find_game(game_id);
    if (!game) {
        return std::unexpected(ErrorCode::internal);
    }
    if (!*game || (*game)->deleted) {
        return std::unexpected(ErrorCode::not_found);
    }
    const std::vector<api::DescriptionBlock> blocks =
        domain::sanitize_description(resolved != nullptr ? std::string_view(resolved->text) : raw);
    SavedDescription out;
    if (resolved != nullptr) {
        out.ref_state = blocks.empty() && usable(resolved->ref_state) ? api::DescriptionRefState::unresolved
                                                                      : resolved->ref_state;
    } else {
        out.ref = domain::find_reference(blocks);
        out.ref_state = out.ref ? api::DescriptionRefState::unresolved : api::DescriptionRefState::none;
    }

    infra::DescriptionRow row;
    row.source = source;
    row.lang = std::string(lang);
    row.text_raw = std::string(raw.substr(0, domain::kMaxDescriptionInput));
    row.blocks_json = api::to_json(blocks);
    row.ref_state = out.ref_state;
    if (resolved != nullptr) {
        row.resolved_from = resolved->resolved_from;
    }
    row.fetched_at = now_();
    row.checked_at = row.fetched_at;
    if (!games_->save_description(game_id, row)) {
        return std::unexpected(ErrorCode::internal);
    }
    return out;
}

std::optional<api::GameDescription> GameService::pick_description(
    const std::vector<infra::DescriptionRow>& rows, std::optional<api::DescriptionSource> choice,
    const std::vector<std::string>& languages) const {
    // Porównanie po języku bez odmiany: `pt-BR` gracza pasuje do opisu `pt`.
    const auto rank_in = [](const std::vector<std::string>& list, std::string_view lang) {
        const auto base = [](std::string_view s) { return s.substr(0, s.find('-')); };
        const auto it =
            std::ranges::find_if(list, [&](const std::string& l) { return base(l) == base(lang); });
        return static_cast<std::size_t>(it - list.begin());
    };
    const auto lang_rank = [&](const std::string& lang) {
        const std::size_t own = rank_in(languages, lang);
        return own < languages.size() ? own : own + rank_in(config_.description_langs, lang);
    };
    std::vector<const infra::DescriptionRow*> candidates;
    for (const infra::DescriptionRow& r : rows) {
        if (usable(r.ref_state)) {
            candidates.push_back(&r);
        }
    }
    // Wybór administratora na początku, potem kolejność automatyczna; w obrębie źródła język z listy serwera.
    std::ranges::stable_sort(candidates, [&](const infra::DescriptionRow* a, const infra::DescriptionRow* b) {
        const bool ca = choice && a->source == *choice;
        const bool cb = choice && b->source == *choice;
        if (ca != cb) {
            return ca;
        }
        if (a->source != b->source) {
            return domain::source_rank(a->source) < domain::source_rank(b->source);
        }
        return lang_rank(a->lang) < lang_rank(b->lang);
    });
    for (const infra::DescriptionRow* r : candidates) {
        auto blocks = api::parse_description_blocks(r->blocks_json);
        if (!blocks || blocks->empty()) {
            continue;
        }
        return api::GameDescription{std::move(*blocks), r->source, r->lang, r->ref_state};
    }
    return std::nullopt;
}

std::expected<std::optional<domain::Id>, ErrorCode> GameService::resolve(std::string_view key) {
    const auto parts = domain::split_game_key(key);
    if (!parts) {
        return std::unexpected(ErrorCode::validation_failed);
    }
    const auto id = games_->game_by_ext_id(parts->source, parts->ext_id);
    if (!id) {
        return std::unexpected(ErrorCode::internal);
    }
    return *id;
}

std::expected<std::optional<api::GameDetails>, ErrorCode> GameService::details(
    std::string_view key, const std::vector<std::string>& languages) {
    const auto id = resolve(key);
    if (!id) {
        return std::unexpected(id.error());
    }
    return *id ? details(**id, languages) : std::optional<api::GameDetails>{};
}

std::expected<std::optional<api::GameDetails>, ErrorCode> GameService::details(
    domain::Id game_id, const std::vector<std::string>& languages) {
    const auto game = library_->find_game(game_id);
    if (!game) {
        return std::unexpected(ErrorCode::internal);
    }
    if (!*game || (*game)->deleted) {
        return std::nullopt;
    }
    const domain::Game& g = **game;
    if (g.key.empty()) {
        return std::nullopt;  // gra bez numeru platformy nie istnieje dla klientów (5c-29)
    }
    api::GameDetails out;
    out.id = g.key;
    out.source = g.source;
    out.system_id = g.system_id;
    out.title = g.title;
    out.sort_title = g.sort_title;
    out.year = g.year;
    out.rev = g.rev;

    const auto meta = games_->meta(game_id);
    const auto ext = games_->ext_ids(game_id);
    const auto rows = games_->descriptions(game_id);
    const auto choice = games_->description_choice(game_id);
    if (!meta || !ext || !rows || !choice) {
        return std::unexpected(ErrorCode::internal);
    }
    out.meta = *meta;
    if (!ext->empty()) {
        api::GameExt e;
        for (const auto& [source, id] : *ext) {
            if (source == api::GameSource::gog) {
                e.gog_product_id = id;
            } else if (source == api::GameSource::steam) {
                std::int64_t appid = 0;
                const auto [ptr, ec] = std::from_chars(id.data(), id.data() + id.size(), appid);
                if (ec == std::errc{} && ptr == id.data() + id.size() && appid >= 1 &&
                    appid <= 4294967295LL) {
                    e.steam_appid = appid;
                }
            }
        }
        out.ext = std::move(e);
    }
    out.description = pick_description(*rows, *choice, languages);
    auto media = media_->game_media(game_id);
    if (!media) {
        return std::unexpected(ErrorCode::internal);
    }
    out.media = std::move(*media);
    // Metadane zapisują importery; wartość spoza kontraktu nie może zepsuć odpowiedzi, więc jest pomijana.
    if (!api::parse_game_details(api::to_json(out))) {
        out.meta.reset();
        out.ext.reset();
    }
    return out;
}

}  // namespace es::srv::app
