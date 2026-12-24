#include "es/srv/gog/gog_api.hpp"

#include "es/srv/app/db_lock.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>

namespace es::srv::gog {
namespace {

namespace json = boost::json;

bool digits(std::string_view s, std::size_t max) noexcept {
    return !s.empty() && s.size() <= max &&
           std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}

// Identyfikator GOG jako liczba albo tekst cyfr (T-54: tylko `^[0-9]{1,20}$`).
std::optional<std::string> id_of(const json::value* v) {
    if (v == nullptr) {
        return std::nullopt;
    }
    if (const auto* n = v->if_int64(); n != nullptr && *n > 0) {
        return std::to_string(*n);
    }
    if (const auto* u = v->if_uint64(); u != nullptr && *u > 0) {
        return std::to_string(*u);
    }
    if (const auto* s = v->if_string(); s != nullptr && digits(*s, 20)) {
        return std::string(*s);
    }
    return std::nullopt;
}

// Tekst do bazy: ≤ `max` bajtów, bez znaków sterujących.
std::optional<std::string> text_of(const json::value* v, std::size_t max) {
    const json::string* s = v == nullptr ? nullptr : v->if_string();
    if (s == nullptr || s->empty() || s->size() > max ||
        std::ranges::any_of(*s, [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; })) {
        return std::nullopt;
    }
    return std::string(*s);
}

// HTML opisu: ≤ 1 MiB, znaki sterujące poza \t \n \r odrzucane (sanityzator czyta resztę).
std::optional<std::string> html_of(const json::value* v) {
    const json::string* s = v == nullptr ? nullptr : v->if_string();
    if (s == nullptr || s->empty() || s->size() > (std::size_t{1} << 20U) ||
        std::ranges::any_of(*s, [](char c) {
            const auto u = static_cast<unsigned char>(c);
            return (u < 0x20 && c != '\t' && c != '\n' && c != '\r') || u == 0x7F;
        })) {
        return std::nullopt;
    }
    return std::string(*s);
}

bool known_locale(std::string_view locale) noexcept {
    return std::ranges::any_of(kDescriptionLocales, [&](const auto& l) { return l.first == locale; });
}

// „2023-05-15T13:12:47+0000” → ms od epoki. shortcut: przesunięcie strefy pomijane (GOG podaje +0000),
// uwzględnić, gdy pojawi się inne.
std::optional<std::int64_t> time_of(const json::value* v) {
    const json::string* s = v == nullptr ? nullptr : v->if_string();
    if (s == nullptr || s->size() < 19 || (*s)[4] != '-' || (*s)[7] != '-' || (*s)[10] != 'T' ||
        (*s)[13] != ':' || (*s)[16] != ':') {
        return std::nullopt;
    }
    const auto num = [&](std::size_t at, std::size_t len) -> int {
        int out = -1;
        const char* b = s->data() + at;
        if (const auto r = std::from_chars(b, b + len, out); r.ec != std::errc{} || r.ptr != b + len) {
            return -1;
        }
        return out;
    };
    const int y = num(0, 4);
    const int mo = num(5, 2);
    const int d = num(8, 2);
    const int h = num(11, 2);
    const int mi = num(14, 2);
    const int se = num(17, 2);
    const std::chrono::year_month_day ymd{std::chrono::year{y}, std::chrono::month{static_cast<unsigned>(mo)},
                                          std::chrono::day{static_cast<unsigned>(d)}};
    if (y < 0 || mo < 0 || d < 0 || !ymd.ok() || h < 0 || h > 23 || mi < 0 || mi > 59 || se < 0 || se > 60) {
        return std::nullopt;
    }
    const std::int64_t days = std::chrono::sys_days{ymd}.time_since_epoch().count();
    return ((days * 24 + h) * 60 + mi) * 60'000 + std::int64_t{se} * 1000;
}

std::optional<json::value> body_of(const net::Response& r) {
    if (r.body().size() > GogApi::kMaxResponse) {
        return std::nullopt;
    }
    boost::system::error_code ec;
    json::value v = json::parse(r.body(), ec);
    return ec ? std::nullopt : std::optional<json::value>(std::move(v));
}

}  // namespace

GogResult<net::Response> GogApi::get(const std::string& url) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        auto token = auth_->access_token();
        if (!token) {
            return std::unexpected(token.error());
        }
        net::PublicRequest req;
        req.url = url;
        req.headers.emplace_back("Authorization", "Bearer " + std::string(token->reveal()));
        req.headers.emplace_back("Accept", "application/json");
        auto res = app::DbLock::unlocked([&] { return transport_(req); });
        if (!res) {
            return std::unexpected(api::ErrorCode::upstream_unavailable);
        }
        if (res->result_int() != 401) {
            return std::move(*res);
        }
        auth_->expire(*token);  // następne `access_token()` odświeży token
    }
    return std::unexpected(auth_->require_auth("GOG odrzucił token dostępu").error());
}

