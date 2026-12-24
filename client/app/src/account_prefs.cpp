#include "es/cli/app/account_prefs.hpp"

#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <map>
#include <utility>

namespace es::cli::app {

namespace {

namespace http = boost::beast::http;

std::unexpected<ClientError> fail(std::string message) {
    return std::unexpected(ClientError{ClientErrc::protocol, "preferencje: " + std::move(message)});
}

std::string_view base_of(std::string_view lang) {
    return lang.substr(0, lang.find('-'));
}

// Nazwy plików podają język tylko wtedy, gdy odbiega od języka regionu (`(Japan)` = po japońsku).
// Region bez jednego języka (`Asia`, `Belgium`) nie ma wpisu.
std::optional<std::string_view> region_language(std::string_view region) {
    static const std::map<std::string_view, std::string_view> kLanguages{
        {"USA", "en"},       {"World", "en"},     {"Europe", "en"},    {"UK", "en"},
        {"Australia", "en"}, {"Canada", "en"},    {"Ireland", "en"},   {"New Zealand", "en"},
        {"Japan", "ja"},     {"Germany", "de"},   {"Austria", "de"},   {"France", "fr"},
        {"Spain", "es"},     {"Mexico", "es"},    {"Argentina", "es"}, {"Italy", "it"},
        {"Korea", "ko"},     {"Brazil", "pt"},    {"Portugal", "pt"},  {"China", "zh"},
        {"Taiwan", "zh"},    {"Hong Kong", "zh"}, {"Sweden", "sv"},    {"Netherlands", "nl"},
        {"Poland", "pl"},    {"Russia", "ru"},    {"Denmark", "da"},   {"Norway", "no"},
        {"Finland", "fi"},   {"Greece", "el"},    {"Turkey", "tr"},    {"Israel", "he"},
        {"Croatia", "hr"},   {"Czech", "cs"},     {"Hungary", "hu"},   {"Latin America", "es"}};
    const auto it = kLanguages.find(region);
    return it == kLanguages.end() ? std::nullopt : std::optional(it->second);
}

// Pusta lista = nie da się ustalić.
std::vector<std::string> languages_of(const api::RomVariant& v) {
    if (!v.languages.empty()) {
        return v.languages;
    }
    std::vector<std::string> out;
    for (const std::string& r : v.regions) {
        const auto lang = region_language(r);
        if (!lang) {
            return {};
        }
        out.emplace_back(*lang);
    }
    return out;
}

}  // namespace

std::optional<std::size_t> language_rank(const std::vector<std::string>& player, std::string_view lang) {
    const auto it = std::ranges::find(player, base_of(lang), [](const std::string& l) { return base_of(l); });
    return it == player.end() ? std::nullopt : std::optional(static_cast<std::size_t>(it - player.begin()));
}

std::vector<std::string> player_languages(const std::vector<std::string>& system) {
    std::vector<std::string> out;
    for (const std::string& tag : system) {
        const std::string lang(base_of(tag));
        if (lang != "en" && api::is_language_tag(lang) && !language_rank(out, lang) && out.size() < 15) {
            out.push_back(lang);
        }
    }
    // Windows po angielsku: angielski jest głównym językiem, nie dodatkiem.
    const bool english = !system.empty() && base_of(system.front()) == "en";
    out.insert(english ? out.begin() : out.end(), "en");
    return out;
}

ClientResult<api::AccountPreferences> sync_preferences(Session& session,
                                                       const std::vector<std::string>& system) {
    auto res = session.send(net::Request{http::verb::get, "/api/v1/me/preferences", {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return fail("serwer odpowiedział " + std::to_string(res->result_int()));
    }
    auto prefs = api::parse_account_preferences(res->body());
    if (!prefs) {
        return fail("odpowiedź spoza kontraktu");
    }
    if (!prefs->saved) {
        prefs->rom_languages = player_languages(system);
        if (auto r = save_preferences(session, *prefs); !r) {
            return std::unexpected(std::move(r.error()));
        }
        prefs->saved = true;
    }
    return std::move(*prefs);
}

ClientResult<void> save_preferences(Session& session, const api::AccountPreferences& prefs) {
    auto res = session.send(
        net::Request{http::verb::put, "/api/v1/me/preferences", api::to_json(prefs), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return fail("zapis odrzucony (" + std::to_string(res->result_int()) + ")");
    }
    return {};
}

std::optional<TranslationOffer> translation_offer(const api::GameDetails& game,
                                                  const std::vector<std::string>& player) {
    const auto original = std::ranges::find_if(game.variants, &api::RomVariant::is_default);
    if (game.variant_choice || original == game.variants.end() || original->translation_lang) {
        return std::nullopt;
    }
    const auto spoken = languages_of(*original);
    if (spoken.empty() || std::ranges::any_of(spoken, [&](const std::string& l) {
            return language_rank(player, l).has_value();
        })) {
        return std::nullopt;
    }
    std::optional<TranslationOffer> best;
    std::size_t best_rank = player.size();
    for (const api::RomVariant& v : game.variants) {
        if (v.hidden || !v.translation_lang) {
            continue;
        }
        if (const auto rank = language_rank(player, *v.translation_lang); rank && *rank < best_rank) {
            best_rank = *rank;
            best = TranslationOffer{original->id, v.id, spoken.front(), *v.translation_lang};
        }
    }
    return best;
}

}  // namespace es::cli::app
