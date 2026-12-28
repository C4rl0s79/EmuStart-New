#include "es/cli/app/art_sources.hpp"

#include "es/cli/app/igdb.hpp"
#include "es/cli/app/iidb_art.hpp"
#include "es/cli/app/thegamesdb_art.hpp"
#include "es/common/url.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

namespace es::cli::app {

namespace {

constexpr std::array kSources{
    ArtSource{
        api::ArtProvider::steamgriddb, "SteamGridDB",
        "Okładki, tła i logo gier, także animowane. Potrzebne jest darmowe konto (logowanie przez Steam).",
        "https://www.steamgriddb.com/profile/preferences/api", "Klucz API", ""},
    ArtSource{api::ArtProvider::iidb, "iiDB",
              "Okładki, tła i logo gier z konsol, także animowane. Potrzebne jest darmowe konto iiSU.",
              "https://iidb.iisu.network", "Klucz API", ""},
    ArtSource{
        api::ArtProvider::igdb, "IGDB",
        "Serie gier oraz okładki i tła, których nie ma SteamGridDB. Potrzebne jest darmowe konto Twitch z "
        "włączonym logowaniem dwuetapowym: zarejestruj aplikację i przepisz jej dwa pola.",
        "https://dev.twitch.tv/console/apps", "Client ID", "Client Secret"},
    ArtSource{
        api::ArtProvider::thegamesdb, "TheGamesDB",
        "Uzupełnia braki po pozostałych serwisach. Potrzebne jest darmowe konto; serwis ma miesięczną pulę "
        "zapytań.",
        "https://api.thegamesdb.net/key.php", "Klucz API", ""},
};

// Klucz trafia do nagłówka HTTP: tylko widoczne znaki ASCII.
bool valid_key(std::string_view key) {
    return !key.empty() && key.size() <= 512 &&
           std::ranges::all_of(key, [](char c) { return c > ' ' && c < '\x7F'; });
}

// Na nieznany klucz TheGamesDB odpowiada 200, zerową pulą i zerowym czasem do jej odnowienia (sprawdzone
// 2026-12-23).
bool tgdb_key_known(std::string_view body) {
    boost::system::error_code ec;
    const auto v = boost::json::parse(body, ec);
    const auto* o = ec ? nullptr : v.if_object();
    const auto positive = [&](std::string_view field) {
        const auto* n = o == nullptr ? nullptr : o->if_contains(field);
        return n != nullptr && n->is_int64() && n->get_int64() > 0;
    };
    return positive("remaining_monthly_allowance") || positive("extra_allowance") ||
           positive("allowance_refresh_timer");
}

}  // namespace

std::span<const ArtSource> art_sources() {
    return kSources;
}

std::vector<std::string> art_key_hosts() {
    return {"www.steamgriddb.com", "iidb-api.iisu.network", "api.thegamesdb.net",
            "id.twitch.tv",        "api.igdb.com",          "api.github.com"};
}

std::string art_key_name(api::ArtProvider provider) {
    return "art." + std::string(api::to_string(provider));
}

KeyCheck check_key(api::ArtProvider provider, std::string_view key, const ArtSend& send) {
    if (!valid_key(key) || std::ranges::find(kSources, provider, &ArtSource::provider) == kSources.end()) {
        return KeyCheck::malformed;
    }
    if (provider == api::ArtProvider::igdb) {
        const auto colon = key.find(':');  // „Client ID:Client Secret”
        if (colon == 0 || colon == std::string_view::npos || colon + 1 == key.size()) {
            return KeyCheck::malformed;
        }
        const auto rows = igdb(storage::SecretValue(std::string(key)), send)("games", "fields id; limit 1;");
        return rows                                         ? KeyCheck::saved
               : rows.error().why == ArtFail::Why::rejected ? KeyCheck::rejected
                                                            : KeyCheck::unavailable;
    }
    net::PublicRequest request;
    if (provider == api::ArtProvider::iidb) {
        request.url = std::string(kIidbApi) + "me/access";
        request.headers = {{"X-API-Key", std::string(key)}};
    } else if (provider == api::ArtProvider::thegamesdb) {
        request.url = std::string(kTgdbApi) +
                      "v1/API/Limit?apikey=" + common::url_encode(key);  // sql-lint-allow: adres WWW
    } else {
        request.url = "https://www.steamgriddb.com/api/v2/search/autocomplete/tetris";
        request.headers = {{"Authorization", "Bearer " + std::string(key)}};
    }
    const auto res = send(request);
    if (!res) {
        return KeyCheck::unavailable;
    }
    if (res->result_int() == 401 || res->result_int() == 403) {
        return KeyCheck::rejected;
    }
    if (res->result_int() != 200) {
        return KeyCheck::unavailable;
    }
    if (provider == api::ArtProvider::thegamesdb && !tgdb_key_known(res->body())) {
        return KeyCheck::rejected;
    }
    return KeyCheck::saved;
}

KeyCheck check_and_save_key(storage::SecretStore& keys, api::ArtProvider provider, std::string_view key,
                            const ArtSend& send) {
    const KeyCheck found = check_key(provider, key, send);
    return found != KeyCheck::saved ||
                   keys.set(art_key_name(provider), storage::SecretValue(std::string(key)))
               ? found
               : KeyCheck::not_saved;
}

ArtSend art_files(const storage::SecretStore* keys, ArtSend api, ArtSend files,
                  std::function<std::chrono::steady_clock::time_point()> now) {
    struct Access {
        std::mutex mutex;
        std::optional<std::chrono::steady_clock::time_point> until;
        bool ok = false;
    };
    std::vector<std::string> no_key;  // serwisy, do których gracz nie podał klucza (8-65)
    for (const auto& [provider, host] : {std::pair(api::ArtProvider::steamgriddb, "cdn2.steamgriddb.com"),
                                         std::pair(api::ArtProvider::thegamesdb, "cdn.thegamesdb.net")}) {
        if (keys == nullptr || !keys->contains(art_key_name(provider))) {
            no_key.emplace_back(host);
        }
    }
    return [no_key = std::move(no_key),
            key = keys == nullptr ? std::nullopt : keys->get(art_key_name(api::ArtProvider::iidb)),
            api = std::move(api), files = std::move(files), now = std::move(now),
            access = std::make_shared<Access>()](
               const net::PublicRequest& request) -> net::NetResult<net::Response> {
        const bool closed = std::ranges::any_of(no_key, [&](const std::string& host) {
            return request.url.starts_with("https://" + host + "/");
        });
        if (!closed && !request.url.starts_with(kIidbFiles)) {
            return files(request);
        }
        bool ok = false;
        if (!closed && key) {
            const std::scoped_lock lock(access->mutex);  // pliki idą naraz, pytanie o klucz jedno
            if (!access->until || now() >= *access->until) {
                access->ok = check_key(api::ArtProvider::iidb, key->reveal(), api) == KeyCheck::saved;
                access->until = now() + (access->ok ? std::chrono::minutes(10) : std::chrono::minutes(1));
            }
            ok = access->ok;
        }
        if (!ok) {
            net::Response refused;
            refused.result(401);
            return refused;
        }
        return files(request);
    };
}

}  // namespace es::cli::app