GogResult<std::vector<std::string>> GogApi::owned() {
    auto res = get("https://embed.gog.com/user/data/games");
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    const json::value* list = o == nullptr ? nullptr : o->if_contains("owned");
    const json::array* arr = list == nullptr ? nullptr : list->if_array();
    if (arr == nullptr || arr->size() > kMaxOwned) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    std::vector<std::string> out;
    out.reserve(arr->size());
    for (const json::value& e : *arr) {
        auto id = id_of(&e);
        if (!id) {
            return std::unexpected(api::ErrorCode::unsupported_format);
        }
        out.push_back(std::move(*id));
    }
    std::ranges::sort(out);
    const auto dup = std::ranges::unique(out);
    out.erase(dup.begin(), dup.end());
    return out;
}

GogResult<std::optional<GogProductInfo>> GogApi::product(std::string_view product_id) {
    if (!digits(product_id, 20)) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    auto res = get("https://api.gog.com/products/" + std::string(product_id) + "?expand=expanded_dlcs");
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result_int() == 404) {
        return std::optional<GogProductInfo>{};
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    if (o == nullptr) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    GogProductInfo out;
    const auto type = text_of(o->if_contains("game_type"), 32);
    out.kind = type && (*type == "game" || *type == "dlc" || *type == "pack") ? *type : "other";
    out.title = text_of(o->if_contains("title"), 512);
    if (auto slug = text_of(o->if_contains("slug"), 121); slug && safe_slug(*slug)) {
        out.slug = std::move(slug);
    }
    // Logo produktu (GogGui): `//images-N.gog-statics.com/<nazwa>` — ta sama nazwa jest pod jednym hostem.
    if (const json::value* im = o->if_contains("images"); im != nullptr && im->is_object()) {
        for (const char* key : {"logo2x", "logo"}) {
            const std::string href = text_of(im->as_object().if_contains(key), 4096).value_or("");
            const std::size_t at = href.find(".gog-statics.com/");
            if (at == std::string::npos ||
                !(href.starts_with("//images") || href.starts_with("https://images"))) {
                continue;
            }
            std::string url = "https://images.gog-statics.com/" + href.substr(at + 17);
            if (gog_image_url(url)) {
                out.logo = std::move(url);
                break;
            }
        }
    }
    // DLC gry: `expanded_dlcs` (z `expand`) albo `dlcs.products`.
    const json::array* dlcs = nullptr;
    if (const json::value* e = o->if_contains("expanded_dlcs"); e != nullptr) {
        dlcs = e->if_array();
    }
    if (dlcs == nullptr) {
        const json::value* d = o->if_contains("dlcs");
        const json::object* dobj = d == nullptr ? nullptr : d->if_object();
        const json::value* p = dobj == nullptr ? nullptr : dobj->if_contains("products");
        dlcs = p == nullptr ? nullptr : p->if_array();
    }
    if (dlcs != nullptr) {
        if (dlcs->size() > kMaxDlcs) {
            return std::unexpected(api::ErrorCode::unsupported_format);
        }
        for (const json::value& e : *dlcs) {
            const json::object* d = e.if_object();
            if (auto id = id_of(d == nullptr ? nullptr : d->if_contains("id"))) {
                out.dlc_ids.push_back(std::move(*id));
            }
        }
    }
    return std::optional<GogProductInfo>{std::move(out)};
}

