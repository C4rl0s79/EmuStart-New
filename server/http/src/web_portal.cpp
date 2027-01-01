#include "es/srv/http/web_portal.hpp"

#include "portal_assets.hpp"

#include "es/common/path.hpp"
#include "es/common/url.hpp"
#include "es/crypto/base64.hpp"
#include "es/crypto/ct.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/crypto/random.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/infra/client_release.hpp"

#include <boost/json.hpp>
#include <qrcodegen.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace es::srv::http {

namespace json = boost::json;
using api::ErrorCode;
using app::UnixMs;

namespace {

constexpr std::string_view kAuthUrl = "https://accounts.google.com/o/oauth2/v2/auth";
constexpr std::string_view kTokenUrl = "https://oauth2.googleapis.com/token";
// `__Host-`: przeglądarka przyjmie ciasteczko tylko z Secure, Path=/ i bez Domain.
constexpr std::string_view kSessionCookie = "__Host-es_portal";
constexpr std::string_view kFlowCookie = "__Host-es_oauth";
constexpr UnixMs kFlowTtl = 10LL * 60 * 1000;
constexpr UnixMs kSessionTtl = 12LL * 60 * 60 * 1000;
constexpr UnixMs kFreshTtl = 10LL * 60 * 1000;
constexpr UnixMs kCodeTtl = 10LL * 60 * 1000;
constexpr UnixMs kInviteTtl = 30LL * 24 * 60 * 60 * 1000;
constexpr std::size_t kMaxSessions = 500;
constexpr std::ptrdiff_t kMaxSessionsPerGuest = 5;  // jedno konto Google nie zajmie miejsca wszystkim
constexpr int kMaxGoogleCalls = 2;  // mniej niż wątków nasłuchu: powolne Google nie zatrzyma serwera

std::string random_token() {
    auto t = crypto::random_token(32);
    if (!t) {
        throw std::runtime_error("CSPRNG niedostępny");
    }
    return *t;
}

std::string sha_hex(std::string_view s) {
    return crypto::to_hex(crypto::sha256(s));
}

Response with_headers(bhttp::status status, std::string_view type, std::string body) {
    Response res{status, 11};
    res.set(bhttp::field::content_type, type);
    res.set(bhttp::field::cache_control, "no-store");
    res.set("X-Content-Type-Options", "nosniff");
    res.set("X-Frame-Options", "DENY");
    res.set("Referrer-Policy", "no-referrer");
    res.set("Strict-Transport-Security", "max-age=31536000");
    res.set("Cross-Origin-Opener-Policy", "same-origin");
    res.set(
        "Content-Security-Policy",
        "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' data:; connect-src 'self'; "
        "form-action 'self'; base-uri 'none'; frame-ancestors 'none'");
    res.body() = std::move(body);
    return res;
}

Response reply(const json::object& o, bhttp::status status = bhttp::status::ok) {
    return with_headers(status, "application/json; charset=utf-8", json::serialize(o));
}

Response refuse(bhttp::status status, std::string_view reason) {
    return reply({{"ok", false}, {"reason", reason}}, status);
}

Response need_login() {
    return reply({{"ok", false}, {"login", true}, {"reason", "Zaloguj się ponownie."}},
                 bhttp::status::unauthorized);
}

Response server_error() {
    return refuse(bhttp::status::internal_server_error, "Błąd serwera. Spróbuj ponownie.");
}

Response redirect(std::string_view to) {
    Response res = with_headers(bhttp::status::found, "text/plain", {});
    res.set(bhttp::field::location, to);
    return res;
}

void set_cookie(Response& res, std::string_view name, std::string_view value, UnixMs ttl_ms) {
    res.insert(bhttp::field::set_cookie, std::string(name) + "=" + std::string(value) +
                                             "; Max-Age=" + std::to_string(ttl_ms / 1000) +
                                             "; Path=/; HttpOnly; Secure; SameSite=Lax");
}

std::string cookie(const Request& req, std::string_view name) {
    std::string_view all = req[bhttp::field::cookie];
    while (!all.empty()) {
        const std::size_t semi = all.find(';');
        std::string_view one = all.substr(0, semi);
        all = semi == std::string_view::npos ? std::string_view{} : all.substr(semi + 1);
        while (one.starts_with(' ')) {
            one.remove_prefix(1);
        }
        if (one.size() > name.size() && one.starts_with(name) && one[name.size()] == '=') {
            return std::string(one.substr(name.size() + 1));
        }
    }
    return {};
}

std::string text(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    return v != nullptr && v->is_string() ? std::string(v->get_string()) : std::string{};
}

std::optional<json::object> object_of(std::string_view body) {
    boost::system::error_code ec;
    json::value v = json::parse(body, ec);
    return ec || !v.is_object() ? std::nullopt : std::optional(std::move(v.get_object()));
}

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return out;
}

