#include "es/cli/app/enrollment.hpp"

#include "es/api/dto.hpp"
#include "es/crypto/base64.hpp"
#include "es/crypto/ct.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/canonical.hpp"

#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <charconv>
#include <limits>
#include <thread>
#include <utility>

namespace es::cli::app {

namespace {

namespace bhttp = boost::beast::http;

constexpr auto kTokenLifetime = std::chrono::seconds(3600);  // `expires_in` z kontraktu `TokenResponse`
constexpr auto kRenewBefore = std::chrono::seconds(60);
constexpr int kMaxPolls = 1000;  // zgłoszenie żyje 10 min, odpytanie co ≥ 5 s

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

std::unexpected<ClientError> from_net(const net::NetError& e) {
    return fail(e.code == net::NetErrc::pin_mismatch ? ClientErrc::pin_mismatch : ClientErrc::network,
                e.message);
}

// Błąd HTTP (problem+json) na kod klienta.
std::unexpected<ClientError> from_status(const net::Response& res) {
    const unsigned s = res.result_int();
    const ClientErrc code = s == 401 || s == 404 ? ClientErrc::rejected
                            : s == 403           ? ClientErrc::forbidden
                            : s == 429           ? ClientErrc::rate_limited
                                                 : ClientErrc::protocol;
    return fail(code, "serwer odpowiedział " + std::to_string(s));
}

net::HttpsClient client_for(const std::vector<infra::ServerEndpoint>& endpoints, const std::string& pin,
                            const std::string& host, const net::HttpsOptions& options) {
    std::vector<net::Endpoint> eps;
    eps.reserve(endpoints.size());
    for (const auto& e : endpoints) {
        eps.push_back({e.host, e.port, e.ca});
    }
    return net::HttpsClient(std::move(eps), pin, host, options);
}

net::Request post(std::string target, std::string body) {
    return net::Request{bhttp::verb::post, std::move(target), std::move(body), std::nullopt};
}

infra::DeviceIdentity identity_of(const EnrollTarget& t, const api::EnrollResponse& r) {
    return infra::DeviceIdentity{
        r.server_id, r.device_id.value_or(0), r.device_token.value_or(""), t.spki_sha256, t.host,
        t.endpoints};
}

std::optional<std::uint16_t> parse_port(std::string_view s) {
    std::uint16_t p = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), p);  // NOLINT
    return ec == std::errc{} && ptr == s.data() + s.size() && p != 0 ? std::optional(p)
                                                                     : std::nullopt;  // NOLINT
}

}  // namespace

std::optional<EnrollTarget> parse_enroll_uri(std::string_view uri) {
    constexpr std::string_view kPrefix = "esn-enroll:?";
    if (!uri.starts_with(kPrefix) || uri.size() > 1024) {
        return std::nullopt;
    }
    EnrollTarget t;
    std::optional<std::uint16_t> port;
    std::vector<infra::ServerEndpoint> others;
    std::optional<infra::ServerEndpoint> tunnel;
    std::string_view rest = uri.substr(kPrefix.size());
    while (!rest.empty()) {
        const std::size_t amp = rest.find('&');
        const std::string_view pair = rest.substr(0, amp);
        rest = amp == std::string_view::npos ? std::string_view{} : rest.substr(amp + 1);
        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos) {
            return std::nullopt;
        }
        const std::string_view key = pair.substr(0, eq);
        const std::string_view value = pair.substr(eq + 1);
        if (key == "host" && !value.empty() && value.size() <= 253) {
            t.host = std::string(value);
        } else if (key == "port") {
            port = parse_port(value);
            if (!port) {
                return std::nullopt;
            }
        } else if (key == "alt" && others.size() < 8) {  // `adres:port`, IPv6 w nawiasach
            const std::size_t colon = value.rfind(':');
            const auto p =
                colon == std::string_view::npos ? std::nullopt : parse_port(value.substr(colon + 1));
            std::string_view host = value.substr(0, colon);
            if (host.starts_with('[') && host.ends_with(']')) {
                host = host.substr(1, host.size() - 2);
            }
            if (!p || host.empty() || host.size() > 253) {
                return std::nullopt;
            }
            others.push_back({std::string(host), *p});
        } else if (key == "web" && !tunnel && !value.empty() && value.size() <= 253) {
            tunnel = infra::ServerEndpoint{std::string(value), 443, true};
        } else if (key == "code" && !value.empty() && value.size() <= 32) {
            t.code = std::string(value);
        } else if (key == "vk" && value.size() == 43) {
            const auto raw = crypto::base64url_decode(value);
            crypto::SecretKey vk;
            if (!raw || raw->size() != vk.bytes.size()) {
                return std::nullopt;
            }
            std::ranges::copy(*raw, reinterpret_cast<char*>(vk.bytes.data()));  // NOLINT
            t.vault_key = vk;
        } else if (key == "fp" && crypto::sha256_from_hex(value)) {
            t.spki_sha256 = std::string(value);
        } else {
            return std::nullopt;
        }
    }
    if (t.host.empty() || !port || t.spki_sha256.empty()) {
        return std::nullopt;
    }
    t.endpoints = {{t.host, *port}};
    t.endpoints.insert(t.endpoints.end(), others.begin(), others.end());
    if (tunnel) {
        t.endpoints.push_back(std::move(*tunnel));  // na końcu: wolniejszy i przez pośrednika
    }
    return t;
}