namespace {

std::optional<std::uint64_t> u64_of(const json::value* v) {
    if (v == nullptr) {
        return std::nullopt;
    }
    if (v->is_uint64()) {
        return v->get_uint64();
    }
    if (v->is_int64() && v->get_int64() >= 0) {
        return static_cast<std::uint64_t>(v->get_int64());
    }
    return std::nullopt;
}

// Adres `https://<host>/…` bez znaków sterujących, spacji i `\`; host z `allowed_prefix`, gdy podany.
bool plain_https(std::string_view url, std::string_view allowed_prefix) {
    return url.starts_with(allowed_prefix) && url.starts_with("https://") && url.size() <= 4096 &&
           std::ranges::none_of(
               url, [](char c) { return static_cast<unsigned char>(c) <= 0x20 || c == '\\' || c == 0x7f; });
}

}  // namespace

GogResult<std::optional<GogDescription>> GogApi::description(std::string_view product_id,
                                                             std::string_view locale) {
    if (!digits(product_id, 20) || !known_locale(locale)) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    auto res = get("https://api.gog.com/products/" + std::string(product_id) +
                   "?expand=description&locale=" + std::string(locale));
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result_int() == 404) {
        return std::nullopt;
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    if (o == nullptr) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    GogDescription out;
    if (const json::value* d = o->if_contains("description"); d != nullptr && d->is_object()) {
        out.lead = html_of(d->get_object().if_contains("lead"));
        out.full = html_of(d->get_object().if_contains("full"));
        out.whats_cool = html_of(d->get_object().if_contains("whats_cool_about_it"));
    }
    return out;
}

GogResult<std::optional<std::string>> GogApi::description_v2(std::string_view product_id,
                                                             std::string_view locale) {
    if (!digits(product_id, 20) || !known_locale(locale)) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    auto res =
        get("https://api.gog.com/v2/games/" + std::string(product_id) + "?locale=" + std::string(locale));
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result_int() == 404) {
        return std::nullopt;
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    if (o == nullptr) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    return html_of(o->if_contains("description"));
}

bool gog_image_url(std::string_view url) noexcept {
    constexpr std::string_view kPrefix = "https://images.gog-statics.com/";
    if (!url.starts_with(kPrefix) || url.size() > kPrefix.size() + 200) {
        return false;
    }
    const std::string_view name = url.substr(kPrefix.size());
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0) {
        return false;
    }
    const std::string_view ext = name.substr(dot + 1);
    return (ext == "jpg" || ext == "png" || ext == "webp") &&
           std::ranges::all_of(name.substr(0, dot), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '_';
           });
}

GogResult<std::optional<GogGameV2>> GogApi::game_v2(std::string_view product_id) {
    if (!digits(product_id, 20)) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    auto res = get("https://api.gog.com/v2/games/" + std::string(product_id) + "?locale=en-US");
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result_int() == 404) {
        return std::nullopt;
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    if (o == nullptr) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    const auto object_at = [](const json::object* parent, std::string_view key) -> const json::object* {
        const json::value* x = parent == nullptr ? nullptr : parent->if_contains(key);
        return x == nullptr ? nullptr : x->if_object();
    };
    const auto name_of = [](const json::value& x) -> std::optional<std::string> {
        const json::object* e = x.if_object();
        return e == nullptr ? std::nullopt : text_of(e->if_contains("name"), 256);
    };
    GogGameV2 out;
    constexpr std::array<std::pair<std::string_view, api::MediaKind>, 4> kImages{{
        {"boxArtImage", api::MediaKind::cover},
        {"backgroundImage", api::MediaKind::background},
        {"logo", api::MediaKind::logo},
        {"iconSquare", api::MediaKind::icon},
    }};
    const json::object* links = object_at(o, "_links");
    for (const auto& [key, kind] : kImages) {
        const json::object* link = object_at(links, key);
        // `backgroundImage` to tło strony sklepu z wtopioną jasną mgłą; czyste jest w
        // `galaxyBackgroundImage`.
        if (const json::object* clean = object_at(links, "galaxyBackgroundImage");
            clean != nullptr && kind == api::MediaKind::background) {
            link = clean;
        }
        auto href = text_of(link == nullptr ? nullptr : link->if_contains("href"), 4096);
        if (href && gog_image_url(*href)) {
            out.images.emplace_back(kind, std::move(*href));
        }
    }
    const json::object* e = object_at(o, "_embedded");
    if (const json::value* devs = e == nullptr ? nullptr : e->if_contains("developers"); devs != nullptr) {
        if (const json::array* a = devs->if_array(); a != nullptr && !a->empty()) {
            out.developer = name_of(a->front());
        }
    }
    if (const json::value* pub = e == nullptr ? nullptr : e->if_contains("publisher"); pub != nullptr) {
        out.publisher = name_of(*pub);
    }
    if (const json::value* tags = e == nullptr ? nullptr : e->if_contains("tags"); tags != nullptr) {
        if (const json::array* a = tags->if_array(); a != nullptr) {
            for (const json::value& t : *a) {
                auto name = name_of(t);
                if (name && name->size() <= 64 && out.genres.size() < 16 &&
                    std::ranges::find(out.genres, *name) == out.genres.end()) {
                    out.genres.push_back(std::move(*name));
                }
            }
        }
    }
    const json::object* product = object_at(e, "product");
    for (const char* key : {"globalReleaseDate", "gogReleaseDate"}) {
        auto d = text_of(product == nullptr ? nullptr : product->if_contains(key), 64);
        if (d && d->size() >= 10 && (*d)[4] == '-' && (*d)[7] == '-' &&
            std::ranges::all_of(std::string_view(*d).substr(0, 10),
                                [](char c) { return c == '-' || (c >= '0' && c <= '9'); })) {
            out.release_date = d->substr(0, 10);
            break;
        }
    }
    return std::optional<GogGameV2>{std::move(out)};
}