bool valid_email(std::string_view s) {
    const std::size_t at = s.find('@');
    if (at == 0 || at == std::string_view::npos || at > 64 || s.size() > 254) {
        return false;
    }
    const std::string_view domain = s.substr(at + 1);
    return domain.find('.') != std::string_view::npos && !domain.starts_with('.') && !domain.ends_with('.') &&
           domain.find('@') == std::string_view::npos && std::ranges::none_of(s, [](char c) {
               return static_cast<unsigned char>(c) <= 0x20 || c == 0x7F || c == '<' || c == '>' ||
                      c == '"' || c == '\'';
           });
}

}  // namespace

std::expected<GoogleIdentity, std::string> google_identity(std::string_view id_token,
                                                           std::string_view client_id, std::string_view nonce,
                                                           UnixMs now) {
    const std::size_t a = id_token.find('.');
    const std::size_t b = a == std::string_view::npos ? a : id_token.find('.', a + 1);
    if (b == std::string_view::npos || id_token.find('.', b + 1) != std::string_view::npos) {
        return std::unexpected("brak tokenu tożsamości");
    }
    const auto payload = crypto::base64url_decode(id_token.substr(a + 1, b - a - 1));
    const auto claims = payload ? object_of(*payload) : std::nullopt;
    if (!claims) {
        return std::unexpected("nieczytelny token tożsamości");
    }
    const std::string iss = text(*claims, "iss");
    if (iss != "https://accounts.google.com" && iss != "accounts.google.com") {
        return std::unexpected("zły wydawca tokenu");
    }
    if (client_id.empty() || text(*claims, "aud") != client_id) {
        return std::unexpected("token dla innej aplikacji");
    }
    const json::value* exp = claims->if_contains("exp");
    if (exp == nullptr || !exp->is_int64() || exp->get_int64() <= now / 1000) {
        return std::unexpected("token wygasł");
    }
    if (nonce.empty() || !crypto::ct_equal(text(*claims, "nonce"), nonce)) {
        return std::unexpected("zły nonce");
    }
    const json::value* verified = claims->if_contains("email_verified");
    if (verified == nullptr || !verified->is_bool() || !verified->get_bool()) {
        return std::unexpected("niepotwierdzony e-mail");
    }
    GoogleIdentity who{text(*claims, "sub"), lower_ascii(text(*claims, "email"))};
    if (who.sub.empty() || who.sub.size() > 255 || !valid_email(who.email)) {
        return std::unexpected("brak identyfikatora albo e-maila");
    }
    return who;
}

