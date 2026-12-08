#pragma once

// Wspólna atrapa GOG testów es_srv_gog: transport zapisujący żądania, odpowiedzi według adresu.
#include "es/srv/gog/gog_auth.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace es_gog_test {

using namespace es::srv::gog;
using namespace es::srv::infra;
namespace bhttp = boost::beast::http;

// Wartości testowe atrapy, nie prawdziwe dane logowania.
inline const std::string kAccess1 = "dostep-pierwszy";
inline const std::string kAccess2 = "dostep-drugi";
inline const std::string kActor = "local:S-1-5-21-1";
constexpr std::int64_t kDay = 24LL * 60 * 60 * 1000;

struct Dir {
    explicit Dir(const char* prefix = "es_gog_") : path(make(prefix)) {
        std::filesystem::create_directories(path);
    }
    static std::filesystem::path make(const char* prefix) {
        return std::filesystem::temp_directory_path() /
               (std::string(prefix) + std::to_string(std::random_device{}()));
    }
    std::filesystem::path path;
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

inline Database migrated() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

inline es::net::Response reply(unsigned status, std::string body) {
    es::net::Response r{static_cast<bhttp::status>(status), 11};
    r.set(bhttp::field::content_type, "application/json");
    r.body() = std::move(body);
    r.prepare_payload();
    return r;
}

inline std::string tokens(const std::string& access) {
    return R"({"access_token":")" + access +
           R"(","expires_in":3600,"refresh_token":"odswiezenie","user_id":"48628349957132247"})";
}

// Atrapa GOG: odpowiedzi według adresu; `auth.gog.com/token` wydaje kolejne tokeny.
struct FakeGog {
    std::vector<es::net::PublicRequest> requests;
    std::map<std::string, std::vector<es::net::Response>> queued;  // adres → odpowiedzi jednorazowe
    std::map<std::string, std::string> pages;                      // adres → odpowiedź 200
    std::set<std::string> rejected_tokens;                         // token → 401
    int token_calls = 0;

    es::net::NetResult<es::net::Response> operator()(const es::net::PublicRequest& r) {
        requests.push_back(r);
        if (r.url == "https://auth.gog.com/token") {
            ++token_calls;
            return reply(200, tokens(token_calls == 1 ? kAccess1 : kAccess2));
        }
        if (r.method != bhttp::verb::get) {
            return reply(405, "{}");
        }
        const std::string bearer = bearer_of(r);
        if (bearer.empty() || rejected_tokens.contains(bearer)) {
            return reply(401, "{}");
        }
        if (auto it = queued.find(r.url); it != queued.end() && !it->second.empty()) {
            auto res = it->second.front();
            it->second.erase(it->second.begin());
            return res;
        }
        if (auto it = pages.find(r.url); it != pages.end()) {
            return reply(200, it->second);
        }
        return reply(404, "{}");
    }
    static std::string bearer_of(const es::net::PublicRequest& r) {
        for (const auto& [k, v] : r.headers) {
            if (k == "Authorization" && v.starts_with("Bearer ")) {
                return v.substr(7);
            }
        }
        return {};
    }
    std::size_t count(const std::string& url) const {
        std::size_t n = 0;
        for (const auto& r : requests) {
            n += r.url == url ? 1 : 0;
        }
        return n;
    }
};

inline std::string product_url(const std::string& pid) {
    return "https://api.gog.com/products/" + pid + "?expand=expanded_dlcs";
}
inline std::string builds_url(const std::string& pid) {
    return "https://content-system.gog.com/products/" + pid + "/os/windows/builds?generation=2";
}
inline const std::string kOwnedUrl = "https://embed.gog.com/user/data/games";

}  // namespace es_gog_test