ClientResult<infra::DeviceIdentity> enroll(const EnrollTarget& target, const Credentials& who,
                                           const EnrollOptions& options) {
    auto res = enroll_with_vault(target, who, options);
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    return std::move(res->identity);
}

ClientResult<EnrolledDevice> enroll_with_vault(const EnrollTarget& target, const Credentials& who,
                                               const EnrollOptions& options) {
    const auto cancelled = [&options] { return options.cancelled && options.cancelled(); };
    if (cancelled()) {  // rezygnacja, zanim cokolwiek trafiło na serwer
        return fail(ClientErrc::cancelled, "przerwano łączenie");
    }
    net::HttpsClient http = client_for(target.endpoints, target.spki_sha256, target.host, options.http);
    const auto res = http.send(
        post("/api/v1/devices/enroll",
             api::to_json(api::EnrollRequest{who.login, who.password, who.device_name, target.code})));
    if (!res) {
        return from_net(res.error());
    }
    if (res->result_int() != 200 && res->result_int() != 202) {
        return from_status(*res);
    }
    auto state = api::parse_enroll_response(res->body());
    if (!state) {
        return fail(ClientErrc::protocol, "niepoprawna odpowiedź rejestracji");
    }
    if (state->state == api::EnrollState::approved) {
        if (!state->device_token || !state->device_id) {
            return fail(ClientErrc::token_lost, "zatwierdzone bez tokenu urządzenia");
        }
        return EnrolledDevice{identity_of(target, *state), std::move(state->vault_transfer)};
    }
    if (state->state != api::EnrollState::pending || !state->enroll_id || !state->poll_secret) {
        return fail(ClientErrc::protocol, "nieoczekiwany stan rejestracji");
    }
    // Zgłoszenie bez kodu: odpytanie co `poll_interval_s`, aż administrator zdecyduje albo zgłoszenie
    // wygaśnie.
    const api::EnrollPollRequest poll{*state->enroll_id, *state->poll_secret};
    if (options.waiting) {
        options.waiting();
    }
    const auto interval = std::chrono::seconds(state->poll_interval_s.value_or(5));
    for (int i = 0; i < kMaxPolls; ++i) {
        if (options.sleep) {
            options.sleep(interval);
        } else {
            std::this_thread::sleep_for(interval);
        }
        if (cancelled()) {
            return fail(ClientErrc::cancelled, "przerwano oczekiwanie");
        }
        const auto pr = http.send(post("/api/v1/devices/enroll/poll", api::to_json(poll)));
        if (!pr) {
            return from_net(pr.error());
        }
        if (pr->result_int() != 200 && pr->result_int() != 202) {
            return from_status(*pr);
        }
        const auto next = api::parse_enroll_response(pr->body());
        if (!next) {
            return fail(ClientErrc::protocol, "niepoprawna odpowiedź odpytania");
        }
        switch (next->state) {
            case api::EnrollState::approved:
                if (!next->device_token || !next->device_id) {
                    return fail(ClientErrc::token_lost, "zatwierdzone bez tokenu urządzenia");
                }
                return EnrolledDevice{identity_of(target, *next), std::move(next->vault_transfer)};
            case api::EnrollState::denied:
                return fail(ClientErrc::denied, "administrator odrzucił zgłoszenie");
            case api::EnrollState::expired:
                return fail(ClientErrc::expired, "zgłoszenie wygasło");
            case api::EnrollState::pending:
                break;
        }
    }
    return fail(ClientErrc::expired, "zgłoszenie wygasło");
}

constexpr auto kOffline = std::chrono::minutes(5);
// Serwer liczy żądania urządzeń spoza domu w oknach jednosekundowych.
constexpr auto kBusyPause = std::chrono::milliseconds(1100);
constexpr int kBusyRetries = 5;