std::string qr_svg(const std::string& content) {
    try {
        const auto qr = qrcodegen::QrCode::encodeText(content.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
        const std::string side = std::to_string(qr.getSize() + 8);  // margines 4 modułów (norma QR)
        std::string path;
        for (int y = 0; y < qr.getSize(); ++y) {
            for (int x = 0; x < qr.getSize(); ++x) {
                if (qr.getModule(x, y)) {
                    path += "M" + std::to_string(x + 4) + "," + std::to_string(y + 4) + "h1v1h-1z";
                }
            }
        }
        return "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + side + " " + side +
               "\" shape-rendering=\"crispEdges\" role=\"img\" aria-label=\"Kod QR\"><path fill=\"#fff\" "
               "d=\"M0,0h" +
               side + "v" + side + "h-" + side + "z\"/><path d=\"" + path + "\"/></svg>";
    } catch (const qrcodegen::data_too_long&) {
        return {};
    }
}

WebPortal::WebPortal(app::AuthService& auth, infra::AccountStore& accounts, infra::SecretStore& secrets,
                     Transport google, std::function<UnixMs()> now)
    : auth_(&auth),
      accounts_(&accounts),
      secrets_(&secrets),
      web_(accounts.db()),
      audit_(accounts.db()),
      google_(std::move(google)),
      now_(std::move(now)) {}

bool WebPortal::handles(const bhttp::request_header<>& req, const Context& ctx) const {
    return !config_.host.empty() && ctx.zone == api::NetworkZone::public_ &&
           host_without_port(req[bhttp::field::host]) == config_.host &&
           !std::string_view(req.target()).starts_with(api::kApiPrefix);
}

bool WebPortal::google_ready() const {
    return !config_.host.empty() && secrets_->contains(api::to_string(api::SecretName::google_client_id)) &&
           secrets_->contains(api::to_string(api::SecretName::google_client_secret));
}

std::string WebPortal::redirect_uri() const {
    return config_.host.empty() ? std::string{} : "https://" + config_.host + "/auth/google/callback";
}

bool WebPortal::audit(std::string_view action, std::optional<app::Id> user_id, std::string_view actor) {
    return audit_.record({now_(), actor, action, user_id, std::nullopt, {}}).has_value();
}

void WebPortal::purge() {
    const UnixMs now = now_();
    std::erase_if(sessions_, [now](const auto& s) { return s.second.expires <= now; });
}

bool WebPortal::end_session(const SessionMap::iterator& it) {
    const app::Id code = it->second.last_code;
    sessions_.erase(it);
    return code == 0 || accounts_->revoke_enroll_code(code).has_value();
}

WebPortal::SessionMap::iterator WebPortal::session_of(const Request& req) {
    const std::string token = cookie(req, kSessionCookie);
    auto it = token.empty() ? sessions_.end() : sessions_.find(sha_hex(token));
    if (it == sessions_.end()) {
        return it;
    }
    bool valid = it->second.expires > now_();
    if (valid && it->second.user_id != 0) {
        const auto link = web_.find_link(it->second.who.sub);
        const auto user = accounts_->find_user(it->second.user_id);
        valid =
            link && *link && (*link)->user_id == it->second.user_id && user && *user && !(*user)->disabled();
    }
    if (!valid) {
        sessions_.erase(it);
        return sessions_.end();
    }
    return it;
}

app::AuthResult<api::WebAdminState> WebPortal::admin_state() {
    const auto invites = web_.invites();
    const auto links = web_.links();
    if (!invites || !links) {
        return std::unexpected(ErrorCode::internal);
    }
    const auto login_of = [this](app::Id id) {
        const auto user = accounts_->find_user(id);
        return user && *user ? std::optional((*user)->login) : std::nullopt;
    };
    api::WebAdminState out{google_ready(), redirect_uri(), {}, {}};
    for (const auto& i : *invites) {
        out.invites.push_back({i.id, i.email, i.user_id ? login_of(*i.user_id) : std::nullopt, i.expires_at});
    }
    for (const auto& l : *links) {
        if (auto login = login_of(l.user_id)) {
            out.links.push_back({l.user_id, *login, l.email});
        }
    }
    return out;
}

app::AuthResult<api::WebInviteCreated> WebPortal::invite(const api::WebInviteCreate& invite,
                                                         std::string_view actor) {
    const std::string address = lower_ascii(invite.email);
    if (!valid_email(address)) {
        return std::unexpected(ErrorCode::validation_failed);
    }
    const auto rows = web_.invites();
    if (!rows) {
        return std::unexpected(ErrorCode::internal);
    }
    if (config_.host.empty() || rows->size() >= api::kMaxWebRows) {
        return std::unexpected(ErrorCode::conflict);
    }
    std::optional<app::Id> user_id;
    if (invite.login) {
        const auto user = accounts_->find_user_by_login(*invite.login);
        if (!user) {
            return std::unexpected(ErrorCode::internal);
        }
        if (!*user) {
            return std::unexpected(ErrorCode::not_found);
        }
        user_id = (*user)->first.id;
    }
    const std::string token = random_token();
    const UnixMs now = now_();
    if (!web_.put_invite({0, address, user_id, crypto::sha256(token), now, now + kInviteTtl}) ||
        !audit("web.invite", user_id, actor)) {
        return std::unexpected(ErrorCode::internal);
    }
    return api::WebInviteCreated{"https://" + config_.host + "/?zaproszenie=" + token};
}

app::AuthResult<void> WebPortal::delete_invite(app::Id id, std::string_view actor) {
    const auto done = web_.delete_invite(id);
    if (!done || (*done && !audit("web.invite_delete", std::nullopt, actor))) {
        return std::unexpected(ErrorCode::internal);
    }
    return *done ? app::AuthResult<void>{} : std::unexpected(ErrorCode::not_found);
}

app::AuthResult<void> WebPortal::unlink(app::Id user_id, std::string_view actor) {
    const auto done = web_.unlink(user_id);
    if (!done || (*done && !audit("web.unlink", user_id, actor))) {
        return std::unexpected(ErrorCode::internal);
    }
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        const auto current = it++;
        if (current->second.user_id == user_id && !end_session(current)) {
            return std::unexpected(ErrorCode::internal);
        }
    }
    return *done ? app::AuthResult<void>{} : std::unexpected(ErrorCode::not_found);
}