GogResult<std::vector<GogExtra>> GogApi::extras_with_dlcs(std::string_view product_id,
                                                          const std::vector<std::string>& owned_dlcs) {
    auto info = product(product_id);
    if (!info) {
        return std::unexpected(info.error());
    }
    auto list = extras(product_id);
    if (!list || !*info) {
        return list;
    }
    std::vector<std::string> seen;
    for (const std::string& d : (*info)->dlc_ids) {
        if (!std::ranges::binary_search(owned_dlcs, d) || std::ranges::find(seen, d) != seen.end()) {
            continue;
        }
        seen.push_back(d);
        auto part = extras(d);
        if (!part) {
            return std::unexpected(part.error());
        }
        for (GogExtra& e : *part) {
            if (std::ranges::find(*list, e.id, &GogExtra::id) == list->end()) {
                list->push_back(std::move(e));
            }
        }
    }
    return list;
}

GogResult<std::vector<GogExtra>> GogApi::extras(std::string_view product_id) {
    if (!digits(product_id, 20)) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    auto res = get("https://api.gog.com/products/" + std::string(product_id) + "?expand=downloads");
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result_int() == 404) {
        return std::vector<GogExtra>{};
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    if (o == nullptr) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    const json::value* dl = o->if_contains("downloads");
    const json::value* bonus =
        dl != nullptr && dl->is_object() ? dl->get_object().if_contains("bonus_content") : nullptr;
    std::vector<GogExtra> out;
    if (bonus == nullptr || bonus->is_null()) {
        return out;
    }
    if (!bonus->is_array() || bonus->get_array().size() > kMaxExtras) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    const std::string prefix = "https://api.gog.com/products/" + std::string(product_id) + "/downlink/";
    for (const json::value& e : bonus->get_array()) {
        const json::object* x = e.if_object();
        auto id = id_of(x == nullptr ? nullptr : x->if_contains("id"));
        const json::value* files = x == nullptr ? nullptr : x->if_contains("files");
        if (!id || files == nullptr || !files->is_array() || files->get_array().size() > kMaxExtras) {
            return std::unexpected(api::ErrorCode::unsupported_format);
        }
        GogExtra ex;
        ex.id = std::move(*id);
        ex.name = text_of(x->if_contains("name"), 512).value_or("");
        ex.type = text_of(x->if_contains("type"), 64).value_or("");
        for (const json::value& f : files->get_array()) {
            const json::object* fo = f.if_object();
            auto fid = id_of(fo == nullptr ? nullptr : fo->if_contains("id"));
            if (!fid) {  // identyfikator pliku bywa tekstem (np. `en1manual`)
                fid = text_of(fo == nullptr ? nullptr : fo->if_contains("id"), 128);
            }
            auto size = u64_of(fo == nullptr ? nullptr : fo->if_contains("size"));
            auto link = text_of(fo == nullptr ? nullptr : fo->if_contains("downlink"), 4096);
            if (!fid || !size || !link || !plain_https(*link, prefix) ||
                link->find("..") != std::string::npos) {
                return std::unexpected(api::ErrorCode::unsupported_format);
            }
            ex.size += *size;
            ex.files.push_back({std::move(*fid), *size, std::move(*link)});
        }
        out.push_back(std::move(ex));
    }
    return out;
}