// Odpowiedzi sesji to także chunki (do 32 MiB) i dokumenty (do 256 MiB); domyślne 16 MiB `es_net` by je
// odrzuciło.
namespace {
net::HttpsOptions session_http(net::HttpsOptions http) {
    http.max_response_bytes = std::max(http.max_response_bytes, es::manifest::kMaxDocumentBytes);
    return http;
}
}  // namespace

Session::Session(infra::DeviceIdentity identity, const net::HttpsOptions& http, Clock clock)
    : identity_(std::move(identity)),
      http_(client_for(identity_.endpoints, identity_.spki_sha256, identity_.host, session_http(http))),
      sleep_(http.sleep ? http.sleep : [](std::chrono::milliseconds d) { std::this_thread::sleep_for(d); }),
      clock_(clock ? std::move(clock) : Clock([] { return std::chrono::steady_clock::now(); })) {}

net::NetResult<net::Response> Session::ask(const net::Request& request, int busy_retries) {
    // Pierwszy kontakt jedną rundą: przy wyłączonym serwerze trzy rundy trzymały ekran startu ok. 30 s na
    // adres. Tak samo, gdy poprzednie zapytanie nie dotarło: kolejka zapytań w tle trzymałaby wątek minutami.
    auto res = http_.send(request, contacted_ && !offline() ? std::numeric_limits<int>::max() : 1);
    for (int i = 0; i < busy_retries && res && res->result_int() == 429; ++i) {
        sleep_(kBusyPause);  // odrzucone przed wykonaniem, więc powtórka jest bezpieczna także dla zapisu
        res = http_.send(request);
    }
    if (res) {
        contacted_ = true;
        unreachable_at_ = std::chrono::steady_clock::time_point{};
    } else if (res.error().code == net::NetErrc::unreachable || res.error().code == net::NetErrc::timeout) {
        unreachable_at_ = clock_();
    }
    return res;
}

std::vector<net::Endpoint> Session::endpoints() const {
    const net::Endpoint& best = http_.preferred();
    std::vector<net::Endpoint> out{best};
    for (const auto& e : identity_.endpoints) {
        if (e.host != best.host || e.port != best.port) {
            out.push_back({e.host, e.port, e.ca});
        }
    }
    return out;
}

bool Session::offline() const {
    const auto at = unreachable_at_.load();
    return held_ || (at != std::chrono::steady_clock::time_point{} && clock_() - at < kOffline);
}

ClientResult<std::string> Session::refresh(const std::optional<std::string>& seen) {
    const std::lock_guard lock(token_mu_);
    if (seen && token_ && !crypto::ct_equal(*token_, *seen) && clock_() < renew_at_) {
        return *token_;  // inny wątek już odnowił token po tym samym 401
    }
    return refresh_locked();
}

ClientResult<std::string> Session::refresh_locked() {
    // Jedna powtórka: na token czekają wszystkie zapytania programu.
    const auto res =
        ask(post("/api/v1/auth/token", api::to_json(api::TokenRequest{identity_.device_token})), 1);
    if (!res) {
        return from_net(res.error());
    }
    if (res->result_int() != 200) {
        token_.reset();
        return from_status(*res);
    }
    auto parsed = api::parse_token_response(res->body());
    if (!parsed) {
        return fail(ClientErrc::protocol, "niepoprawna odpowiedź tokenu");
    }
    token_ = std::move(parsed->access_token);
    login_ = std::move(parsed->user.login);
    user_id_ = parsed->user.id;
    renew_at_ = clock_() + kTokenLifetime - kRenewBefore;
    return *token_;
}

std::string Session::login() {
    const std::lock_guard lock(token_mu_);
    return held_ ? std::string{} : login_;
}

std::int64_t Session::user_id() {
    const std::lock_guard lock(token_mu_);
    return held_ ? 0 : user_id_;
}

ClientResult<std::string> Session::access_token() {
    const std::lock_guard lock(token_mu_);
    if (token_ && clock_() < renew_at_) {
        return *token_;
    }
    return refresh_locked();
}

ClientResult<net::Response> Session::send(net::Request request, Busy busy) {
    if (held_) {
        return fail(ClientErrc::network, "serwer nie potwierdził jeszcze konta");
    }
    std::optional<std::string> rejected;
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto token = attempt == 0 ? access_token() : refresh(rejected);
        if (!token) {
            return std::unexpected(std::move(token.error()));
        }
        rejected = *token;
        request.bearer = std::move(*token);
        auto res = ask(request, busy == Busy::wait ? kBusyRetries : 0);
        if (!res) {
            return from_net(res.error());
        }
        if (res->result_int() != 401) {
            return std::move(*res);
        }
    }
    return fail(ClientErrc::rejected, "serwer odrzuca token urządzenia");
}

}  // namespace es::cli::app
