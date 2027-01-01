#include "es/srv/http/http.hpp"

#include "es/api/errors.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/description_match.hpp"
#include "es/srv/emu/runtime_service.hpp"
#include "es/srv/http/admin.hpp"
#include "es/srv/http/web_portal.hpp"
#include "es/srv/infra/client_release.hpp"
#include "es/srv/infra/job_store.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/json.hpp>
#include <share.h>

#include <algorithm>
#include <cctype>
#include <charconv>

namespace es::srv::http {

namespace ip = boost::asio::ip;
using api::ErrorCode;

// ------------------------------------------------------------------------------------------------ strefy
ip::address normalize(const ip::address& peer) noexcept {
    if (peer.is_v6() && peer.to_v6().is_v4_mapped()) {
        return ip::make_address_v4(ip::v4_mapped, peer.to_v6());
    }
    return peer;
}

bool is_private_peer(const ip::address& raw) noexcept {
    const ip::address peer = normalize(raw);
    if (peer.is_loopback()) {
        return true;
    }
    if (peer.is_v4()) {
        const std::uint32_t a = peer.to_v4().to_uint();
        const auto in = [a](std::uint32_t net, int bits) {
            const std::uint32_t mask = bits == 0 ? 0 : ~std::uint32_t{0} << (32 - bits);
            return (a & mask) == (net & mask);
        };
        return in(0x0A000000, 8) ||   // 10.0.0.0/8
               in(0xAC100000, 12) ||  // 172.16.0.0/12
               in(0xC0A80000, 16) ||  // 192.168.0.0/16
               in(0xA9FE0000, 16) ||  // 169.254.0.0/16 link-local
               in(0x64400000, 10);    // 100.64.0.0/10 Tailscale (nasłuch związany z adresem interfejsu)
    }
    const ip::address_v6::bytes_type b = peer.to_v6().to_bytes();
    const bool ula = (b[0] & 0xFEU) == 0xFCU;                         // fc00::/7
    const bool link_local = b[0] == 0xFE && (b[1] & 0xC0U) == 0x80U;  // fe80::/10
    const bool tailscale = b[0] == 0xFD && b[1] == 0x7A && b[2] == 0x11 && b[3] == 0x5C && b[4] == 0xA1 &&
                           b[5] == 0xE0;  // fd7a:115c:a1e0::/48
    return ula || link_local || tailscale;
}

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

}  // namespace

std::string host_without_port(std::string_view host) {
    if (host.starts_with('[')) {  // [::1]:8443
        const std::size_t close = host.find(']');
        return close == std::string_view::npos ? std::string{} : lower(host.substr(1, close - 1));
    }
    const std::size_t colon = host.rfind(':');
    return lower(colon == std::string_view::npos ? host : host.substr(0, colon));
}

// ------------------------------------------------------------------------------------------------ router
std::optional<std::string_view> RouteMatch::param(std::string_view name) const {
    for (const auto& [k, v] : params) {
        if (k == name) {
            return std::string_view(v);
        }
    }
    return std::nullopt;
}

namespace {

std::vector<std::string_view> segments(std::string_view path) {
    std::vector<std::string_view> out;
    std::size_t start = 1;  // pomija wiodący '/'
    while (start <= path.size()) {
        const std::size_t end = path.find('/', start);
        out.push_back(
            path.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 1;
    }
    return out;
}

}  // namespace

api::HttpMethod method_of(bhttp::verb v, bool& known) noexcept {
    known = true;
    switch (v) {
        case bhttp::verb::get:
            return api::HttpMethod::get;
        case bhttp::verb::post:
            return api::HttpMethod::post;
        case bhttp::verb::put:
            return api::HttpMethod::put;
        case bhttp::verb::delete_:
            return api::HttpMethod::delete_;
        default:
            known = false;
            return api::HttpMethod::get;
    }
}

std::optional<RouteMatch> match_route(api::HttpMethod method, std::string_view path) {
    if (!path.starts_with(api::kApiPrefix) || path.size() == api::kApiPrefix.size() ||
        path[api::kApiPrefix.size()] != '/') {
        return std::nullopt;
    }
    const std::string_view rel = path.substr(api::kApiPrefix.size());
    const std::vector<std::string_view> have = segments(rel);
    std::optional<RouteMatch> best;
    std::size_t best_params = 0;
    for (const api::RouteSpec& spec : api::kRoutes) {
        if (spec.method != method) {
            continue;
        }
        const std::vector<std::string_view> want = segments(spec.path);
        if (want.size() != have.size()) {
            continue;
        }
        RouteMatch m{spec.id, {}};
        bool ok = true;
        for (std::size_t i = 0; i < want.size() && ok; ++i) {
            if (want[i].starts_with('{') && want[i].ends_with('}')) {
                ok = !have[i].empty();
                m.params.emplace_back(std::string(want[i].substr(1, want[i].size() - 2)),
                                      std::string(have[i]));
            } else {
                ok = want[i] == have[i];
            }
        }
        if (ok && (!best || m.params.size() < best_params)) {
            best_params = m.params.size();
            best = std::move(m);
        }
    }
    return best;
}

// ------------------------------------------------------------------------------------------- dyspozytor
namespace {

Response json_response(bhttp::status status, std::string body) {
    Response res{status, 11};
    res.set(bhttp::field::content_type, "application/json");
    res.set(bhttp::field::cache_control, "no-store");
    res.body() = std::move(body);
    return res;
}

Response problem(const api::Problem& p) {
    Response res{static_cast<bhttp::status>(p.status), 11};
    res.set(bhttp::field::content_type, "application/problem+json");
    res.set(bhttp::field::cache_control, "no-store");
    if (p.status == 401) {
        res.set(bhttp::field::www_authenticate, "Bearer");
    }
    res.body() = api::to_json(p);
    return res;
}

Response problem(ErrorCode code, std::string_view detail = {}) {
    return problem(api::make_problem(code, detail));
}

Response unsupported_media() {
    api::Problem p = api::make_problem(ErrorCode::bad_request, "treść musi być application/json");
    p.status = 415;
    return problem(p);
}

Response no_content() {
    Response res{bhttp::status::no_content, 11};
    res.set(bhttp::field::cache_control, "no-store");
    return res;
}

bool is_json(std::string_view content_type) {
    const std::string ct = lower(content_type.substr(0, content_type.find(';')));
    std::string_view v = ct;
    while (!v.empty() && v.back() == ' ') {
        v.remove_suffix(1);
    }
    return v == "application/json";
}

// Id w ścieżce: dodatnia liczba dziesiętna bez zer wiodących, ≤ 16 cyfr.
std::optional<std::int64_t> parse_id(std::string_view text) {
    if (text.empty() || text.size() > 16 || text.front() == '0') {
        return std::nullopt;
    }
    std::int64_t v = 0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), v);
    if (ec != std::errc{} || ptr != text.data() + text.size() || v < 1) {
        return std::nullopt;
    }
    return v;
}

std::optional<std::int64_t> id_param(const RouteMatch& m, std::string_view name) {
    const auto text = m.param(name);
    return text ? parse_id(*text) : std::nullopt;
}

// `If-None-Match` (lista, słaby ETag, `*`) pasuje do `etag`.
bool etag_matches(const Request& req, std::string_view etag) {
    bool match = false;
    if (const auto inm = req.find(bhttp::field::if_none_match); inm != req.end()) {
        std::string_view list = inm->value();
        while (!list.empty() && !match) {
            const std::size_t comma = list.find(',');
            std::string_view tag = list.substr(0, comma);
            list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1);
            while (!tag.empty() && tag.front() == ' ') {
                tag.remove_prefix(1);
            }
            while (!tag.empty() && tag.back() == ' ') {
                tag.remove_suffix(1);
            }
            if (tag.starts_with("W/")) {
                tag.remove_prefix(2);  // porównanie słabe (RFC 9110 §13.1.2)
            }
            match = tag == "*" || tag == etag;
        }
    }
    return match;
}

// Treść z ETag = SHA-256 treści (openapi `ETag`); pasujące `If-None-Match` → 304 bez treści.
Response with_etag(const Request& req, std::string body) {
    const std::string etag = "\"" + crypto::to_hex(crypto::sha256(body)) + "\"";
    const bool match = etag_matches(req, etag);
    Response res{match ? bhttp::status::not_modified : bhttp::status::ok, 11};
    res.set(bhttp::field::etag, etag);
    res.set(bhttp::field::cache_control, "no-cache");
    if (!match) {
        res.set(bhttp::field::content_type, "application/json");
        res.body() = std::move(body);
    }
    return res;
}

template <class T>
Response from_parse(const api::ParseResult<T>& r) {
    return problem(api::make_problem(r.error()));
}

// Okno minutowe licznika na urządzenie: true = limit przekroczony.
bool over_limit(std::pair<std::int64_t, int>& slot, std::int64_t now_ms, int per_minute) {
    auto& [window, count] = slot;
    const std::int64_t minute = now_ms / 60'000;
    if (window != minute) {
        window = minute;
        count = 0;
    }
    return ++count > per_minute;
}

// Id pakietu z dwukropkiem jest dopuszczalne literalnie i jako `%3A` (openapi `PackageIdPath`): jedno
// dekodowanie procentowe; wynik i tak przechodzi walidację id.
std::optional<std::string> decode_once(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%') {
            out.push_back(s[i]);
            continue;
        }
        if (i + 2 >= s.size()) {
            return std::nullopt;
        }
        const auto bytes = crypto::from_hex(s.substr(i + 1, 2));
        if (!bytes || bytes->size() != 1) {
            return std::nullopt;
        }
        out.push_back(static_cast<char>((*bytes)[0]));
        i += 2;
    }
    return out;
}

// Wycinek pliku w pamięci (odpowiedź bez transportu strumieniowego).
std::optional<std::string> read_slice(FileSlice& slice) {
    std::string out(static_cast<std::size_t>(slice.length), '\0');
    slice.file.in->seekg(static_cast<std::streamoff>(slice.offset));
    if (!slice.file.in->read(out.data(), static_cast<std::streamsize>(out.size()))) {
        return std::nullopt;
    }
    return out;
}