GogResult<GogDownlink> GogApi::downlink(const std::string& url) {
    if (!plain_https(url, "https://api.gog.com/products/") || url.find("/downlink/") == std::string::npos ||
        url.find("..") != std::string::npos) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    auto res = get(url);
    if (!res) {
        return std::unexpected(res.error());
    }
    // 4xx poza 429: GOG nie wydaje pliku (puste extras w sklepie, 5c-14); 5xx i 429 — chwilowa awaria.
    if (const unsigned code = res->result_int(); code >= 400 && code < 500 && code != 429) {
        return std::unexpected(api::ErrorCode::not_found);
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    auto link = text_of(o == nullptr ? nullptr : o->if_contains("downlink"), 4096);
    if (!link || !plain_https(*link, "https://")) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    GogDownlink out{std::move(*link), std::nullopt};
    if (auto sum = text_of(o->if_contains("checksum"), 4096); sum && !sum->empty()) {
        if (!plain_https(*sum, "https://")) {
            return std::unexpected(api::ErrorCode::unsupported_format);
        }
        out.checksum = std::move(*sum);
    }
    return out;
}

GogResult<std::vector<infra::GogBuild>> GogApi::builds(std::string_view product_id) {
    if (!digits(product_id, 20)) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    auto res = get("https://content-system.gog.com/products/" + std::string(product_id) +
                   "/os/windows/builds?generation=2");
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result_int() == 404) {
        return std::vector<infra::GogBuild>{};
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    const json::value* items = o == nullptr ? nullptr : o->if_contains("items");
    const json::array* arr = items == nullptr ? nullptr : items->if_array();
    if (arr == nullptr || arr->size() > kMaxBuilds) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    std::vector<infra::GogBuild> out;
    for (const json::value& e : *arr) {
        const json::object* b = e.if_object();
        auto id = id_of(b == nullptr ? nullptr : b->if_contains("build_id"));
        if (!id) {
            continue;  // wpis bez poprawnego identyfikatora pomijany
        }
        infra::GogBuild g;
        g.build_id = std::move(*id);
        const json::value* gen = b->if_contains("generation");
        if (gen != nullptr && gen->is_int64() && gen->as_int64() == 1) {
            g.generation = 1;
        }
        g.date_published = time_of(b->if_contains("date_published"));
        if (auto link = text_of(b->if_contains("link"), 1024)) {
            g.link = std::move(*link);
        }
        if (auto name = text_of(b->if_contains("version_name"), 64)) {
            g.version_name = std::move(*name);
        }
        const json::value* branch = b->if_contains("branch");
        const bool no_branch =
            branch == nullptr || branch->is_null() || (branch->is_string() && branch->get_string().empty());
        if (!no_branch) {
            g.branch = text_of(branch, 128);
            if (!g.branch) {
                continue;  // gałąź, której nie da się zapisać: nie zgadujemy, że to build główny
            }
        }
        out.push_back(std::move(g));
    }
    return out;
}

GogResult<std::vector<std::string>> GogApi::secure_link(std::string_view product_id) {
    return links(product_id, "_version=2&generation=2&path=/", {});
}

GogResult<std::vector<std::string>> GogApi::secure_link_v1(std::string_view product_id,
                                                           std::string_view timestamp,
                                                           std::string_view tail) {
    if (!digits(timestamp, 20) || tail.empty() ||
        tail.find_first_not_of("0123456789/main.b") != std::string_view::npos) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    return links(product_id, "_version=2&type=depot&path=/windows/" + std::string(timestamp) + "/", tail);
}

GogResult<std::vector<std::string>> GogApi::links(std::string_view product_id, std::string_view query,
                                                  std::string_view tail) {
    if (!digits(product_id, 20)) {
        return std::unexpected(api::ErrorCode::validation_failed);
    }
    return endpoints("https://content-system.gog.com/products/" + std::string(product_id) + "/secure_link?" +
                         std::string(query),
                     tail);
}

GogResult<std::vector<std::string>> GogApi::dependency_links() {
    return endpoints(
        "https://content-system.gog.com/open_link?generation=2&_version=2&path=/dependencies/store/", {});
}

GogResult<std::string> GogApi::dependency_repository() {
    auto res = get("https://content-system.gog.com/dependencies/repository?generation=2");
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    auto link = text_of(o == nullptr ? nullptr : o->if_contains("repository_manifest"), 2048);
    if (!link || !link->starts_with("https://") ||
        link->find("/content-system/v2/dependencies/meta/") == std::string::npos ||
        link->find_first_of("?#\\ {}") != std::string::npos || link->find("..") != std::string::npos) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    return *link;
}

GogResult<std::vector<std::string>> GogApi::endpoints(const std::string& url, std::string_view tail) {
    auto res = get(url);
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result_int() != 200) {
        return std::unexpected(api::ErrorCode::upstream_unavailable);
    }
    const auto v = body_of(*res);
    const json::object* o = v ? v->if_object() : nullptr;
    const json::value* urls = o == nullptr ? nullptr : o->if_contains("urls");
    const json::array* arr = urls == nullptr ? nullptr : urls->if_array();
    if (arr == nullptr || arr->size() > kMaxCdnUrls) {
        return std::unexpected(api::ErrorCode::unsupported_format);
    }
    std::vector<std::pair<bool, std::string>> found;  // (nie fastly, adres)
    for (const json::value& e : *arr) {
        const json::object* u = e.if_object();
        auto format = text_of(u == nullptr ? nullptr : u->if_contains("url_format"), 2048);
        const json::value* params = u == nullptr ? nullptr : u->if_contains("parameters");
        if (!format || params == nullptr || !params->is_object()) {
            continue;
        }
        std::string link = *format;
        for (const auto& [k, val] : params->get_object()) {
            std::string text;
            if (val.is_string()) {
                text = val.get_string();
            } else if (val.is_int64()) {
                text = std::to_string(val.get_int64());
            } else if (val.is_uint64()) {
                text = std::to_string(val.get_uint64());
            } else {
                continue;
            }
            if (k == "path" &&
                !tail.empty()) {  // plik pod katalogiem z podpisem (koncepcja `_V1Blob` GogGui)
                while (text.ends_with('/')) {
                    text.pop_back();
                }
                text += "/" + std::string(tail);
            }
            const std::string key = "{" + std::string(k) + "}";
            for (auto at = link.find(key); at != std::string::npos; at = link.find(key, at + text.size())) {
                link.replace(at, key.size(), text);
            }
        }
        // R5-02: tylko https; host sprawdza allowlista klienta CDN.
        if (!link.starts_with("https://") || link.find_first_of("{}\\ ") != std::string::npos) {
            continue;
        }
        const auto name = text_of(u->if_contains("endpoint_name"), 128);
        found.emplace_back(!(name && name->find("fastly") != std::string::npos), std::move(link));
    }
    std::ranges::stable_sort(found, {}, &std::pair<bool, std::string>::first);
    std::vector<std::string> out;
    out.reserve(found.size());
    for (auto& f : found) {
        out.push_back(std::move(f.second));
    }
    return out;
}

const infra::GogBuild* GogApi::pick(std::span<const infra::GogBuild> builds) noexcept {
    const auto main = std::ranges::find_if(builds, [](const infra::GogBuild& b) { return !b.branch; });
    if (main != builds.end()) {
        return &*main;
    }
    return builds.empty() ? nullptr : builds.data();
}

bool safe_slug(std::string_view s) noexcept {
    const auto lower_digit = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (s.empty() || s.size() > 121 || !lower_digit(s.front()) ||
        !std::ranges::all_of(s, [&](char c) { return lower_digit(c) || c == '_' || c == '-'; })) {
        return false;
    }
    // Nazwy urządzeń Windows (także z rozszerzeniem nie ma tu kropki, więc wystarczy cała nazwa).
    static constexpr std::array<std::string_view, 4> kDevices{"con", "prn", "aux", "nul"};
    if (std::ranges::find(kDevices, s) != kDevices.end()) {
        return false;
    }
    return !(s.size() == 4 && (s.starts_with("com") || s.starts_with("lpt")) && s[3] >= '0' && s[3] <= '9');
}

}  // namespace es::srv::gog
