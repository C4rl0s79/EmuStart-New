#include "es/srv/gog/gog_auth.hpp"

#include "es/crypto/ct.hpp"
#include "es/crypto/random.hpp"
#include "es/srv/app/db_lock.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <ranges>
#include <utility>

namespace es::srv::gog {
namespace {

namespace json = boost::json;
namespace bhttp = boost::beast::http;

constexpr std::string_view kTokenUrl = "https://auth.gog.com/token";
// Identyfikator programu GOG Galaxy (decyzja użytkownika 2026-12-07, ADR 0001): publiczny, ten sam w każdej
// instalacji Galaxy, w GogGui i w otwartych klientach GOG; nie jest sekretem użytkownika ani serwera.
// Użytkownik loguje się tylko w przeglądarce. Wyjątek gitleaks: .gitleaks.toml.
constexpr std::string_view kClientId = "46899977096215655";
constexpr std::string_view kClientSecret = "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9";
constexpr std::string_view kRedirectUri = "https://embed.gog.com/on_login_success?origin=client";
constexpr std::size_t kMaxTokenResponse = std::size_t{64} * 1024;
constexpr std::int64_t kMaxExpiresInS = 30LL * 24 * 60 * 60;

bool unreserved(char c) noexcept {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' ||
           c == '.' || c == '_' || c == '~';
}

// application/x-www-form-urlencoded i parametry adresu: wszystko poza znakami niezastrzeżonymi jako %XX.
std::string encode(std::string_view s) {
    constexpr std::string_view kHex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        if (unreserved(c)) {
            out += c;
        } else {
            const auto b = static_cast<unsigned char>(c);
            out += '%';
            out += kHex[b >> 4U];
            out += kHex[b & 0x0FU];
        }
    }
    return out;
}

int hex_value(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

std::optional<std::string> decode(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%') {
            if (i + 2 >= s.size()) {
                return std::nullopt;
            }
            const int hi = hex_value(s[i + 1]);
            const int lo = hex_value(s[i + 2]);
            if (hi < 0 || lo < 0) {
                return std::nullopt;
            }
            out += static_cast<char>((hi << 4) | lo);
            i += 2;
        } else {
            out += s[i] == '+' ? ' ' : s[i];
        }
    }
    return out;
}

// Parametr `code` z zapytania adresu końcowego (host i ścieżkę sprawdził już parser DTO). Fragment po `#`
// jest pomijany; powtórzony `code` → odrzucenie.
std::optional<std::string> code_from(std::string_view url) {
    std::string_view query = url.substr(url.find('?') + 1);
    query = query.substr(0, query.find('#'));
    std::optional<std::string> code;
    while (!query.empty()) {
        const std::size_t amp = query.find('&');
        const std::string_view pair = query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
        if (pair.starts_with("code=")) {
            if (code) {
                return std::nullopt;
            }
            code = decode(pair.substr(5));
            if (!code) {
                return std::nullopt;
            }
        }
    }
    return code;
}

bool valid_code(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 2048 && std::ranges::all_of(s, unreserved);
}

bool valid_token(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 4096 &&
           std::ranges::none_of(s, [](char c) { return static_cast<unsigned char>(c) <= 0x20 || c == 0x7F; });
}

bool valid_user_id(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 20 &&
           std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}

std::string_view str_of(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    const json::string* s = v == nullptr ? nullptr : v->if_string();
    return s == nullptr ? std::string_view{} : std::string_view(*s);
}

// Wpis sejfu `gog.tokens` (JSON); zepsuty wpis = brak tokenów.
std::string serialize(const auto& t) {
    return json::serialize(json::object{{"access_token", t.access.reveal()},
                                        {"refresh_token", t.refresh.reveal()},
                                        {"expires_at", t.expires_at},
                                        {"user_id", t.user_id}});
}

}  // namespace

GogAuth::GogAuth(infra::Database& db, infra::SecretStore& secrets, GogTransport transport,
                 std::function<std::int64_t()> now)
    : store_(db), audit_(db), secrets_(&secrets), transport_(std::move(transport)), now_(std::move(now)) {
    if (auto a = store_.account(); a && a->state == api::GogAccountState::auth_required) {
        auth_required_ = api::GogAuthRequiredEvent{a->updated_at, std::nullopt};
    }
}