// Jeden zakres `Range: bytes=a-b | a- | -n` w obrębie `size` bajtów → [first, last]; nullopt = zły zakres.
std::optional<std::pair<std::uint64_t, std::uint64_t>> byte_range(std::string_view header,
                                                                  std::uint64_t size) {
    constexpr std::string_view kUnit = "bytes=";
    if (!header.starts_with(kUnit) || size == 0) {
        return std::nullopt;
    }
    const std::string_view spec = header.substr(kUnit.size());
    const std::size_t dash = spec.find('-');
    if (dash == std::string_view::npos || spec.find(',') != std::string_view::npos) {
        return std::nullopt;
    }
    const auto number = [](std::string_view t) -> std::optional<std::uint64_t> {
        if (t.empty() || t.size() > 19 ||
            !std::ranges::all_of(t, [](char c) { return c >= '0' && c <= '9'; })) {
            return std::nullopt;
        }
        std::uint64_t v = 0;
        for (const char c : t) {
            v = v * 10 + static_cast<std::uint64_t>(c - '0');
        }
        return v;
    };
    const std::string_view a = spec.substr(0, dash);
    const std::string_view b = spec.substr(dash + 1);
    if (a.empty()) {  // sufiks: ostatnie n bajtów
        const auto n = number(b);
        if (!n || *n == 0) {
            return std::nullopt;
        }
        return std::pair{size - std::min(*n, size), size - 1};
    }
    const auto first = number(a);
    const auto last = b.empty() ? std::optional<std::uint64_t>(size - 1) : number(b);
    if (!first || !last || *first > *last || *first >= size) {
        return std::nullopt;
    }
    return std::pair{*first, std::min(*last, size - 1)};
}

// Cały plik albo jeden zakres `Range`; `res` ma już nagłówki treści.
Response send_file(const Request& req, Response res, infra::ChunkFile file, std::uint64_t size,
                   std::optional<FileSlice>* stream, std::uint64_t skip = 0) {
    std::uint64_t first = 0;
    std::uint64_t length = size;
    if (const auto range = req.find(bhttp::field::range); range != req.end()) {
        const auto r = byte_range(range->value(), size);
        if (!r) {
            api::Problem p = api::make_problem(ErrorCode::bad_request, "zły zakres");
            p.status = 416;
            Response bad = problem(p);
            bad.set(bhttp::field::content_range, "bytes */" + std::to_string(size));
            return bad;
        }
        res.result(bhttp::status::partial_content);
        res.set(bhttp::field::content_range, "bytes " + std::to_string(r->first) + "-" +
                                                 std::to_string(r->second) + "/" + std::to_string(size));
        first = r->first;
        length = r->second - r->first + 1;
    }
    FileSlice slice{std::move(file), skip + first, length};
    if (stream != nullptr) {
        res.content_length(length);
        *stream = std::move(slice);
        return res;
    }
    auto body = read_slice(slice);
    if (!body) {
        return problem(ErrorCode::internal);
    }
    res.body() = std::move(*body);
    return res;
}

Response runtime_response(db::Database& db, std::int64_t user, std::int64_t game, std::string_view key,
                          std::optional<std::int64_t> variant) {
    auto rt = emu::resolve_game_runtime(db, user, game, variant);
    if (!rt) {
        return problem(rt.error().code, rt.error().detail);
    }
    rt->game_id = key;
    Response res = json_response(bhttp::status::ok, api::to_json(*rt));
    res.set(bhttp::field::cache_control, "no-store");
    return res;
}

// Pakiet `rom:` jeszcze niegotowy: odpowiedź dla klienta; nullopt = gotowy.
std::optional<Response> rom_not_ready(const Dispatcher::RomPackageState& state_of, std::string_view package) {
    package.remove_prefix(package.find(':') + 1);
    std::int64_t variant = 0;
    const auto [end, ec] = std::from_chars(package.data(), package.data() + package.size(), variant);
    if (ec != std::errc{} || end != package.data() + package.size()) {
        return problem(ErrorCode::not_found);  // id poprawne, ale poza zakresem numerów bazy
    }
    const auto state = state_of(variant);
    if (!state) {
        return problem(ErrorCode::internal, state.error());
    }
    switch (state->readiness) {
        case emu::RomReadiness::ready:
            return std::nullopt;
        case emu::RomReadiness::missing:
            return problem(ErrorCode::not_found, "brak plików tej wersji gry na serwerze");
        case emu::RomReadiness::failed:
            return problem(ErrorCode::conflict, state->error);
        case emu::RomReadiness::preparing:
            break;
    }
    Response res =
        json_response(bhttp::status::accepted,
                      boost::json::serialize(boost::json::object{
                          {"state", "preparing"}, {"done", state->done}, {"total", state->total}}));
    res.set(bhttp::field::retry_after, "2");
    res.set(bhttp::field::cache_control, "no-store");
    return res;
}

std::expected<std::optional<std::int64_t>, Response> parse_variant_query(std::string_view query) {
    if (query.empty()) {
        return std::nullopt;
    }
    std::optional<std::int64_t> variant;
    while (!query.empty()) {
        const std::size_t amp = query.find('&');
        const std::string_view pair = query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
        const std::size_t eq = pair.find('=');
        if (eq == std::string_view::npos) {
            return std::unexpected(problem(ErrorCode::bad_request, "parametr zapytania"));
        }
        const std::string_view key = pair.substr(0, eq);
        const std::string_view value = pair.substr(eq + 1);
        if (key != "variant") {
            return std::unexpected(problem(ErrorCode::bad_request, "nieznany parametr"));
        }
        if (variant) {
            return std::unexpected(problem(ErrorCode::bad_request, "powtorzony parametr"));
        }
        variant = parse_id(value);
        if (!variant) {
            return std::unexpected(problem(ErrorCode::validation_failed, "variant"));
        }
    }
    return variant;
}

}  // namespace

Dispatcher::Dispatcher(app::AuthService& auth, app::LibraryService& library, app::GameService& games,
                       app::MediaService& media, app::PackageService& packages, ServerIdentity identity,
                       std::function<app::UnixMs()> now, db::Database* emu_db)
    : auth_(&auth),
      library_(&library),
      games_(&games),
      media_(&media),
      packages_(&packages),
      identity_(std::move(identity)),
      now_(std::move(now)),
      emu_db_(emu_db) {
    for (std::string& h : identity_.hosts) {
        h = lower(h);
    }
}

std::optional<Response> Dispatcher::check_host_and_origin(const Request& req) const {
    // 1. Host z listy nazw serwera (DNS rebinding, R3-11).
    const auto host_it = req.find(bhttp::field::host);
    if (host_it == req.end() ||
        std::ranges::find(identity_.hosts, host_without_port(host_it->value())) == identity_.hosts.end()) {
        return problem(ErrorCode::bad_request, "nieznany Host");
    }
    // 2. Żądanie z przeglądarki (Origin) nie ma tu czego szukać (T-15, cross-site WebSocket hijacking).
    if (req.find(bhttp::field::origin) != req.end()) {
        return problem(ErrorCode::forbidden);
    }
    return std::nullopt;
}

std::expected<EventsAdmission, Response> Dispatcher::admit_events(const Request& req) {
    if (auto rejected = check_host_and_origin(req)) {
        return std::unexpected(std::move(*rejected));
    }
    // Token nigdy w URL: jakikolwiek parametr query → 400 przed upgrade.
    if (req.target().find('?') != std::string_view::npos) {
        return std::unexpected(problem(ErrorCode::bad_request, "kanał zdarzeń nie przyjmuje parametrów"));
    }
    EventsAdmission out;
    const auto auth_it = req.find(bhttp::field::authorization);
    if (auth_it == req.end()) {
        return out;
    }
    const std::string_view value = auth_it->value();
    if (!value.starts_with("Bearer ")) {
        return std::unexpected(problem(ErrorCode::unauthorized));
    }
    out.access_token = std::string(value.substr(7));
    auto who = auth_->authenticate(out.access_token);
    if (!who) {
        return std::unexpected(problem(who.error()));
    }
    out.principal = std::move(*who);
    return out;
}

// Zapisy gier (6c-1).
constexpr int kSaveRequestsPerMinute = 1200;

Response Dispatcher::saves_route(const RouteMatch& m, const Request& req, const app::Principal& who,
                                 std::optional<FileSlice>* stream) {
    if (saves_ == nullptr) {
        return problem(ErrorCode::not_found);
    }
    if (over_limit(saves_rate_[who.device.id], now_(), kSaveRequestsPerMinute)) {
        return problem(ErrorCode::rate_limited);
    }
    const auto failed = [](infra::SaveErrc e) {
        switch (e) {
            case infra::SaveErrc::conflict:
                return problem(ErrorCode::conflict, "zapis zmieniło inne urządzenie");
            case infra::SaveErrc::limit:
                return problem(ErrorCode::limit_exceeded, "brak miejsca na zapisy konta");
            case infra::SaveErrc::invalid:
                return problem(ErrorCode::validation_failed, "rozmiar pliku nie zgadza się z kawałkami");
            case infra::SaveErrc::internal:
                break;
        }
        return problem(ErrorCode::internal);
    };
    const auto json = [](std::string body) {
        Response res = json_response(bhttp::status::ok, std::move(body));
        res.set(bhttp::field::cache_control, "no-store");
        return res;
    };
    const std::int64_t user = who.user.id;

    if (m.id == api::RouteId::putSaveChunk || m.id == api::RouteId::getSaveChunk) {
        const std::string sha(m.param("sha256").value_or(""));
        if (!api::valid_sha256_hex(sha)) {
            return problem(ErrorCode::validation_failed, "sha256");
        }
        if (m.id == api::RouteId::getSaveChunk) {
            const auto found = saves_->chunk(user, sha);
            if (!found) {
                return failed(found.error());
            }
            infra::ChunkFile file;
            if (*found) {
                file.in = std::make_unique<std::ifstream>((*found)->path, std::ios::binary);
            }
            if (!*found || !*file.in) {
                return problem(ErrorCode::not_found);
            }
            Response res{bhttp::status::ok, 11};
            res.set(bhttp::field::etag, "\"" + sha + "\"");
            res.set(bhttp::field::cache_control, "no-store");
            res.set(bhttp::field::accept_ranges, "bytes");
            res.set(bhttp::field::content_type, "application/octet-stream");
            return send_file(req, std::move(res), std::move(file), (*found)->size, stream);
        }
        if (req.body().empty() ||
            app::DbLock::unlocked([&] { return crypto::to_hex(crypto::sha256(req.body())); }) != sha) {
            return problem(ErrorCode::hash_mismatch);
        }
        const auto size = static_cast<std::int64_t>(req.body().size());
        const auto needed = saves_->needs_chunk(user, sha, size, now_());
        if (!needed) {
            return failed(needed.error());
        }
        if (*needed) {
            if (!app::DbLock::unlocked([&] { return saves_->write(user, sha, req.body()); })) {
                return problem(ErrorCode::insufficient_space, "zapis pliku na serwerze nie powiódł się");
            }
            if (const auto added = saves_->add_chunk(user, sha, size, now_()); !added) {
                return failed(added.error());
            }
        }
        return Response{bhttp::status::no_content, 11};
    }

    if (m.id == api::RouteId::getSaveChanges) {
        const std::string_view target = req.target();
        const std::size_t question = target.find('?');
        const auto since = api::parse_since_query(
            question == std::string_view::npos ? std::string_view{} : target.substr(question + 1));
        if (!since) {
            return from_parse(since);
        }
        const auto changes = saves_->changes(user, *since);
        return changes ? json(api::to_json(*changes)) : failed(changes.error());
    }
    const std::string game(m.param("game").value_or(""));
    if (!api::valid_save_game(game)) {
        return problem(ErrorCode::validation_failed, "game");
    }
    if (m.id == api::RouteId::getSaves) {
        const auto list = saves_->list(user, game);
        return list ? json(api::to_json(*list)) : failed(list.error());
    }
    if (m.id == api::RouteId::getSaveFiles) {
        const auto version = parse_id(m.param("version").value_or(""));
        if (!version) {
            return problem(ErrorCode::validation_failed, "version");
        }
        auto files = saves_->files(user, game, *version);
        if (!files) {
            return failed(files.error());
        }
        return *files ? json(std::move(**files)) : problem(ErrorCode::not_found);
    }
    if (m.id == api::RouteId::putSaveSlot) {
        const auto wanted = api::parse_save_slot(req.body());
        if (!wanted) {
            return from_parse(wanted);
        }
        const auto active = saves_->set_slot(user, game, *wanted, now_());
        return active ? json(api::to_json(*active)) : failed(active.error());
    }
    const auto commit = api::parse_save_commit(req.body());
    if (!commit) {
        return from_parse(commit);
    }
    const auto done = saves_->commit(user, who.device.id, game, *commit, now_());
    return done ? json(api::to_json(*done)) : failed(done.error());
}