Response WebPortal::handle(const Request& req, const Context& ctx, std::optional<FileSlice>* stream) {
    const std::string_view target = req.target();
    const std::size_t question = target.find('?');
    const std::string_view path = target.substr(0, question);
    const std::string_view query =
        question == std::string_view::npos ? std::string_view{} : target.substr(question + 1);
    const app::Peer peer{ctx.zone, ctx.peer_addr};
    purge();
    if (req.method() == bhttp::verb::post) {
        return post(req, path, peer);
    }
    if (req.method() != bhttp::verb::get) {
        return refuse(bhttp::status::method_not_allowed, "Nieobsługiwana metoda.");
    }
    if (path == "/auth/google") {
        return start_google(req, query);
    }
    if (path == "/auth/google/callback") {
        return google_callback(req, query, peer);
    }
    if (path == "/web/me") {
        return me(req, query);
    }
    if (path == "/dl/emustart-windows") {
        return download(req, stream, "windows");
    }
    if (path == "/dl/emustart-android") {
        return download(req, stream, "android");
    }
    for (const PortalAsset& a : portal_assets()) {
        if (path == a.path) {
            return with_headers(bhttp::status::ok, a.type, std::string(a.data));
        }
    }
    return refuse(bhttp::status::not_found, "Nie ma takiej strony.");
}

Response WebPortal::start_google(const Request& req, std::string_view query) {
    const auto client = secrets_->get(api::to_string(api::SecretName::google_client_id));
    if (!google_ready() || !client) {
        return redirect("/?blad=konfiguracja");
    }
    const std::string expected_origin = "https://" + config_.host;
    if (const auto origin = req[bhttp::field::origin]; !origin.empty() && origin != expected_origin) {
        return redirect("/?blad=sesja");
    }
    if (const auto referer = req[bhttp::field::referer];
        !referer.empty() && referer != expected_origin && !referer.starts_with(expected_origin + "/")) {
        return redirect("/?blad=sesja");
    }
    // Logowanie w toku pamięta przeglądarka, nie serwer: nie ma tabeli, którą ktoś obcy mógłby zapchać.
    const std::string state = random_token();
    const std::string verifier = random_token();
    const std::string nonce = random_token();
    std::string invite = common::query_param(query, "zaproszenie").value_or("");
    if (!invite.empty()) {
        if (invite.size() > 100 || !std::ranges::all_of(invite, [](unsigned char ch) {
                return std::isalnum(ch) != 0 || ch == '-' || ch == '_';
            })) {
            return redirect("/?blad=brak-zaproszenia");
        }
        const auto found = web_.find_invite(crypto::sha256(invite), now_());
        if (!found) {
            return server_error();
        }
        if (!*found) {
            return redirect("/?blad=brak-zaproszenia");
        }
    }
    const std::string challenge = crypto::base64url_encode(crypto::sha256(verifier));
    std::string url(kAuthUrl);
    url += "?response_type=code&scope=openid%20email&prompt=select_account&code_challenge_method=S256";
    url += "&client_id=" + common::url_encode(client->reveal());
    url += "&redirect_uri=" + common::url_encode(redirect_uri());
    url += "&state=" + state + "&nonce=" + nonce + "&code_challenge=" + challenge;
    Response res = redirect(url);
    set_cookie(res, kFlowCookie, state + "." + verifier + "." + nonce + "." + invite, kFlowTtl);
    return res;
}