GogResult<api::GogLoginStart> GogAuth::start() {
    auto id = crypto::random_token(16);  // 16 bajtów = 22 znaki base64url
    if (!id) {
        return std::unexpected(api::ErrorCode::internal);
    }
    const std::int64_t expires_at = now_() + kLoginTtlMs;
    {
        const std::lock_guard lock(mu_);
        pending_ = Pending{*id, expires_at};  // poprzedni `login_id` przestaje działać
    }
    std::string url = "https://auth.gog.com/auth?client_id=" + encode(kClientId) +
                      "&redirect_uri=" + encode(kRedirectUri) + "&response_type=code&layout=client2";
    return api::GogLoginStart{std::move(*id), std::move(url), expires_at};
}

GogAuth::Exchange GogAuth::exchange(const std::string& form, Tokens& out) {
    net::PublicRequest req;
    req.method = bhttp::verb::post;
    req.url = std::string(kTokenUrl);
    req.body = form;
    req.content_type = "application/x-www-form-urlencoded";
    req.headers.emplace_back("Accept", "application/json");
    const auto res = transport_(req);  // wywołujący zwolnił już `db_mutex`
    if (!res) {
        return Exchange::unavailable;
    }
    const unsigned status = res->result_int();
    if (status == 400 || status == 401) {
        return Exchange::rejected;  // invalid_grant i podobne: kod albo refresh token nieważny
    }
    if (status != 200 || res->body().size() > kMaxTokenResponse) {
        return Exchange::unavailable;
    }
    boost::system::error_code ec;
    const json::value v = json::parse(res->body(), ec);
    const json::object* o = ec ? nullptr : v.if_object();
    if (o == nullptr) {
        return Exchange::unavailable;
    }
    const std::string_view access = str_of(*o, "access_token");
    const std::string_view refresh = str_of(*o, "refresh_token");
    const std::string_view user = str_of(*o, "user_id");
    const json::value* exp = o->if_contains("expires_in");
    const std::int64_t* exp_s = exp == nullptr ? nullptr : exp->if_int64();
    if (!valid_token(access) || !valid_token(refresh) || !valid_user_id(user) || exp_s == nullptr ||
        *exp_s < 1 || *exp_s > kMaxExpiresInS) {
        return Exchange::unavailable;
    }
    out.access = infra::SecretValue(std::string(access));
    out.refresh = infra::SecretValue(std::string(refresh));
    out.user_id = std::string(user);
    out.expires_at = now_() + *exp_s * 1000;
    return Exchange::ok;
}

GogResult<void> GogAuth::save(const Tokens& t, api::GogAccountState state) {
    if (!secrets_->set(kTokensSecret, infra::SecretValue(serialize(t)))) {
        return std::unexpected(api::ErrorCode::internal);
    }
    const infra::GogAccount a{state, t.user_id, std::string(kTokensSecret), now_()};
    if (!store_.put(a)) {
        return std::unexpected(api::ErrorCode::internal);
    }
    return {};
}

void GogAuth::audit(std::string_view actor, std::string_view action) {
    // Błąd zapisu dziennika nie cofa połączenia ani odłączenia (stan jest już w bazie i sejfie).
    static_cast<void>(
        audit_.record(infra::AuditEntry{now_(), actor, action, std::nullopt, std::nullopt, ""}).has_value());
}