Response Dispatcher::handle(const Request& req, const Context& ctx, std::optional<FileSlice>* stream) {
    if (portal_ != nullptr && portal_->handles(req, ctx)) {
        return portal_->handle(req, ctx, stream);  // własna kontrola Host i Origin
    }
    if (auto rejected = check_host_and_origin(req)) {
        return std::move(*rejected);
    }
    // 3. Trasa. Brak (także /admin/*, które w sieci nie istnieją) i zła metoda → 404.
    bool known_method = false;
    const api::HttpMethod method = method_of(req.method(), known_method);
    const std::string_view target = req.target();
    const std::size_t question = target.find('?');
    const std::string_view path = target.substr(0, question);
    const std::string_view query =
        question == std::string_view::npos ? std::string_view{} : target.substr(question + 1);
    const std::optional<RouteMatch> m = known_method ? match_route(method, path) : std::nullopt;
    if (!m) {
        return problem(ErrorCode::not_found);
    }
    const api::RouteSpec& spec = api::route(m->id);
    // 4. Trasy tylko dla sieci prywatnej (zatwierdzanie urządzeń) ze strefy publicznej → 403 (ADR 0007).
    if (spec.network == api::NetworkRequirement::private_ && ctx.zone != api::NetworkZone::private_) {
        return problem(ErrorCode::forbidden);
    }
    // 5. Limit treści trasy i typ treści.
    if (req.body().size() > spec.max_body) {
        return problem(ErrorCode::limit_exceeded);
    }
    if (!req.body().empty()) {
        const auto ct = req.find(bhttp::field::content_type);
        const bool binary = m->id == api::RouteId::putSaveChunk;
        if (ct == req.end() || !(binary ? ct->value() == "application/octet-stream" : is_json(ct->value()))) {
            return unsupported_media();
        }
    }
    // 6. Uwierzytelnienie i rola.
    std::optional<app::Principal> principal;
    std::string access_token;
    if (spec.auth == api::AuthRequirement::bearer) {
        const auto auth_it = req.find(bhttp::field::authorization);
        const std::string_view value =
            auth_it == req.end() ? std::string_view{} : std::string_view(auth_it->value());
        if (!value.starts_with("Bearer ")) {
            return problem(ErrorCode::unauthorized);
        }
        access_token = std::string(value.substr(7));
        auto who = auth_->authenticate(access_token);
        if (!who) {
            return problem(who.error());
        }
        principal = std::move(*who);
        if (spec.role == api::RoleRequirement::admin && !principal->user.is_admin()) {
            return problem(ErrorCode::forbidden);
        }
    }
    const app::Peer peer{ctx.zone, ctx.peer_addr};

    // 7. Obsługa tras.
    switch (m->id) {
        case api::RouteId::getInfo: {
            api::ServerInfo info;
            info.server_id = identity_.server_id;
            info.zone = ctx.zone;
            info.server_time = now_();
            if (ctx.zone == api::NetworkZone::private_) {  // T-10: strefa publiczna dostaje minimum
                info.name = identity_.name;
                info.version = identity_.version;
                info.spki_sha256 = identity_.spki_sha256;
            }
            return json_response(bhttp::status::ok, api::to_json(info));
        }
        case api::RouteId::enrollDevice: {
            const auto body = api::parse_enroll_request(req.body());
            if (!body) {
                return from_parse(body);
            }
            const auto res = auth_->enroll(*body, peer);
            if (!res) {
                return problem(res.error());
            }
            return json_response(
                res->state == api::EnrollState::pending ? bhttp::status::accepted : bhttp::status::ok,
                api::to_json(*res));
        }
        case api::RouteId::pollEnrollment: {
            const auto body = api::parse_enroll_poll_request(req.body());
            if (!body) {
                return from_parse(body);
            }
            const auto res = auth_->poll(*body, peer);
            if (!res) {
                // Nieznane zgłoszenie i zły sekret wyglądają tak samo (kontrakt: 404, T-02).
                return problem(res.error() == ErrorCode::unauthorized ? ErrorCode::not_found : res.error());
            }
            return json_response(bhttp::status::ok, api::to_json(*res));
        }
        case api::RouteId::issueAccessToken: {
            const auto body = api::parse_token_request(req.body());
            if (!body) {
                return from_parse(body);
            }
            const auto res = auth_->issue_access_token(body->device_token, peer);
            return res ? json_response(bhttp::status::ok, api::to_json(*res)) : problem(res.error());
        }
        case api::RouteId::logout: {
            const auto res = auth_->logout(access_token);
            return res ? no_content() : problem(res.error());
        }
        case api::RouteId::listMyDevices: {
            const auto devices = auth_->list_devices(principal->user.id);
            if (!devices) {
                return problem(devices.error());
            }
            api::DeviceList list;
            for (const domain::DeviceRecord& d : *devices) {
                list.items.push_back(domain::to_dto(d, principal->device.id));
            }
            return json_response(bhttp::status::ok, api::to_json(list));
        }
        case api::RouteId::revokeMyDevice: {
            const auto id = id_param(*m, "device_id");
            if (!id) {
                return problem(ErrorCode::validation_failed, "device_id");
            }
            // Tylko własne urządzenia: cudze i nieistniejące wyglądają tak samo (404).
            const auto res = auth_->revoke_own_device(principal->user.id, *id);
            return res ? no_content() : problem(res.error());
        }
        case api::RouteId::listPendingDevices: {
            const auto items = auth_->list_pending();
            if (!items) {
                return problem(items.error());
            }
            return json_response(bhttp::status::ok, api::to_json(api::EnrollRequestList{*items}));
        }
        case api::RouteId::decidePendingDevice: {
            const auto id = id_param(*m, "request_id");
            if (!id) {
                return problem(ErrorCode::validation_failed, "request_id");
            }
            const auto body = api::parse_enroll_decision(req.body());
            if (!body) {
                return from_parse(body);
            }
            const auto res =
                auth_->decide(*id, body->allow, "device:" + std::to_string(principal->device.id));
            return res ? no_content() : problem(res.error());
        }
        case api::RouteId::getLibrary: {
            const auto q = api::parse_library_query(query);
            if (!q) {
                return from_parse(q);
            }
            const auto page = library_->page(*q);
            if (!page) {
                return problem(api::make_problem(page.error()));
            }
            return json_response(bhttp::status::ok, api::to_json(*page));
        }
        case api::RouteId::getReleases: {
            const auto since = api::parse_since_query(query);
            if (!since) {
                return from_parse(since);
            }
            const auto page = library_->releases(*since);
            if (!page) {
                return problem(api::make_problem(page.error()));
            }
            return json_response(bhttp::status::ok, api::to_json(*page));
        }
        case api::RouteId::findDescription:
        case api::RouteId::setDescriptionMatch: {
            const auto key = m->param("id");
            if (!key || !api::valid_game_key(*key)) {
                return problem(ErrorCode::validation_failed, "id");
            }
            if (emu_db_ == nullptr) {
                return problem(ErrorCode::not_found);
            }
            if (m->id == api::RouteId::findDescription) {
                const auto ask = api::parse_description_query(req.body());
                if (!ask) {
                    return from_parse(ask);
                }
                const auto found = emu::find_description(*emu_db_, *key, ask->query);
                return found ? json_response(bhttp::status::ok, api::to_json(*found))
                             : problem(found.error());
            }
            const auto match = api::parse_description_match(req.body());
            if (!match) {
                return from_parse(match);
            }
            if (auto r = emu::set_description_match(*emu_db_, *key, *match,
                                                    "device:" + std::to_string(principal->device.id), now_());
                !r) {
                return problem(r.error());
            }
            if (refresh_descriptions_ && !refresh_descriptions_()) {
                return problem(ErrorCode::internal);
            }
            return no_content();
        }
        case api::RouteId::setReleaseFix: {
            const auto key = m->param("id");
            if (!key || !api::valid_game_key(*key)) {
                return problem(ErrorCode::validation_failed, "id");
            }
            const auto fix = api::parse_release_fix(req.body());
            if (!fix) {
                return from_parse(fix);
            }
            if (!fix_release_) {
                return problem(ErrorCode::not_found);
            }
            const auto done = fix_release_(*key, *fix, "device:" + std::to_string(principal->device.id));
            return done ? no_content() : problem(done.error());
        }
        case api::RouteId::getGame: {
            const auto key = m->param("id");
            if (!key || !api::valid_game_key(*key)) {
                return problem(ErrorCode::validation_failed, "id");
            }
            std::vector<std::string> languages;
            if (emu_db_ != nullptr) {
                auto prefs = emu::get_user_emu_prefs(*emu_db_, principal->user.id);
                if (!prefs) {
                    return problem(ErrorCode::internal, prefs.error());
                }
                languages = std::move(prefs->rom_languages);
            }
            auto details = games_->details(*key, languages);
            if (!details) {
                return problem(details.error());
            }
            if (!*details) {
                return problem(ErrorCode::not_found);
            }
            api::GameDetails out = std::move(**details);
            if (out.source == api::GameSource::emu && emu_db_ != nullptr) {
                const auto gid = games_->resolve(*key);
                if (!gid || !*gid) {
                    return problem(ErrorCode::internal);
                }
                auto variants = emu::list_game_variants(*emu_db_, principal->user.id, **gid);
                if (!variants) {
                    return problem(ErrorCode::internal, variants.error());
                }
                out.variants = std::move(variants->items);
                out.variant_choice = variants->chosen;
            }
            return with_etag(req, api::to_json(out));
        }
        case api::RouteId::getMedia: {
            if (over_limit(media_rate_[principal->device.id], now_(), media_per_minute_)) {
                return problem(ErrorCode::rate_limited);
            }
            const auto variant = api::parse_media_query(query);
            if (!variant) {
                return from_parse(variant);
            }
            const auto sha = m->param("sha256");
            const auto file = media_->find(sha ? *sha : std::string_view{}, *variant);
            if (!file) {
                return problem(file.error());
            }
            if (!*file) {
                return problem(ErrorCode::not_found);
            }
            const std::string etag = "\"" + crypto::to_hex((*file)->sha256) + "\"";
            Response res{bhttp::status::ok, 11};
            res.set(bhttp::field::etag, etag);
            res.set(bhttp::field::cache_control, "private, max-age=31536000, immutable");
            res.set("X-Content-Type-Options", "nosniff");
            if (etag_matches(req, etag)) {
                res.result(bhttp::status::not_modified);
                return res;
            }
            auto bytes =
                app::DbLock::unlocked([&] { return media_->read(**file); });  // plik bez blokady bazy
            if (!bytes) {
                return problem(bytes.error());
            }
            res.set(bhttp::field::content_type, (*file)->mime);
            res.body() = std::move(*bytes);
            return res;
        }
        case api::RouteId::getSeriesArtList: {
            if (over_limit(media_rate_[principal->device.id], now_(), media_per_minute_)) {
                return problem(ErrorCode::rate_limited);
            }
            api::SeriesArtList list;
            if (series_art_ != nullptr) {
                auto files = app::DbLock::unlocked([&] { return series_art_->list(); });
                if (!files) {
                    return problem(ErrorCode::internal, "nie da się przeczytać folderu series-art");
                }
                for (auto& f : *files) {
                    list.items.push_back({std::move(f.name), std::move(f.id)});
                }
            }
            return with_etag(req, api::to_json(list));
        }
        case api::RouteId::getSeriesArt: {
            if (over_limit(media_rate_[principal->device.id], now_(), media_per_minute_)) {
                return problem(ErrorCode::rate_limited);
            }
            infra::ChunkFile file;
            const auto art = app::DbLock::unlocked([&]() -> std::optional<infra::SeriesArtFile> {
                auto f = series_art_ != nullptr ? series_art_->find(m->param("sha256").value_or(""))
                                                : std::nullopt;
                if (f) {
                    file.in = std::make_unique<std::ifstream>(f->path, std::ios::binary);
                }
                return f;
            });
            if (!art || !*file.in) {
                return problem(ErrorCode::not_found);
            }
            Response res{bhttp::status::ok, 11};
            res.set(bhttp::field::etag, "\"" + art->id + "\"");
            res.set(bhttp::field::cache_control, "private, max-age=31536000, immutable");
            res.set("X-Content-Type-Options", "nosniff");
            res.set(bhttp::field::accept_ranges, "bytes");
            res.set(bhttp::field::content_type, "application/octet-stream");
            return send_file(req, std::move(res), std::move(file), art->size, stream);
        }
        case api::RouteId::getMediaPlan: {
            const auto limit = api::parse_media_plan_query(query);
            if (!limit) {
                return from_parse(limit);
            }
            const auto page = media_->plan(principal->user.id, principal->device.id, *limit);
            if (!page) {
                return problem(page.error());
            }
            Response res = json_response(bhttp::status::ok, api::to_json(*page));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::reportDeviceMedia: {
            const auto report = api::parse_device_media_report(req.body());
            if (!report) {
                return from_parse(report);
            }
            if (auto r = media_->report(principal->device.id, *report, now_()); !r) {
                return problem(r.error());
            }
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::getArtChoices: {
            const auto since = api::parse_since_query(query);
            if (!since) {
                return from_parse(since);
            }
            const auto page = media_->art_choices(principal->user.id, *since);
            if (!page) {
                return problem(page.error());
            }
            Response res = json_response(bhttp::status::ok, api::to_json(*page));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::putArtChoices: {
            const auto report = api::parse_art_choice_report(req.body());
            if (!report) {
                return from_parse(report);
            }
            if (auto r = media_->save_art_choices(principal->user.id, *report); !r) {
                return problem(r.error());
            }
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::getSeries: {
            const auto since = api::parse_since_query(query);
            if (!since) {
                return from_parse(since);
            }
            const auto page = media_->series(principal->user.id, *since);
            if (!page) {
                return problem(page.error());
            }
            Response res = json_response(bhttp::status::ok, api::to_json(*page));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::putSeries: {
            const auto report = api::parse_game_series_report(req.body());
            if (!report) {
                return from_parse(report);
            }
            if (auto r = media_->save_series(principal->user.id, *report); !r) {
                return problem(r.error());
            }
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::lookupSeries: {
            if (over_limit(lookup_rate_[principal->device.id], now_(), 60)) {
                return problem(ErrorCode::rate_limited);
            }
            const auto ask = api::parse_series_lookup(req.body());
            if (!ask) {
                return from_parse(ask);
            }
            const auto page = media_->lookup_series(*ask, now_());
            if (!page) {
                return problem(page.error());
            }
            Response res = json_response(bhttp::status::ok, api::to_json(*page));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::getCollections: {
            const auto since = api::parse_since_query(query);
            if (!since) {
                return from_parse(since);
            }
            const auto page = media_->collections(principal->user.id, *since);
            if (!page) {
                return problem(page.error());
            }
            Response res = json_response(bhttp::status::ok, api::to_json(*page));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::putCollections: {
            const auto report = api::parse_collection_report(req.body());
            if (!report) {
                return from_parse(report);
            }
            if (auto r = media_->save_collections(principal->user.id, *report); !r) {
                return problem(r.error());
            }
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::getAccountSettings: {
            const auto all = media_->settings(principal->user.id);
            if (!all) {
                return problem(all.error());
            }
            Response res = json_response(bhttp::status::ok, api::to_json(*all));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::putAccountSettings: {
            const auto changes = api::parse_account_settings(req.body());
            if (!changes) {
                return from_parse(changes);
            }
            if (auto r = media_->save_settings(principal->user.id, *changes); !r) {
                return problem(r.error());
            }
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::getSecretVault: {
            const auto vault = media_->secret_vault(principal->user.id);
            if (!vault) {
                return problem(vault.error());
            }
            Response res = json_response(bhttp::status::ok, api::to_json(*vault));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::putSecretVault: {
            const auto vault = api::parse_secret_vault(req.body());
            if (!vault) {
                return from_parse(vault);
            }
            if (auto r = media_->save_secret_vault(principal->user.id, *vault); !r) {
                return problem(r.error());
            }
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::resetSecretVault: {
            const auto reset = api::parse_secret_vault_reset(req.body());
            if (!reset) {
                return from_parse(reset);
            }
            if (auto r = auth_->confirm_password(*principal, reset->password, peer); !r) {
                return problem(r.error());
            }
            if (auto r = media_->reset_secret_vault(principal->user.id, *reset); !r) {
                return problem(r.error());
            }
            vault_requests_.erase(principal->user.id);
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::requestVaultKey: {
            const auto body = api::parse_vault_key_request(req.body());
            if (!body) {
                return from_parse(body);
            }
            const app::UnixMs now = now_();
            auto& by_dev = vault_requests_[principal->user.id];
            std::erase_if(by_dev, [now](const auto& kv) { return kv.second.expires_at <= now; });
            if (!by_dev.contains(principal->device.id) && by_dev.size() >= 32) {
                return problem(ErrorCode::conflict);
            }
            by_dev[principal->device.id] = VaultKeyEntry{principal->device.name, body->public_key,
                                                         std::nullopt, now + app::UnixMs{600} * 1000};
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::listVaultKeyRequests: {
            const app::UnixMs now = now_();
            api::VaultKeyRequestList out;
            if (const auto u = vault_requests_.find(principal->user.id); u != vault_requests_.end()) {
                std::erase_if(u->second, [now](const auto& kv) { return kv.second.expires_at <= now; });
                for (const auto& [dev_id, entry] : u->second) {
                    if (dev_id != principal->device.id && !entry.grant) {
                        out.items.push_back({dev_id, entry.device_name, entry.public_key});
                    }
                }
            }
            Response res = json_response(bhttp::status::ok, api::to_json(out));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::grantVaultKey: {
            const auto target_id = id_param(*m, "device_id");
            if (!target_id || *target_id == principal->device.id) {
                return problem(ErrorCode::not_found);
            }
            const auto body = api::parse_vault_key_grant(req.body());
            if (!body) {
                return from_parse(body);
            }
            const app::UnixMs now = now_();
            const auto u = vault_requests_.find(principal->user.id);
            if (u == vault_requests_.end()) {
                return problem(ErrorCode::not_found);
            }
            std::erase_if(u->second, [now](const auto& kv) { return kv.second.expires_at <= now; });
            const auto d = u->second.find(*target_id);
            if (d == u->second.end() || d->second.grant) {
                return problem(ErrorCode::not_found);
            }
            d->second.grant = *body;
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::takeVaultKeyGrant: {
            const app::UnixMs now = now_();
            const auto u = vault_requests_.find(principal->user.id);
            if (u == vault_requests_.end()) {
                return problem(ErrorCode::not_found);
            }
            std::erase_if(u->second, [now](const auto& kv) { return kv.second.expires_at <= now; });
            const auto d = u->second.find(principal->device.id);
            if (d == u->second.end() || !d->second.grant) {
                return problem(ErrorCode::not_found);
            }
            const api::VaultKeyGrant grant = std::move(*d->second.grant);
            u->second.erase(d);
            Response res = json_response(bhttp::status::ok, api::to_json(grant));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::createMyEnrollCode: {
            const auto body = req.body().empty()
                                  ? api::ParseResult<api::UserEnrollCodeCreate>(api::UserEnrollCodeCreate{})
                                  : api::parse_user_enroll_code_create(req.body());
            if (!body) {
                return from_parse(body);
            }
            const std::optional<std::string> transfer =
                body->vault_transfer ? std::optional(api::to_json(*body->vault_transfer)) : std::nullopt;
            const auto code =
                auth_->create_enroll_code(principal->user.id, "client", app::UnixMs{600} * 1000, transfer);
            if (!code) {
                return problem(code.error());
            }
            api::EnrollCodeCreated out;
            out.id = code->id;
            out.code = code->code;
            out.user_id = principal->user.id;
            out.expires_at = code->expires_at;
            out.server_id = identity_.server_id;
            out.cert_sha256 = identity_.spki_sha256.value_or("");
            out.enroll_uri = portal_ ? portal_->enroll_uri(code->code) : std::string{};
            Response res = json_response(bhttp::status::created, api::to_json(out));
            res.set(bhttp::field::cache_control, "no-store");
            return res;
        }
        case api::RouteId::getSaveChanges:
        case api::RouteId::getSaves:
        case api::RouteId::getSaveFiles:
        case api::RouteId::commitSave:
        case api::RouteId::putSaveSlot:
        case api::RouteId::putSaveChunk:
        case api::RouteId::getSaveChunk:
            return saves_route(*m, req, *principal, stream);
        case api::RouteId::forgetDeviceMedia: {
            if (auto r = media_->forget(principal->device.id); !r) {
                return problem(r.error());
            }
            return Response{bhttp::status::no_content, 11};
        }
        case api::RouteId::getPackageIndex: {
            const auto pkg = decode_once(m->param("pkg").value_or(""));
            if (!pkg) {
                return problem(ErrorCode::validation_failed, "pkg");
            }
            if (emu_db_ && pkg->starts_with("rom:") && query.starts_with("rom=")) {
                const auto variant = parse_id(std::string_view(*pkg).substr(4));
                if (!variant) {
                    return problem(ErrorCode::validation_failed, "variant");
                }
                const auto wanted = query.substr(4);
                std::int64_t object = 0;
                if (wanted != "files") {
                    if (wanted.size() != 80) {
                        return problem(ErrorCode::validation_failed, "ROM version");
                    }
                    const auto hex = wanted.substr(0, 16);
                    const auto [end, error] =
                        std::from_chars(hex.data(), hex.data() + hex.size(), object, 16);
                    if (error != std::errc{} || end != hex.data() + hex.size() || object <= 0) {
                        return problem(ErrorCode::validation_failed, "ROM object");
                    }
                }
                auto files = emu::rom_files(*emu_db_, *variant, object);
                if (!files) {
                    return problem(ErrorCode::internal);
                }
                if (files->empty()) {
                    return problem(object ? ErrorCode::version_gone : ErrorCode::not_found);
                }
                if (wanted == "files") {
                    emu::refresh_rom_files(*emu_db_, *files, now_());
                }
                app::DbLock::unlocked([&] { emu::skip_video(*files); });
                boost::json::array listing;
                for (const auto& f : *files) {
                    if (f.path.empty()) {
                        return problem(ErrorCode::not_found);
                    }
                    const auto version = f.version();
                    if (wanted == "files") {
                        listing.emplace_back(boost::json::object{
                            {"path", f.pkg_path},
                            {"size", f.size - f.skip},
                            {"version", version},
                            {"sha256", f.sha256 && f.skip == 0 ? crypto::to_hex(*f.sha256) : std::string()}});
                    } else if (wanted == version) {
                        infra::ChunkFile file;
                        const bool current = app::DbLock::unlocked([&] {
                            // Blokada zapisu do końca wysyłania: plik nie zmieni się po sprawdzeniu.
                            file.in = std::make_unique<std::ifstream>(f.path, std::ios::binary, _SH_DENYWR);
                            return *file.in && f.unchanged();
                        });
                        if (!current) {
                            return problem(ErrorCode::version_gone);  // klient pobierze spis od nowa
                        }
                        Response res{bhttp::status::ok, 11};
                        res.set(bhttp::field::accept_ranges, "bytes");
                        res.set(bhttp::field::content_type, "application/octet-stream");
                        res.set(bhttp::field::cache_control, "private, no-store");
                        return send_file(req, std::move(res), std::move(file), f.size - f.skip, stream,
                                         f.skip);
                    }
                }
                if (wanted != "files") {
                    return problem(ErrorCode::version_gone);
                }
                return json_response(bhttp::status::ok, boost::json::serialize(boost::json::object{
                                                            {"rom", *pkg}, {"files", std::move(listing)}}));
            }
            if (rom_state_ && api::package_kind_of(*pkg) == api::PackageKind::rom) {
                if (auto wait = rom_not_ready(rom_state_, *pkg)) {
                    return std::move(*wait);
                }
            }
            const auto hex = packages_->current_index(*pkg);
            if (!hex) {
                return problem(hex.error());
            }
            if (!*hex) {
                return problem(ErrorCode::not_found);
            }
            const std::string etag = "\"" + **hex + "\"";
            Response res{bhttp::status::ok, 11};
            res.set(bhttp::field::etag, etag);
            res.set("X-Es-Index-Sha256", **hex);
            res.set(bhttp::field::cache_control, "no-cache");
            if (etag_matches(req, etag)) {
                res.result(bhttp::status::not_modified);
                return res;
            }
            auto bytes = packages_->index_bytes(**hex);
            if (!bytes) {
                return problem(bytes.error());
            }
            res.set(bhttp::field::content_type, "application/json");
            res.body() = std::move(*bytes);
            return res;
        }
        case api::RouteId::getManifest: {
            const std::string_view sha = m->param("sha256").value_or("");
            auto bytes = packages_->manifest(sha, now_());
            if (!bytes) {
                return problem(bytes.error());
            }
            if (!*bytes) {
                return problem(ErrorCode::not_found);
            }
            const std::string etag = "\"" + std::string(sha) + "\"";
            Response res{bhttp::status::ok, 11};
            res.set(bhttp::field::etag, etag);
            res.set(bhttp::field::cache_control, "private, max-age=31536000, immutable");
            if (etag_matches(req, etag)) {
                res.result(bhttp::status::not_modified);
                return res;
            }
            res.set(bhttp::field::content_type, "application/json");
            res.body() = std::move(**bytes);
            return res;
        }
        case api::RouteId::getChunk: {
            const auto pkg = decode_once(m->param("pkg").value_or(""));
            if (!pkg) {
                return problem(ErrorCode::validation_failed, "pkg");
            }
            const std::string_view sha = m->param("sha256").value_or("");
            auto chunk = packages_->chunk(*pkg, m->param("index_sha256").value_or(""), sha, now_());
            if (!chunk) {
                return problem(chunk.error());
            }
            const std::uint64_t csize = chunk->file.csize;
            Response res{bhttp::status::ok, 11};
            res.set(bhttp::field::etag, "\"" + std::string(sha) + "\"");
            res.set(bhttp::field::cache_control, "private, max-age=31536000, immutable");
            res.set(bhttp::field::accept_ranges, "bytes");
            res.set("X-Es-Chunk-Comp", api::to_string(chunk->comp));
            res.set("X-Es-Chunk-Size", std::to_string(chunk->size));
            res.set(bhttp::field::content_type, "application/octet-stream");
            return send_file(req, std::move(res), std::move(chunk->file), csize, stream);
        }
        case api::RouteId::getClientRelease: {
            const auto release = infra::find_client_release(clients_dir_, m->param("platform").value_or(""));
            if (!release) {
                return problem(ErrorCode::not_found);
            }
            Response res = json_response(bhttp::status::ok, release->document);
            res.set(bhttp::field::cache_control, "no-cache");
            return res;
        }
        case api::RouteId::getClientFile: {
            const auto release = infra::find_client_release(clients_dir_, m->param("platform").value_or(""));
            infra::ChunkFile file;
            if (release) {
                file.in = std::make_unique<std::ifstream>(release->file, std::ios::binary);
            }
            if (!release || !*file.in) {
                return problem(ErrorCode::not_found);
            }
            Response res{bhttp::status::ok, 11};
            res.set(bhttp::field::etag, "\"" + release->sha256 + "\"");
            res.set(bhttp::field::cache_control, "no-cache");
            res.set(bhttp::field::accept_ranges, "bytes");
            res.set(bhttp::field::content_type, "application/octet-stream");
            return send_file(req, std::move(res), std::move(file), release->size, stream);
        }
        case api::RouteId::checkUpdates: {
            constexpr int kChecksPerMinute = 12;
            if (over_limit(updates_rate_[principal->device.id], now_(), kChecksPerMinute)) {
                return problem(ErrorCode::rate_limited);
            }
            const auto body = api::parse_update_check_request(req.body());
            if (!body) {
                return from_parse(body);
            }
            const auto res = packages_->check(*body);
            if (!res) {
                return problem(res.error());
            }
            return json_response(bhttp::status::ok, api::to_json(*res));
        }
        case api::RouteId::uploadPlaySessions: {
            const auto body = api::parse_play_sessions_request(req.body());
            if (!body) {
                return from_parse(body);
            }
            const auto accepted = auth_->record_play_sessions(*principal, body->sessions);
            if (!accepted) {
                return problem(api::make_problem(accepted.error()));
            }
            return json_response(bhttp::status::ok, api::to_json(api::PlaySessionsResponse{*accepted}));
        }
        case api::RouteId::listRuntimePackages: {
            if (emu_db_ == nullptr) {
                return problem(ErrorCode::not_found, "moduł emulacji nieaktywny");
            }
            if (!query.empty()) {
                return problem(ErrorCode::bad_request, "parametry zapytania niedozwolone");
            }
            const auto pkgs = emu::list_runtime_packages(*emu_db_);
            if (!pkgs) {
                return problem(ErrorCode::internal, pkgs.error());
            }
            return with_etag(req, api::to_json(*pkgs));
        }
        case api::RouteId::getGameRuntime: {
            if (emu_db_ == nullptr) {
                return problem(ErrorCode::not_found, "moduł emulacji nieaktywny");
            }
            const auto variant = parse_variant_query(query);
            if (!variant) {
                return variant.error();
            }
            const auto key = m->param("id");
            const auto gid = games_->resolve(key ? *key : std::string_view{});
            if (!gid) {
                return problem(gid.error());
            }
            if (!*gid) {
                return problem(ErrorCode::not_found);
            }
            return runtime_response(*emu_db_, principal->user.id, **gid, *key, *variant);
        }
        case api::RouteId::listSystemEmulators: {
            if (emu_db_ == nullptr) {
                return problem(ErrorCode::not_found, "moduł emulacji nieaktywny");
            }
            const auto list = emu::list_system_emulators(*emu_db_, principal->user.id);
            return list ? json_response(bhttp::status::ok, api::to_json(*list))
                        : problem(list.error().code, list.error().detail);
        }
        case api::RouteId::setGameEmulatorChoice:
        case api::RouteId::setSystemEmulatorChoice: {
            if (emu_db_ == nullptr) {
                return problem(ErrorCode::not_found, "moduł emulacji nieaktywny");
            }
            const auto body = api::parse_emulator_choice_request(req.body());
            if (!body) {
                return from_parse(body);
            }
            // Wybrany rdzeń, którego serwer jeszcze nie ma: pobranie od razu, przed zwykłą kolejką.
            const auto provision = [&] {
                if (!body->choice || !body->choice->core) {
                    return true;
                }
                const std::string& core = *body->choice->core;
                auto missing = emu_db_->prepare(
                    "SELECT 1 FROM libretro_snapshot WHERE name = ?1 AND active = 1 AND "
                    "(SELECT count(*) FROM package_versions WHERE state = 'current' AND package_id IN "
                    "('emu:retroarch:nightly', 'core:' || ?1 || ':nightly')) < 2");
                if (!missing || !missing->bind_text(1, core)) {
                    return false;
                }
                const auto row = missing->step();
                if (!row || !*row) {
                    return row.has_value();
                }
                const auto now = now_();
                return infra::JobStore(*emu_db_)
                    .enqueue(api::ServerJobKind::emu_check, "want:" + core, 1, now, now)
                    .has_value();
            };
            if (m->id == api::RouteId::setSystemEmulatorChoice) {
                const auto system = m->param("system_id");
                const auto saved = emu::set_system_emulator_choice(
                    *emu_db_, principal->user.id, system ? *system : std::string_view{}, body->choice);
                if (saved && !provision()) {
                    return problem(ErrorCode::internal);
                }
                return saved ? no_content() : problem(saved.error().code, saved.error().detail);
            }
            const auto key = m->param("id");
            const auto gid = games_->resolve(key ? *key : std::string_view{});
            if (!gid) {
                return problem(gid.error());
            }
            if (!*gid) {
                return problem(ErrorCode::not_found);
            }
            if (const auto saved =
                    emu::set_game_emulator_choice(*emu_db_, principal->user.id, **gid, body->choice);
                !saved) {
                return problem(saved.error().code, saved.error().detail);
            }
            if (!provision()) {
                return problem(ErrorCode::internal);
            }
            return runtime_response(*emu_db_, principal->user.id, **gid, *key, std::nullopt);
        }
        case api::RouteId::setGameVariantChoice: {
            if (emu_db_ == nullptr) {
                return problem(ErrorCode::not_found, "moduł emulacji nieaktywny");
            }
            const auto key = m->param("id");
            const auto gid = games_->resolve(key ? *key : std::string_view{});
            if (!gid) {
                return problem(gid.error());
            }
            if (!*gid) {
                return problem(ErrorCode::not_found);
            }
            boost::system::error_code ec;
            const auto parsed = boost::json::parse(req.body(), ec);
            if (ec) {
                return problem(ErrorCode::bad_request, "zły JSON");
            }
            if (!parsed.is_object()) {
                return problem(ErrorCode::validation_failed, "body");
            }
            const auto& obj = parsed.as_object();
            const auto* v = obj.if_contains("variant_id");
            if (v == nullptr || obj.size() != 1) {
                return problem(ErrorCode::validation_failed, "variant_id");
            }
            std::optional<std::int64_t> choice;
            if (!v->is_null()) {
                if (!v->is_int64() || v->as_int64() < 1 || v->as_int64() > api::kMaxId) {
                    return problem(ErrorCode::validation_failed, "variant_id");
                }
                choice = v->as_int64();
            }
            const auto res = emu::set_game_variant_choice(*emu_db_, principal->user.id, **gid, choice);
            if (!res) {
                const bool missing_game = res.error().find("gra nie istnieje") != std::string::npos;
                return problem(missing_game ? ErrorCode::not_found : ErrorCode::validation_failed,
                               res.error());
            }
            return runtime_response(*emu_db_, principal->user.id, **gid, *key, std::nullopt);
        }
        case api::RouteId::getMyPreferences: {
            if (emu_db_ == nullptr) {
                return problem(ErrorCode::not_found, "moduł emulacji nieaktywny");
            }
            const auto prefs = emu::get_user_emu_prefs(*emu_db_, principal->user.id);
            if (!prefs) {
                return problem(ErrorCode::internal, prefs.error());
            }
            return json_response(bhttp::status::ok, api::to_json(*prefs));
        }
        case api::RouteId::putMyPreferences: {
            if (emu_db_ == nullptr) {
                return problem(ErrorCode::not_found, "moduł emulacji nieaktywny");
            }
            auto prefs = api::parse_account_preferences(req.body());
            if (!prefs) {
                return from_parse(prefs);
            }
            const auto res = emu::put_user_emu_prefs(*emu_db_, principal->user.id, *prefs);
            if (!res) {
                return problem(ErrorCode::internal, res.error());
            }
            prefs->saved = true;
            return json_response(bhttp::status::ok, api::to_json(*prefs));
        }
        default:
            // Trasy kolejnych ścieżek (biblioteka, pakiety, media...) jeszcze nie istnieją.
            return problem(ErrorCode::not_found, "trasa niedostępna w tej wersji serwera");
    }
}

// ------------------------------------------------------------------------------------------ panel lokalny

namespace {

Response created(std::string body) {
    Response res = json_response(bhttp::status::created, std::move(body));
    return res;
}

// `user_id=N&state=x` (`GET /admin/devices`); inny parametr → 400, zła wartość → 422.
struct DeviceQuery {
    std::optional<std::int64_t> user_id;
    std::optional<api::DeviceState> state;
};

std::expected<DeviceQuery, Response> parse_device_query(std::string_view query) {
    DeviceQuery q;
    while (!query.empty()) {
        const std::size_t amp = query.find('&');
        const std::string_view pair = query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
        const std::size_t eq = pair.find('=');
        const std::string_view key = pair.substr(0, eq);
        const std::string_view value =
            eq == std::string_view::npos ? std::string_view{} : pair.substr(eq + 1);
        if (key == "user_id") {
            q.user_id = parse_id(value);
            if (!q.user_id) {
                return std::unexpected(problem(ErrorCode::validation_failed, "user_id"));
            }
        } else if (key == "state") {
            q.state = api::parse<api::DeviceState>(value);
            if (!q.state) {
                return std::unexpected(problem(ErrorCode::validation_failed, "state"));
            }
        } else {
            return std::unexpected(problem(ErrorCode::bad_request, "nieznany parametr"));
        }
    }
    return q;
}

// `state=…&kind=…` (`GET /admin/jobs`); inny parametr → 400, zła wartość → 422.
struct JobQuery {
    std::optional<api::ServerJobState> state;
    std::optional<api::ServerJobKind> kind;
};

std::expected<JobQuery, Response> parse_job_query(std::string_view query) {
    JobQuery q;
    while (!query.empty()) {
        const std::size_t amp = query.find('&');
        const std::string_view pair = query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
        const std::size_t eq = pair.find('=');
        const std::string_view key = pair.substr(0, eq);
        const std::string_view value =
            eq == std::string_view::npos ? std::string_view{} : pair.substr(eq + 1);
        if (key == "state") {
            q.state = api::parse<api::ServerJobState>(value);
            if (!q.state) {
                return std::unexpected(problem(ErrorCode::validation_failed, "state"));
            }
        } else if (key == "kind") {
            q.kind = api::parse<api::ServerJobKind>(value);
            if (!q.kind) {
                return std::unexpected(problem(ErrorCode::validation_failed, "kind"));
            }
        } else {
            return std::unexpected(problem(ErrorCode::bad_request, "nieznany parametr"));
        }
    }
    return q;
}

// `cancel_queued=1&kind=…` (`DELETE /admin/jobs`); inny parametr → 400, zła wartość → 422.
struct PurgeQuery {
    bool cancel_queued = false;
    std::optional<api::ServerJobKind> kind;
};

std::expected<PurgeQuery, Response> parse_purge_query(std::string_view query) {
    PurgeQuery q;
    while (!query.empty()) {
        const std::size_t amp = query.find('&');
        const std::string_view pair = query.substr(0, amp);
        query = amp == std::string_view::npos ? std::string_view{} : query.substr(amp + 1);
        const std::size_t eq = pair.find('=');
        const std::string_view key = pair.substr(0, eq);
        const std::string_view value =
            eq == std::string_view::npos ? std::string_view{} : pair.substr(eq + 1);
        if (key == "cancel_queued") {
            if (value == "1" || value == "true") {
                q.cancel_queued = true;
            } else if (value == "0" || value == "false") {
                q.cancel_queued = false;
            } else {
                return std::unexpected(problem(ErrorCode::validation_failed, "cancel_queued"));
            }
        } else if (key == "kind") {
            q.kind = api::parse<api::ServerJobKind>(value);
            if (!q.kind) {
                return std::unexpected(problem(ErrorCode::validation_failed, "kind"));
            }
        } else {
            return std::unexpected(problem(ErrorCode::bad_request, "nieznany parametr"));
        }
    }
    return q;
}

template <class T, class F>
Response reply(const app::AdminResult<T>& r, F&& ok) {
    return r ? std::forward<F>(ok)(*r) : problem(r.error());
}

Response reply_void(const app::AdminResult<void>& r) {
    return r ? no_content() : problem(r.error());
}

}  // namespace

Response AdminDispatcher::handle(const Request& req, std::string_view actor) {
    constexpr std::string_view kPrefix = "/api/v1/admin/";
    const std::string_view target = req.target();
    const std::size_t question = target.find('?');
    const std::string_view path = target.substr(0, question);
    const std::string_view query =
        question == std::string_view::npos ? std::string_view{} : target.substr(question + 1);
    if (!path.starts_with(kPrefix)) {
        return problem(ErrorCode::not_found);
    }
    std::vector<std::string_view> seg;
    for (std::string_view rest = path.substr(kPrefix.size());;) {
        const std::size_t slash = rest.find('/');
        seg.push_back(rest.substr(0, slash));
        if (slash == std::string_view::npos) {
            break;
        }
        rest = rest.substr(slash + 1);
    }
    const bhttp::verb verb = req.method();
    const auto is = [&](bhttp::verb v, std::initializer_list<std::string_view> pattern) {
        if (v != verb || pattern.size() != seg.size()) {
            return false;
        }
        std::size_t i = 0;
        for (const std::string_view p : pattern) {
            if (p != "*" && p != seg[i]) {
                return false;
            }
            ++i;
        }
        return true;
    };
    // Limit treści z kontraktu (x-es-max-body) i JSON dla treści niepustej.
    const auto body_ok = [&](std::size_t max) -> std::optional<Response> {
        if (req.body().size() > max) {
            return problem(ErrorCode::limit_exceeded);
        }
        if (!req.body().empty()) {
            const auto ct = req.find(bhttp::field::content_type);
            if (ct == req.end() || !is_json(ct->value())) {
                return unsupported_media();
            }
        }
        return std::nullopt;
    };
    const auto id_at = [&](std::size_t i) { return parse_id(seg[i]); };
    if (!query.empty() && !is(bhttp::verb::get, {"devices"}) && !is(bhttp::verb::get, {"jobs"}) &&
        !is(bhttp::verb::delete_, {"jobs"})) {
        return problem(ErrorCode::bad_request, "parametry zapytania niedozwolone");
    }

    if (is(bhttp::verb::get, {"users"})) {
        return reply(admin_->users(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::post, {"users"})) {
        if (auto bad = body_ok(4096)) {
            return std::move(*bad);
        }
        const auto body = api::parse_admin_user_create(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply(admin_->create_user(*body, actor),
                     [](const auto& v) { return created(api::to_json(v)); });
    }
    if (is(bhttp::verb::patch, {"users", "*"}) || is(bhttp::verb::delete_, {"users", "*"})) {
        const auto id = id_at(1);
        if (!id) {
            return problem(ErrorCode::validation_failed, "user_id");
        }
        if (verb == bhttp::verb::delete_) {
            return reply_void(admin_->delete_user(*id, actor));
        }
        if (auto bad = body_ok(4096)) {
            return std::move(*bad);
        }
        const auto body = api::parse_admin_user_patch(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply(admin_->patch_user(*id, *body, actor),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::get, {"enroll-codes"})) {
        return reply(admin_->enroll_codes(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::post, {"enroll-codes"})) {
        if (auto bad = body_ok(1024)) {
            return std::move(*bad);
        }
        const auto body = api::parse_enroll_code_create(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply(admin_->create_enroll_code(*body, actor),
                     [](const auto& v) { return created(api::to_json(v)); });
    }
    if (is(bhttp::verb::delete_, {"enroll-codes", "*"})) {
        const auto id = id_at(1);
        return id ? reply_void(admin_->revoke_enroll_code(*id, actor))
                  : problem(ErrorCode::validation_failed, "code_id");
    }
    if (portal_ != nullptr && is(bhttp::verb::get, {"web"})) {
        return reply(portal_->admin_state(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (portal_ != nullptr && is(bhttp::verb::post, {"web", "invites"})) {
        if (auto bad = body_ok(1024)) {
            return std::move(*bad);
        }
        const auto body = api::parse_web_invite_create(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply(portal_->invite(*body, actor), [](const auto& v) { return created(api::to_json(v)); });
    }
    if (portal_ != nullptr && is(bhttp::verb::delete_, {"web", "invites", "*"})) {
        const auto id = id_at(2);
        return id ? reply_void(portal_->delete_invite(*id, actor))
                  : problem(ErrorCode::validation_failed, "invite_id");
    }
    if (portal_ != nullptr && is(bhttp::verb::delete_, {"web", "links", "*"})) {
        const auto id = id_at(2);
        return id ? reply_void(portal_->unlink(*id, actor))
                  : problem(ErrorCode::validation_failed, "user_id");
    }
    if (is(bhttp::verb::get, {"unused"})) {
        return reply(admin_->unused(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::post, {"unused", "delete"})) {
        if (auto bad = body_ok(0)) {
            return std::move(*bad);
        }
        return reply_void(admin_->delete_unused(actor));
    }
    if (is(bhttp::verb::get, {"backup"})) {
        return reply(admin_->backup(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::post, {"backup"})) {
        if (auto bad = body_ok(0)) {
            return std::move(*bad);
        }
        return reply_void(admin_->run_backup(actor));
    }
    if (is(bhttp::verb::put, {"backup", "folder"})) {
        if (auto bad = body_ok(4096)) {
            return std::move(*bad);
        }
        const auto body = api::parse_gog_extras_folder(req.body());  // ta sama treść: {"path": ... | null}
        if (!body) {
            return from_parse(body);
        }
        return reply_void(admin_->set_backup_folder(*body, actor));
    }
    if (is(bhttp::verb::get, {"enroll-requests"})) {
        return reply(admin_->enroll_requests(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::post, {"enroll-requests", "*", "decision"})) {
        const auto id = id_at(1);
        if (!id) {
            return problem(ErrorCode::validation_failed, "request_id");
        }
        if (auto bad = body_ok(256)) {
            return std::move(*bad);
        }
        const auto body = api::parse_enroll_decision(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply_void(admin_->decide(*id, body->allow, actor));
    }
    if (is(bhttp::verb::get, {"devices"})) {
        const auto q = parse_device_query(query);
        if (!q) {
            return q.error();
        }
        return reply(admin_->devices(q->user_id, q->state),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::delete_, {"devices", "*"})) {
        const auto id = id_at(1);
        return id ? reply_void(admin_->revoke_device(*id, actor))
                  : problem(ErrorCode::validation_failed, "device_id");
    }
    if (gog_ != nullptr && is(bhttp::verb::post, {"gog", "login", "start"})) {
        if (auto bad = body_ok(0)) {
            return std::move(*bad);
        }
        return reply(gog_->start(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (gog_ != nullptr && is(bhttp::verb::post, {"gog", "login", "finish"})) {
        if (auto bad = body_ok(8192)) {
            return std::move(*bad);
        }
        // Treść (kod logowania) nie trafia do logów ani `audit_log`.
        const auto body = api::parse_gog_login_finish(req.body());
        if (!body) {
            return from_parse(body);
        }
        if (auto r = gog_->finish(*body, actor); !r) {
            return problem(r.error());
        }
        return reply(gog_->status(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (gog_ != nullptr && is(bhttp::verb::get, {"gog", "status"})) {
        return reply(gog_->status(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (sync_ != nullptr && is(bhttp::verb::post, {"gog", "sync"})) {
        if (auto bad = body_ok(32768)) {
            return std::move(*bad);
        }
        const auto body = api::parse_gog_sync_request(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply(sync_->sync(*body),
                     [](const auto& v) { return json_response(bhttp::status::accepted, api::to_json(v)); });
    }
    if (gog_ != nullptr && is(bhttp::verb::delete_, {"gog", "account"})) {
        return reply_void(sync_ != nullptr ? sync_->disconnect(actor) : gog_->disconnect(actor));
    }
    if (verify_ != nullptr && is(bhttp::verb::get, {"gog", "verify"})) {
        if (sync_ != nullptr && !sync_->ingest_ready()) {
            return problem(ErrorCode::not_found, "brak magazynu GOG");  // panel: „powstanie przy POBIERZ”
        }
        return reply(verify_->status(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::get, {"gog", "games"})) {
        return reply(admin_->gog_games(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    // Logo gry dla dolnej belki panelu (5c-27): bajty obrazu z magazynu grafik.
    if (media_ != nullptr && is(bhttp::verb::get, {"gog", "games", "*", "logo"})) {
        const std::string_view pid = seg[2];
        if (pid.empty() || pid.size() > 20 ||
            !std::ranges::all_of(pid, [](char c) { return c >= '0' && c <= '9'; })) {
            return problem(ErrorCode::validation_failed, "product_id");
        }
        const auto file = media_->gog_logo(pid);
        if (!file) {
            return problem(file.error());
        }
        if (!*file) {
            return problem(ErrorCode::not_found);
        }
        auto bytes = media_->read(**file);
        if (!bytes) {
            return problem(bytes.error());
        }
        Response res{bhttp::status::ok, 11};
        res.set(bhttp::field::content_type, (*file)->mime);
        res.set("X-Content-Type-Options", "nosniff");
        res.body() = std::move(*bytes);
        return res;
    }
    if (sync_ != nullptr && is(bhttp::verb::post, {"gog", "games", "*", "*"})) {
        using A = gog::GogSync::GameAction;
        const std::string_view pid = seg[2];
        const std::string_view name = seg[3];
        const std::optional<A> action = name == "download" ? std::optional(A::download)
                                        : name == "check"  ? std::optional(A::check)
                                        : name == "repair" ? std::optional(A::repair)
                                        : name == "delete" ? std::optional(A::remove)
                                                           : std::nullopt;
        if (pid.empty() || pid.size() > 20 ||
            !std::ranges::all_of(pid, [](char c) { return c >= '0' && c <= '9'; })) {
            return problem(ErrorCode::validation_failed, "product_id");
        }
        if (!action) {
            return problem(ErrorCode::validation_failed, "action");
        }
        if (!req.body().empty()) {
            return problem(ErrorCode::limit_exceeded);  // x-es-max-body: 0
        }
        auto done = sync_->game_action(pid, *action);
        if (!done && done.error() == ErrorCode::conflict) {
            return problem(
                ErrorCode::conflict,
                !sync_->ingest_ready()
                    ? "brak magazynu GOG: trwa przejęcie archiwum GogGui albo nie można go utworzyć"
                : *action == A::repair ? "gra nie jest pobrana"
                                       : "trwa pobieranie gry: najpierw je anuluj");
        }
        if (done && *action == A::remove) {
            return no_content();
        }
        return reply(done,
                     [](const auto& v) { return json_response(bhttp::status::accepted, api::to_json(v)); });
    }
    if (is(bhttp::verb::get, {"gog", "extras"})) {
        return reply(admin_->gog_extras(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::put, {"gog", "games", "*", "extras", "*"})) {
        const auto digits = [](std::string_view s) {
            return !s.empty() && s.size() <= 20 &&
                   std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
        };
        if (!digits(seg[2])) {
            return problem(ErrorCode::validation_failed, "product_id");
        }
        if (!digits(seg[4])) {
            return problem(ErrorCode::validation_failed, "extra_id");
        }
        if (auto bad = body_ok(4096)) {
            return std::move(*bad);
        }
        const auto body = api::parse_gog_extra_decision(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply_void(admin_->set_gog_extra_decision(seg[2], seg[4], *body, actor));
    }
    if (is(bhttp::verb::get, {"gog", "extras-folder"})) {
        return reply(admin_->gog_extras_folder(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::put, {"gog", "extras-folder"})) {
        if (auto bad = body_ok(4096)) {
            return std::move(*bad);
        }
        const auto body = api::parse_gog_extras_folder(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply(admin_->set_gog_extras_folder(*body, actor),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::get, {"library-roots"})) {
        return reply(admin_->library_roots(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::post, {"server", "reload"})) {
        if (!on_reload_) {
            return problem(ErrorCode::not_found);
        }
        auto res = on_reload_();
        if (!res) {
            return problem(ErrorCode::validation_failed, res.error());
        }
        return json_response(bhttp::status::ok,
                             boost::json::serialize(boost::json::object{{"message", *res}}));
    }
    if (listen_ && is(bhttp::verb::get, {"server", "listen"})) {
        return json_response(bhttp::status::ok, api::to_json(listen_()));
    }
    if (set_listen_ && is(bhttp::verb::put, {"server", "listen"})) {
        if (auto bad = body_ok(1024)) {
            return std::move(*bad);
        }
        const auto body = api::parse_server_listen_change(req.body());
        if (!body) {
            return from_parse(body);
        }
        if (auto r = set_listen_(*body); !r) {
            return problem(ErrorCode::validation_failed, r.error());
        }
        const auto logged = admin_->listen_changed(actor);
        return logged ? json_response(bhttp::status::ok, api::to_json(listen_())) : problem(logged.error());
    }
    if (update_ && is(bhttp::verb::get, {"server", "update"})) {
        return json_response(bhttp::status::ok, api::to_json(update_()));
    }
    if (install_update_ && is(bhttp::verb::post, {"server", "update"})) {
        if (!req.body().empty()) {
            return problem(ErrorCode::limit_exceeded);  // x-es-max-body: 0
        }
        if (auto logged = admin_->update_requested(actor); !logged) {
            return problem(logged.error());
        }
        if (auto r = install_update_(); !r) {
            return problem(ErrorCode::conflict, r.error());
        }
        return json_response(bhttp::status::accepted, R"({"status":"updating"})");
    }
    if (is(bhttp::verb::post, {"server", "restart"})) {
        if (!on_restart_) {
            return problem(ErrorCode::not_found);
        }
        on_restart_();
        return json_response(bhttp::status::accepted, R"({"status":"restarting"})");
    }
    if (is(bhttp::verb::post, {"library-roots"})) {
        if (auto bad = body_ok(4096)) {
            return std::move(*bad);
        }
        const auto body = api::parse_library_root_create(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply(admin_->create_library_root(*body, actor),
                     [](const auto& v) { return created(api::to_json(v)); });
    }
    const bool forget_missing = is(bhttp::verb::post, {"library-roots", "*", "forget-missing"});
    if (forget_missing || is(bhttp::verb::post, {"library-roots", "*", "scan"})) {
        if (!req.body().empty()) {
            return problem(ErrorCode::limit_exceeded);  // x-es-max-body: 0
        }
        const auto id = id_at(1);
        return id ? reply(
                        admin_->scan_library_root(*id, actor, forget_missing),
                        [](const auto& v) { return json_response(bhttp::status::accepted, api::to_json(v)); })
                  : problem(ErrorCode::validation_failed, "root_id");
    }
    if (is(bhttp::verb::delete_, {"library-roots", "*"})) {
        const auto id = id_at(1);
        return id ? reply_void(admin_->delete_library_root(*id, actor))
                  : problem(ErrorCode::validation_failed, "root_id");
    }
    if (is(bhttp::verb::get, {"secrets"})) {
        return reply(admin_->secrets(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::put, {"secrets", "*"}) || is(bhttp::verb::delete_, {"secrets", "*"})) {
        const auto name = api::parse<api::SecretName>(seg[1]);
        if (!name) {
            return problem(ErrorCode::not_found);  // tokenów GOG i nieznanych nazw nie ma na liście
        }
        if (verb == bhttp::verb::delete_) {
            return reply_void(admin_->delete_secret(*name, actor));
        }
        if (auto bad = body_ok(8192)) {
            return std::move(*bad);
        }
        auto body = api::parse_secret_put(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply_void(admin_->put_secret(*name, std::move(body->value), actor));
    }
    if (emulators_ != nullptr && is(bhttp::verb::get, {"emulators"})) {
        return reply(emulators_->list(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (emulators_ != nullptr && is(bhttp::verb::get, {"systems", "emulators"})) {
        return reply(emulators_->systems(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (emulators_ != nullptr && is(bhttp::verb::post, {"systems", "*", "scan"})) {
        if (auto bad = body_ok(0)) {
            return std::move(*bad);
        }
        return reply_void(emulators_->scan(seg[1], actor));
    }
    if (emulators_ != nullptr && is(bhttp::verb::put, {"systems", "*", "emulator"})) {
        if (auto bad = body_ok(1024)) {
            return std::move(*bad);
        }
        const auto body = api::parse_emulator_choice_request(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply_void(emulators_->set_default(seg[1], body->choice, actor));
    }
    if (emulators_ != nullptr && is(bhttp::verb::get, {"bios"})) {
        return reply(emulators_->bios(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (emulators_ != nullptr && is(bhttp::verb::put, {"bios", "folder"})) {
        if (auto bad = body_ok(4096)) {
            return std::move(*bad);
        }
        const auto body = api::parse_gog_extras_folder(req.body());  // ta sama treść: {"path": ... | null}
        if (!body) {
            return from_parse(body);
        }
        return reply_void(emulators_->set_bios(*body, actor));
    }
    if (emulators_ != nullptr && is(bhttp::verb::post, {"emulators", "cores", "*", "update"})) {
        if (auto bad = body_ok(0)) {
            return std::move(*bad);
        }
        return reply_void(emulators_->update_core(seg[2], actor));
    }
    if (emulators_ != nullptr && is(bhttp::verb::post, {"emulators", "*", "releases", "*", "*"})) {
        const auto id = id_at(3);
        if (!id) {
            return problem(ErrorCode::validation_failed, "release_id");
        }
        const bool approve = seg[4] == "approve";
        if (auto bad = body_ok(approve ? 1024 : 0)) {
            return std::move(*bad);
        }
        if (approve) {
            const auto body = api::parse_release_approve(req.body());
            if (!body) {
                return from_parse(body);
            }
            return reply_void(emulators_->approve(seg[1], *id, *body, actor));
        }
        if (seg[4] == "reject") {
            return reply_void(emulators_->reject(seg[1], *id, actor));
        }
        if (seg[4] == "revoke") {
            return reply_void(emulators_->revoke(seg[1], *id, actor));
        }
        return problem(ErrorCode::not_found);
    }
    if (is(bhttp::verb::get, {"jobs"})) {
        const auto q = parse_job_query(query);
        if (!q) {
            return q.error();
        }
        return reply(admin_->jobs(q->state, q->kind),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::post, {"jobs"})) {
        if (auto bad = body_ok(1024)) {
            return std::move(*bad);
        }
        const auto body = api::parse_job_create(req.body());
        if (!body) {
            return from_parse(body);
        }
        return reply(admin_->start_job(*body, actor), [](const app::JobStarted& v) {
            return json_response(v.created ? bhttp::status::accepted : bhttp::status::ok,
                                 api::to_json(v.job));
        });
    }
    if (is(bhttp::verb::delete_, {"jobs"})) {
        const auto q = parse_purge_query(query);
        if (!q) {
            return q.error();
        }
        return reply_void(admin_->purge_jobs(q->cancel_queued, q->kind, actor));
    }
    if (is(bhttp::verb::get, {"jobs", "*"})) {
        const auto id = id_at(1);
        return id ? reply(admin_->job(*id),
                          [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); })
                  : problem(ErrorCode::validation_failed, "job_id");
    }
    if (is(bhttp::verb::post, {"jobs", "*", "*"})) {
        const auto id = id_at(1);
        const auto action = api::parse<api::ServerJobAction>(seg[2]);
        if (!id || !action) {
            return problem(ErrorCode::validation_failed, id ? "action" : "job_id");
        }
        if (!req.body().empty()) {
            return problem(ErrorCode::limit_exceeded);  // x-es-max-body: 0
        }
        return reply(admin_->job_action(*id, *action, actor),
                     [](const auto& v) { return json_response(bhttp::status::accepted, api::to_json(v)); });
    }
    if (is(bhttp::verb::get, {"settings"})) {
        return reply(admin_->settings(),
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    if (is(bhttp::verb::patch, {"settings"})) {
        if (auto bad = body_ok(8192)) {
            return std::move(*bad);
        }
        const auto body = api::parse_settings_patch(req.body());
        if (!body) {
            return from_parse(body);
        }
        auto patched = admin_->patch_settings(*body, actor);
        if (patched && sync_ != nullptr && body->changes.contains("gog.auto_download")) {
            // Szerszy tryb działa od razu, nie dopiero przy następnym sprawdzeniu buildów.
            if (auto r = sync_->apply_auto_download(); !r) {
                return problem(ErrorCode::internal);
            }
        }
        return reply(patched,
                     [](const auto& v) { return json_response(bhttp::status::ok, api::to_json(v)); });
    }
    return problem(ErrorCode::not_found);
}

}  // namespace es::srv::http