Response WebPortal::google_callback(const Request& req, std::string_view query, const app::Peer& peer) {
    const auto finish = [](std::string_view to) {
        Response res = redirect(to);
        set_cookie(res, kFlowCookie, "", 0);
        return res;
    };
    const auto blocked = auth_->is_blocked(peer);
    if (!blocked || *blocked) {
        return finish("/?blad=zajety");
    }
    const auto fail = [&](std::string_view to) {
        return auth_->note_failure(peer) ? finish(to) : server_error();
    };
    const std::string state = common::query_param(query, "state").value_or("");
    std::array<std::string, 4> flow;  // state, verifier, nonce, zaproszenie
    std::istringstream saved(cookie(req, kFlowCookie));
    for (std::string& part : flow) {
        std::getline(saved, part, '.');
    }
    // Bez liczenia prób: takie żądanie może wywołać obca strona w przeglądarce domownika i zablokować jego
    // adres.
    if (state.empty() || flow[1].empty() || flow[2].empty() || !crypto::ct_equal(flow[0], state)) {
        return finish("/?blad=sesja");
    }
    const auto code = common::query_param(query, "code");
    if (!code || code->empty() || code->size() > 2048) {
        return finish("/?blad=anulowane");
    }
    const auto client = secrets_->get(api::to_string(api::SecretName::google_client_id));
    const auto secret = secrets_->get(api::to_string(api::SecretName::google_client_secret));
    if (!client || !secret) {
        return finish("/?blad=konfiguracja");
    }
    net::PublicRequest ask;
    ask.method = bhttp::verb::post;
    ask.url = kTokenUrl;
    ask.content_type = "application/x-www-form-urlencoded";
    ask.body = "grant_type=authorization_code&code=" + common::url_encode(*code) +
               "&client_id=" + common::url_encode(client->reveal()) +
               "&client_secret=" + common::url_encode(secret->reveal()) +
               "&redirect_uri=" + common::url_encode(redirect_uri()) +
               "&code_verifier=" + common::url_encode(flow[1]);
    if (asking_google_ >= kMaxGoogleCalls) {
        return finish("/?blad=zajety");
    }
    struct Slot {
        explicit Slot(int& n) : count(&n) { ++*count; }
        Slot(const Slot&) = delete;
        Slot& operator=(const Slot&) = delete;
        Slot(Slot&&) = delete;
        Slot& operator=(Slot&&) = delete;
        ~Slot() { --*count; }
        int* count;
    };
    const auto answer = [&] {
        const Slot slot(asking_google_);  // zmieniany tylko pod blokadą bazy
        return app::DbLock::unlocked([&] { return google_(ask); });
    }();
    const auto tokens =
        answer && answer->result() == bhttp::status::ok ? object_of(answer->body()) : std::nullopt;
    if (!tokens) {
        return fail("/?blad=google");
    }
    const auto who = google_identity(text(*tokens, "id_token"), client->reveal(), flow[2], now_());
    if (!who) {
        return fail("/?blad=google");
    }

    const UnixMs now = now_();
    Session session{*who, 0, now + kSessionTtl, now + kFreshTtl, 0};
    const auto link = web_.find_link(who->sub);
    if (!link) {
        return server_error();
    }
    if (*link) {
        session.user_id = (*link)->user_id;
    } else {
        if (flow[3].empty()) {
            return fail("/?blad=brak-zaproszenia");
        }
        const auto invited = web_.find_invite(crypto::sha256(flow[3]), now);
        if (!invited) {
            return server_error();
        }
        if (!*invited) {
            return fail("/?blad=brak-zaproszenia");
        }
        if ((*invited)->email != who->email) {
            return fail("/?blad=inny-adres");
        }
        if ((*invited)->user_id) {
            const auto used = web_.delete_invite((*invited)->id);
            if (!used || !*used || !web_.link(*(*invited)->user_id, who->sub, who->email, now) ||
                !audit("web.link", (*invited)->user_id)) {
                return server_error();
            }
            session.user_id = *(*invited)->user_id;
        }
    }
    if (session.user_id != 0) {
        const auto user = accounts_->find_user(session.user_id);
        if (!user || !*user || (*user)->disabled()) {
            return fail("/?blad=brak-zaproszenia");
        }
        if (!audit("web.login", session.user_id)) {
            return server_error();
        }
    }
    const auto same_guest = [&](const auto& s) { return s.second.who.sub == who->sub; };
    if (std::ranges::count_if(sessions_, same_guest) >= kMaxSessionsPerGuest) {
        auto oldest = sessions_.end();
        for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
            if (same_guest(*it) &&
                (oldest == sessions_.end() || it->second.expires < oldest->second.expires)) {
                oldest = it;
            }
        }
        if (!end_session(oldest)) {
            return server_error();
        }
    }
    if (sessions_.size() >= kMaxSessions) {
        return finish("/?blad=zajety");
    }
    const std::string token = random_token();
    sessions_.emplace(sha_hex(token), std::move(session));
    Response res = finish("/");
    set_cookie(res, kSessionCookie, token, kSessionTtl);
    return res;
}