GogResult<void> GogAuth::finish(const api::GogLoginFinish& req, std::string_view actor) {
    {
        const std::lock_guard lock(mu_);
        if (!pending_ || pending_->expires_at <= now_() ||
            !crypto::ct_equal(pending_->login_id, req.login_id)) {
            return std::unexpected(api::ErrorCode::not_found);
        }
    }
    std::optional<std::string> code = req.code ? req.code : code_from(*req.redirect_url);
    if (code) {
        // Wklejony adres często kończy się spacją albo nową linią: białe znaki na brzegach nie są częścią
        // kodu.
        const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
        const auto b = std::ranges::find_if_not(*code, blank);
        const auto e = std::ranges::find_if_not(std::views::reverse(*code), blank).base();
        *code = b < e ? std::string(b, e) : std::string{};
    }
    if (!code || !valid_code(*code)) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    const std::string form = "client_id=" + encode(kClientId) + "&client_secret=" + encode(kClientSecret) +
                             "&grant_type=authorization_code&code=" + encode(*code) +
                             "&redirect_uri=" + encode(kRedirectUri);
    Tokens t;
    const Exchange r = app::DbLock::unlocked([&] { return exchange(form, t); });
    const std::lock_guard lock(mu_);
    if (r == Exchange::unavailable) {
        last_error_ = "GOG niedostępny albo odpowiedź niezrozumiała przy logowaniu";
        return std::unexpected(api::ErrorCode::upstream_unavailable);  // `login_id` zostaje: można ponowić
    }
    // Ten sam `login_id` mógł zostać zużyty albo zastąpiony w czasie żądania.
    if (!pending_ || !crypto::ct_equal(pending_->login_id, req.login_id)) {
        return std::unexpected(api::ErrorCode::not_found);
    }
    pending_.reset();
    if (r == Exchange::rejected) {
        last_error_ = "GOG odrzucił kod logowania";
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    if (auto s = save(t, api::GogAccountState::connected); !s) {
        return s;
    }
    cache_ = std::move(t);
    ++generation_;
    auth_required_.reset();
    last_error_.reset();
    audit(actor, "gog.connect");
    return {};
}

GogResult<api::GogStatus> GogAuth::status() {
    const auto a = store_.account();
    const auto owned = store_.products_owned();
    const auto ingested = store_.products_ingested();
    if (!a || !owned || !ingested) {
        return std::unexpected(api::ErrorCode::internal);
    }
    api::GogStatus s;
    s.state = a->state;
    s.gog_user_id = a->gog_user_id;
    s.products_owned = static_cast<int>(*owned);
    s.products_ingested = static_cast<int>(*ingested);
    const auto refreshed = store_.last_library_refresh();
    const auto next = store_.next_check();
    if (!refreshed || !next) {
        return std::unexpected(api::ErrorCode::internal);
    }
    s.last_library_refresh_at = *refreshed;
    s.next_check_at = *next;
    const std::lock_guard lock(mu_);
    s.last_error = last_error_;
    return s;
}

GogResult<void> GogAuth::disconnect(std::string_view actor) {
    if (secrets_->contains(kTokensSecret) && !secrets_->erase(kTokensSecret)) {
        return std::unexpected(api::ErrorCode::internal);
    }
    if (!store_.put(
            infra::GogAccount{api::GogAccountState::disconnected, std::nullopt, std::nullopt, now_()})) {
        return std::unexpected(api::ErrorCode::internal);
    }
    {
        const std::lock_guard lock(mu_);
        ++generation_;
        pending_.reset();
        cache_.reset();
        auth_required_.reset();
        last_error_.reset();
    }
    audit(actor, "gog.disconnect");
    return {};
}

// Tokeny zostają w sejfie (nadpisze je następne logowanie, usunie odłączenie).
GogResult<void> GogAuth::require_auth(std::string detail) {
    auto a = store_.account();
    if (!a) {
        return std::unexpected(api::ErrorCode::internal);
    }
    a->state = api::GogAccountState::auth_required;
    a->updated_at = now_();
    if (!store_.put(*a)) {
        return std::unexpected(api::ErrorCode::internal);
    }
    const std::lock_guard lock(mu_);
    cache_.reset();
    if (!auth_required_) {
        auth_required_ = api::GogAuthRequiredEvent{now_(), detail};
    }
    last_error_ = std::move(detail);
    return std::unexpected(api::ErrorCode::gog_auth_required);
}

GogResult<infra::SecretValue> GogAuth::access_token() {
    {
        const std::lock_guard lock(mu_);
        if (auth_required_) {
            return std::unexpected(api::ErrorCode::gog_auth_required);
        }
    }
    const auto account = store_.account();
    if (!account) {
        return std::unexpected(api::ErrorCode::internal);
    }
    if (account->state == api::GogAccountState::disconnected) {
        return std::unexpected(api::ErrorCode::gog_auth_required);
    }
    {
        const std::lock_guard lock(mu_);
        if (!cache_) {
            const auto stored = secrets_->get(kTokensSecret);
            boost::system::error_code ec;
            const json::value v = stored ? json::parse(stored->reveal(), ec) : json::value{};
            const json::object* o = stored && !ec ? v.if_object() : nullptr;
            const json::value* exp = o == nullptr ? nullptr : o->if_contains("expires_at");
            if (o != nullptr && exp != nullptr && exp->is_int64() &&
                valid_token(str_of(*o, "access_token")) && valid_token(str_of(*o, "refresh_token"))) {
                cache_ = Tokens{infra::SecretValue(std::string(str_of(*o, "access_token"))),
                                infra::SecretValue(std::string(str_of(*o, "refresh_token"))), exp->as_int64(),
                                std::string(str_of(*o, "user_id"))};
            }
        }
        if (cache_ && cache_->expires_at - now_() > kRefreshMarginMs) {
            return cache_->access;
        }
    }
    bool have_tokens = false;
    {
        const std::lock_guard lock(mu_);
        have_tokens = cache_.has_value();
    }
    if (!have_tokens) {
        return std::unexpected(require_auth("brak tokenów GOG w sejfie").error());
    }
    // Jedno odświeżenie naraz; kolejne wołanie po odblokowaniu bierze już nowy token z pamięci.
    std::optional<Tokens> fresh;
    Exchange r = Exchange::ok;
    std::uint64_t gen = 0;
    {
        const std::lock_guard lock(mu_);
        gen = generation_;
    }
    bool concurrent_change = false;
    app::DbLock::unlocked([&] {
        const std::lock_guard one(refresh_mu_);
        std::string refresh;
        {
            const std::lock_guard lock(mu_);
            if (generation_ != gen) {
                concurrent_change = true;
                return;
            }
            if (!cache_) {
                r = Exchange::rejected;
                return;
            }
            if (cache_->expires_at - now_() > kRefreshMarginMs) {
                return;  // odświeżył inny wątek
            }
            refresh = std::string(cache_->refresh.reveal());
        }
        const std::string form = "client_id=" + encode(kClientId) +
                                 "&client_secret=" + encode(kClientSecret) +
                                 "&grant_type=refresh_token&refresh_token=" + encode(refresh);
        Tokens t;
        r = exchange(form, t);
        if (r == Exchange::ok) {
            const std::lock_guard lock(mu_);
            if (generation_ != gen) {
                concurrent_change = true;
                return;
            }
            cache_ = t;
            fresh = std::move(t);
        }
    });
    bool stale = concurrent_change;
    if (!stale) {
        const std::lock_guard lock(mu_);
        stale = generation_ != gen;
    }
    if (stale) {
        return std::unexpected(api::ErrorCode::gog_auth_required);
    }
    if (r == Exchange::rejected) {
        return std::unexpected(require_auth("refresh token rejected").error());
    }
    if (r == Exchange::unavailable) {
        const std::lock_guard lock(mu_);
        last_error_ = "GOG niedostępny przy odświeżaniu tokenu";
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    if (fresh) {
        if (auto s = save(*fresh, api::GogAccountState::connected); !s) {
            return std::unexpected(s.error());
        }
    }
    const std::lock_guard lock(mu_);
    if (!cache_) {
        return std::unexpected(api::ErrorCode::gog_auth_required);
    }
    return cache_->access;
}

void GogAuth::expire(const infra::SecretValue& used) {
    const std::lock_guard lock(mu_);
    if (cache_ && crypto::ct_equal(cache_->access.reveal(), used.reveal())) {
        cache_->expires_at = 0;
    }
}

std::optional<api::GogAuthRequiredEvent> GogAuth::auth_required() const {
    const std::lock_guard lock(mu_);
    return auth_required_;
}

}  // namespace es::srv::gog