Response WebPortal::post(const Request& req, std::string_view path, const app::Peer& peer) {
    // Tylko skrypt tej strony: własny nagłówek i dokładny `Origin` (CSRF).
    if (req["X-EmuStart-Web"] != "1" || req[bhttp::field::origin] != "https://" + config_.host ||
        !std::string_view(req[bhttp::field::content_type]).starts_with("application/json")) {
        return refuse(bhttp::status::forbidden, "Żądanie spoza strony serwera.");
    }
    const auto blocked = auth_->is_blocked(peer);
    if (!blocked || *blocked) {
        return refuse(bhttp::status::too_many_requests, "Za dużo prób. Spróbuj później.");
    }
    const auto it = session_of(req);
    if (path == "/web/logout") {
        if (it != sessions_.end() && !end_session(it)) {
            return server_error();
        }
        Response res = reply({{"ok", true}});
        set_cookie(res, kSessionCookie, "", 0);
        return res;
    }
    if (it == sessions_.end()) {
        return need_login();
    }
    if (path == "/web/account" && it->second.user_id == 0) {
        return create_account(it->first, req);
    }
    if (it->second.user_id == 0) {
        return refuse(bhttp::status::forbidden, "Najpierw załóż konto.");
    }
    if (path == "/web/code") {
        return new_code(it->second);
    }
    if (path == "/web/password") {
        return change_password(it->second, req);
    }
    return refuse(bhttp::status::not_found, "Nie ma takiej strony.");
}

Response WebPortal::create_account(const std::string& session_key, const Request& req) {
    std::string key = session_key;  // NOLINT(performance-unnecessary-copy-initialization) Argon2 zwalnia
                                    // blokadę: iterator sesji może przestać być ważny
    const GoogleIdentity who = sessions_.at(key).who;
    const auto invited = web_.find_invite(who.email, now_());
    if (!invited) {
        return server_error();
    }
    if (!*invited || (*invited)->user_id) {  // wskazuje już istniejące konto: połączy je ponowne logowanie
        return refuse(bhttp::status::forbidden,
                      "Zaproszenie wygasło albo się zmieniło. Zaloguj się ponownie.");
    }
    const auto body = object_of(req.body());
    if (!body) {
        return refuse(bhttp::status::bad_request, "Niepoprawne dane.");
    }
    const auto id = auth_->create_user(text(*body, "login"), text(*body, "password"), api::UserRole::user);
    if (!id) {
        return id.error() == ErrorCode::conflict
                   ? refuse(bhttp::status::conflict, "Ta nazwa jest już zajęta.")
               : id.error() == ErrorCode::validation_failed
                   ? refuse(bhttp::status::unprocessable_entity,
                            "Sprawdź nazwę (3–32 znaki: a-z, 0-9, . _ -) i hasło (co najmniej 12 znaków).")
                   : server_error();
    }
    // Zaproszenie zużywa się raz: przy dwóch równoczesnych próbach druga traci świeżo założone konto.
    // Argon2 zwalnia blokadę, więc administrator mógł w tym czasie zmienić zaproszenie.
    const auto still = web_.find_invite(who.email, now_());
    const bool same = still && *still && (*still)->id == (*invited)->id && !(*still)->user_id;
    const auto used = same ? web_.delete_invite((*invited)->id) : infra::DbResult<bool>(false);
    if (!still || !used || !*used || !web_.link(*id, who.sub, who.email, now_()) ||
        !audit("web.account", *id)) {
        const auto removed = accounts_->delete_user(*id);
        return removed && still && used && !*used
                   ? refuse(bhttp::status::forbidden,
                            "Zaproszenie zostało wykorzystane albo zmienione. Zaloguj się ponownie.")
                   : server_error();
    }
    if (const auto it = sessions_.find(key); it != sessions_.end()) {
        it->second.user_id = *id;
    }
    return reply({{"ok", true}});
}

Response WebPortal::change_password(const Session& session, const Request& req) {
    if (now_() >= session.fresh_until) {
        return refuse(bhttp::status::forbidden,
                      "Hasło można zmienić do 10 minut po logowaniu. Wyloguj się i zaloguj ponownie.");
    }
    const app::Id user_id = session.user_id;
    const auto body = object_of(req.body());
    const auto done = auth_->set_password(user_id, body ? text(*body, "password") : std::string{});
    if (!done) {
        return done.error() == ErrorCode::validation_failed
                   ? refuse(bhttp::status::unprocessable_entity, "Hasło musi mieć od 12 do 256 znaków.")
                   : server_error();
    }
    return audit("web.password", user_id) ? reply({{"ok", true}}) : server_error();
}

Response WebPortal::new_code(Session& session) {
    if (session.last_code != 0 && !accounts_->revoke_enroll_code(session.last_code)) {
        return server_error();
    }
    session.last_code = 0;
    const auto code = auth_->create_enroll_code(session.user_id, "web", kCodeTtl);
    if (!code || !audit("web.enroll_code", session.user_id)) {
        return server_error();
    }
    session.last_code = code->id;
    const std::string uri = config_.enroll_uri(code->code);
    return reply({{"ok", true},
                  {"uri", uri},
                  {"svg", qr_svg(uri)},
                  {"expires_in", (code->expires_at - now_()) / 1000}});
}

Response WebPortal::me(const Request& req, std::string_view query) {
    json::object o{{"ok", true}, {"google", google_ready()}};
    const auto it = session_of(req);
    if (it == sessions_.end()) {
        const std::string token = common::query_param(query, "zaproszenie").value_or("");
        const auto invited = web_.find_invite(crypto::sha256(token), now_());
        o["state"] = "out";
        o["invite"] = !token.empty() && invited && *invited;
        return reply(o);
    }
    o["email"] = it->second.who.email;
    if (it->second.user_id == 0) {
        o["state"] = "new";
        return reply(o);
    }
    const auto user = accounts_->find_user(it->second.user_id);
    if (!user || !*user) {
        return server_error();
    }
    const auto release = infra::find_client_release(config_.clients_dir, "windows");
    const auto android = infra::find_client_release(config_.clients_dir, "android");
    o["state"] = "in";
    o["account"] = (*user)->login;
    o["program"] = release ? release->size : std::uint64_t{0};
    o["android"] = android ? android->size : std::uint64_t{0};
    return reply(o);
}

Response WebPortal::download(const Request& req, std::optional<FileSlice>* stream,
                             std::string_view platform) {
    const auto it = session_of(req);
    if (it == sessions_.end() || it->second.user_id == 0) {
        return redirect("/");
    }
    const auto release = infra::find_client_release(config_.clients_dir, platform);
    FileSlice slice;
    if (release) {
        slice.file.in = std::make_unique<std::ifstream>(release->file, std::ios::binary);
        slice.length = release->size;
    }
    if (stream == nullptr || !release || !*slice.file.in) {
        return refuse(bhttp::status::not_found, "Serwer nie ma jeszcze tego programu.");
    }
    const std::string_view mime =
        platform == "android" ? "application/vnd.android.package-archive" : "application/octet-stream";
    Response res = with_headers(bhttp::status::ok, mime, {});
    res.set(bhttp::field::content_disposition,
            "attachment; filename=\"" + common::utf8_of(release->file.filename()) + "\"");
    *stream = std::move(slice);
    return res;
}

}  // namespace es::srv::http
