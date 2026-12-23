#include "es/srv/gog/gog_cdn.hpp"

#include "es/common/casefold.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/canonical.hpp"
#include "es/manifest/inflate.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/infra/content_store.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>

namespace es::srv::gog {
namespace {

namespace json = boost::json;

std::unexpected<api::ErrorCode> bad() {
    return std::unexpected(api::ErrorCode::unsupported_format);
}

bool lower_hex(std::string_view s) noexcept {
    return std::ranges::all_of(s, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::optional<crypto::Md5Digest> md5_hex(const json::value* v) {
    const json::string* s = v == nullptr ? nullptr : v->if_string();
    if (s == nullptr || s->size() != 32) {
        return std::nullopt;
    }
    std::string lower(s->data(), s->size());
    std::ranges::transform(lower, lower.begin(), [](char c) { return (c >= 'A' && c <= 'F') ? c + 32 : c; });
    auto bytes = crypto::from_hex(lower);
    if (!bytes || bytes->size() != 16) {
        return std::nullopt;
    }
    crypto::Md5Digest d{};
    std::memcpy(d.data(), bytes->data(), d.size());
    return d;
}

std::optional<std::uint64_t> uint_of(const json::value* v) {
    if (v == nullptr) {
        return std::nullopt;
    }
    if (const auto* n = v->if_int64(); n != nullptr && *n >= 0) {
        return static_cast<std::uint64_t>(*n);
    }
    if (const auto* u = v->if_uint64(); u != nullptr) {
        return *u;
    }
    return std::nullopt;
}

std::optional<std::string> pid_of(const json::value* v) {
    std::string s;
    if (const auto n = uint_of(v); n && *n > 0) {
        s = std::to_string(*n);
    } else if (const json::string* t = v == nullptr ? nullptr : v->if_string()) {
        s = std::string(*t);
    }
    if (s.empty() || s.size() > 20 || !std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    return s;
}

std::vector<std::string> sorted_strings(const json::value* v, std::size_t max_len) {
    std::vector<std::string> out;
    const json::array* a = v == nullptr ? nullptr : v->if_array();
    if (a == nullptr) {
        return out;
    }
    for (const json::value& e : *a) {
        if (e.is_string() && !e.get_string().empty() && e.get_string().size() <= max_len) {
            out.emplace_back(e.get_string());
        } else if (const auto n = uint_of(&e)) {
            out.push_back(std::to_string(*n));
        }
    }
    std::ranges::sort(out);
    const auto dup = std::ranges::unique(out);
    out.erase(dup.begin(), dup.end());
    return out;
}

// Klucze GogGui `_SECRET_KEYS` oraz `clientSecret` z meta buildu (R5-05).
constexpr std::array<std::string_view, 11> kHiddenKeys{
    "access_token",  "refresh_token", "session_id", "token",    "cookie",      "cookies",
    "authorization", "secure_link",   "securelink", "password", "clientsecret"};

bool hidden_key(std::string_view k) {
    std::string lower(k);
    std::ranges::transform(lower, lower.begin(), [](char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; });
    return std::ranges::find(kHiddenKeys, lower) != kHiddenKeys.end();
}

}  // namespace

GogResult<json::value> decode_document(std::span<const std::uint8_t> bytes, std::size_t limit) {
    std::string text;
    // Czysty JSON może zaczynać się od białych znaków (`repository.json` v1 od nowej linii); zlib od 0x78.
    const auto first = std::ranges::find_if(
        bytes, [](std::uint8_t c) { return c != ' ' && c != '\t' && c != '\r' && c != '\n'; });
    if (first != bytes.end() && (*first == '{' || *first == '[')) {
        if (bytes.size() > limit) {
            return bad();
        }
        text.assign(bytes.begin(), bytes.end());
    } else {
        auto out = manifest::inflate_document(bytes, limit);
        if (!out) {
            return bad();
        }
        text.assign(out->begin(), out->end());
    }
    boost::system::error_code ec;
    json::value v = json::parse(text, ec);
    if (ec) {
        return bad();
    }
    return v;
}

json::value strip_secrets(const json::value& v) {
    if (const json::object* o = v.if_object()) {
        json::object out;
        for (const auto& [k, val] : *o) {
            if (!hidden_key(k)) {
                out.emplace(k, strip_secrets(val));
            }
        }
        return out;
    }
    if (const json::array* a = v.if_array()) {
        json::array out;
        out.reserve(a->size());
        for (const json::value& e : *a) {
            out.push_back(strip_secrets(e));
        }
        return out;
    }
    return v;
}

std::optional<std::string> gog_rel(std::string_view rel) {
    auto nfc = manifest::to_nfc(rel);
    if (!nfc) {
        return std::nullopt;
    }
    auto safe = common::safe_rel(*nfc);
    return safe ? std::optional<std::string>(std::move(*safe)) : std::nullopt;
}

std::optional<std::string> galaxy_path(std::string_view hex) {
    if ((hex.size() != 32 && hex.size() != 64) || !lower_hex(hex)) {
        return std::nullopt;
    }
    return std::string(hex.substr(0, 2)) + "/" + std::string(hex.substr(2, 2)) + "/" + std::string(hex);
}

std::optional<std::string> v2_meta_url(std::string_view link) {
    constexpr std::string_view scheme = "https://";
    constexpr std::string_view dir = "/content-system/v2/meta/";
    if (!link.starts_with(scheme)) {
        return std::nullopt;
    }
    const std::string_view rest = link.substr(scheme.size());
    const std::size_t slash = rest.find('/');
    if (slash == 0 || slash == std::string_view::npos) {
        return std::nullopt;
    }
    const auto path = galaxy_path(rest.substr(rest.rfind('/') + 1));
    if (!path || rest.substr(slash) != std::string(dir) + *path) {
        return std::nullopt;
    }
    return std::string(link) == std::string(kMetaPrefix) + *path ? std::string(link)
                                                                 : std::string(kManifestBase) + *path;
}

std::vector<MetaDepot> owned_depots(const BuildMeta& meta, std::string_view pid,
                                    std::span<const std::string> dlcs) {
    std::vector<MetaDepot> out;
    for (const MetaDepot& d : meta.depots) {
        const bool mine = d.product_id == pid || std::ranges::binary_search(dlcs, d.product_id);
        if (mine && !std::ranges::contains(out, d.manifest, &MetaDepot::manifest)) {
            out.push_back(d);
        }
    }
    return out;
}

GogResult<BuildMeta> parse_meta(const json::value& v) {
    const json::object* o = v.if_object();
    const json::value* depots = o == nullptr ? nullptr : o->if_contains("depots");
    if (depots == nullptr || !depots->is_array() || depots->get_array().size() > kMaxMetaDepots) {
        return bad();
    }
    BuildMeta out;
    const json::value* dir = o->if_contains("installDirectory");
    if (dir == nullptr || !dir->is_string()) {
        return bad();
    }
    out.install_dir = manifest::to_nfc(std::string_view(dir->get_string())).value_or("");
    if (auto safe = common::safe_rel(out.install_dir);
        !safe || *safe != out.install_dir || out.install_dir.find('/') != std::string::npos) {
        return bad();
    }
    for (const json::value& e : depots->get_array()) {
        const json::object* d = e.if_object();
        auto pid = pid_of(d == nullptr ? nullptr : d->if_contains("productId"));
        const json::value* man = d == nullptr ? nullptr : d->if_contains("manifest");
        if (!pid || man == nullptr || !man->is_string() || man->get_string().size() != 32 ||
            !lower_hex(man->get_string())) {
            return bad();
        }
        MetaDepot md;
        md.product_id = std::move(*pid);
        md.manifest = std::string(man->get_string());
        // Osobne depoty dla wersji Windows niosą te same ścieżki (`goggame-<pid>.script`) z inną treścią:
        // jak GOG Galaxy bierzemy tylko wspólne i te dla Windows 10 (tak GOG oznacza też 11).
        if (const auto os = sorted_strings(d->if_contains("os"), 32);
            !os.empty() && !std::ranges::contains(os, "win10")) {
            continue;
        }
        md.languages = sorted_strings(d->if_contains("languages"), 35);
        std::erase(md.languages, "*");
        for (std::string& lang : md.languages) {
            std::ranges::replace(lang, '_', '-');  // zdarza się `zh_Hans`; kontrakt: BCP 47
            if (!api::is_language_tag(lang)) {
                // Nieznana nazwa (v1: `v1_language`) nie odrzuca całej gry: `und-klingon`.
                std::string name;
                std::ranges::copy_if(lang, std::back_inserter(name), [](char ch) {
                    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
                });
                lang = name.size() < 2 ? "und" : "und-" + name.substr(0, 8);
            }
        }
        std::ranges::sort(md.languages);
        const auto same = std::ranges::unique(md.languages);
        md.languages.erase(same.begin(), same.end());
        md.bitness = sorted_strings(d->if_contains("osBitness"), 2);
        if (std::ranges::any_of(md.bitness, [](const std::string& b) { return b != "32" && b != "64"; })) {
            return bad();
        }
        const json::value* gog = d->if_contains("isGogDepot");
        md.gog_depot = gog != nullptr && gog->is_bool() && gog->get_bool();
        out.depots.push_back(std::move(md));
    }
    out.dependencies = sorted_strings(o->if_contains("dependencies"), 128);
    if (const json::value* products = o->if_contains("products");
        products != nullptr && products->is_array()) {
        for (const json::value& e : products->get_array()) {
            const json::object* p = e.if_object();
            auto pid = pid_of(p == nullptr ? nullptr : p->if_contains("productId"));
            const json::value* name = p == nullptr ? nullptr : p->if_contains("name");
            if (pid && name != nullptr && name->is_string() && name->get_string().size() <= 512) {
                out.product_names.emplace_back(std::move(*pid), std::string(name->get_string()));
            }
        }
    }
    return out;
}

GogResult<DepotContent> parse_depot_manifest(const json::value& v) {
    const json::object* o = v.if_object();
    const json::value* depot = o == nullptr ? nullptr : o->if_contains("depot");
    const json::object* dobj = depot == nullptr ? nullptr : depot->if_object();
    const json::value* items = dobj == nullptr ? nullptr : dobj->if_contains("items");
    if (items == nullptr || !items->is_array() || items->get_array().size() > manifest::kMaxFiles) {
        return bad();
    }
    DepotContent content;
    std::vector<CdnFile>& out = content.files;
    // `limit`: rozpakowany rozmiar; chunk pliku 32 MiB, część kontenera SFC do `kMaxSfcBytes` (do ~100 MiB w
    // GOG).
    const auto chunk_of = [](const json::value& ce,
                             std::uint64_t limit = manifest::kMaxChunkSize) -> std::optional<CdnChunk> {
        const json::object* c = ce.if_object();
        auto md5c = md5_hex(c == nullptr ? nullptr : c->if_contains("compressedMd5"));
        auto size = uint_of(c == nullptr ? nullptr : c->if_contains("size"));
        auto csize = uint_of(c == nullptr ? nullptr : c->if_contains("compressedSize"));
        // R5-03: rozmiary z manifestu ograniczone, zanim cokolwiek zostanie pobrane.
        if (!md5c || !size || !csize || *size == 0 || *size > limit || *csize == 0 ||
            *csize > manifest::max_zlib_csize(*size)) {
            return std::nullopt;
        }
        return CdnChunk{*md5c, md5_hex(c->if_contains("md5")), *size, *csize};
    };
    std::uint64_t sfc_size = 0;
    if (const json::value* sfc = dobj->if_contains("smallFilesContainer");
        sfc != nullptr && !sfc->is_null()) {
        const json::object* so = sfc->if_object();
        const json::value* chunks = so == nullptr ? nullptr : so->if_contains("chunks");
        if (chunks == nullptr || !chunks->is_array() || chunks->get_array().empty()) {
            return bad();
        }
        for (const json::value& ce : chunks->get_array()) {
            auto c = chunk_of(ce, infra::ContentStore::kMaxSfcBytes);
            if (!c || c->size > infra::ContentStore::kMaxSfcBytes - sfc_size) {
                return bad();
            }
            sfc_size += c->size;
            content.sfc.push_back(*c);
        }
    }
    std::size_t sfc_files = 0;
    for (const json::value& e : items->get_array()) {
        const json::object* it = e.if_object();
        const json::value* type = it == nullptr ? nullptr : it->if_contains("type");
        if (type == nullptr || !type->is_string()) {
            return bad();
        }
        if (type->get_string() != "DepotFile") {
            continue;  // DepotDirectory: katalogi puste nie istnieją w EsManifest (§3)
        }
        const json::value* path = it->if_contains("path");
        if (path == nullptr || !path->is_string()) {
            return bad();
        }
        std::string rel(path->get_string());
        std::ranges::replace(rel, '\\', '/');
        while (rel.starts_with('/')) {  // jak w v1: zdarza się `/plik` w katalogu gry
            rel.erase(0, 1);
        }
        auto safe = gog_rel(rel);
        if (!safe) {
            return std::unexpected(api::ErrorCode::validation_failed);
        }
        CdnFile f;
        f.path = std::move(*safe);
        if (const json::value* flags = it->if_contains("flags"); flags != nullptr && flags->is_array()) {
            f.support = std::ranges::any_of(flags->get_array(), [](const json::value& x) {
                return x.is_string() && x.get_string() == "support";
            });
        }
        std::uint64_t total = 0;
        if (const json::value* chunks = it->if_contains("chunks"); chunks != nullptr) {
            if (!chunks->is_array()) {
                return bad();
            }
            for (const json::value& ce : chunks->get_array()) {
                auto c = chunk_of(ce);
                if (!c) {
                    return bad();
                }
                f.chunks.push_back(*c);
                total += c->size;
            }
        }
        if (const json::value* sfc = it->if_contains("sfcRef"); sfc != nullptr && !sfc->is_null()) {
            const json::object* so = sfc->if_object();
            const auto offset = uint_of(so == nullptr ? nullptr : so->if_contains("offset"));
            const auto size = uint_of(so == nullptr ? nullptr : so->if_contains("size"));
            if (!offset || !size || content.sfc.empty() || *offset > sfc_size || *size > sfc_size - *offset ||
                (!f.chunks.empty() && *size != total) || ++sfc_files > kMaxSfcFiles) {
                return bad();
            }
            f.sfc = SfcRef{*offset, *size};
            total = *size;
        }
        if (total > manifest::kMaxFileSize) {
            return bad();
        }
        out.push_back(std::move(f));
    }
    return content;
}

bool slice_matches(const CdnFile& file, std::span<const std::uint8_t> container) {
    if (!file.sfc || file.sfc->offset > container.size() ||
        file.sfc->size > container.size() - file.sfc->offset) {
        return false;
    }
    std::uint64_t at = file.sfc->offset;
    std::uint64_t total = 0;
    for (const CdnChunk& c : file.chunks) {
        total += c.size;
        if (total > file.sfc->size) {
            return false;
        }
        if (c.md5 && crypto::md5(container.subspan(at, c.size)) != *c.md5) {
            return false;
        }
        at += c.size;
    }
    return file.chunks.empty() || total == file.sfc->size;
}

std::string unit_key(const MetaDepot& d) {
    json::object key{{"product_id", d.product_id},
                     {"languages", json::value_from(d.languages)},
                     {"os_bitness", json::value_from(d.bitness)},
                     {"is_gog_depot", d.gog_depot}};
    const std::string text = json::serialize(key);
    const auto sha = crypto::sha256(std::span(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size()));  // NOLINT(*-reinterpret-cast)
    return d.product_id + ":" + crypto::to_hex(sha).substr(0, 16);
}

// ----------------------------------------------------------------------------------- build v1 (5a-6)
namespace {

bool all_digits(std::string_view s, std::size_t max) noexcept {
    return !s.empty() && s.size() <= max &&
           std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}

std::string lower(std::string_view s) {
    std::string n(s);
    std::ranges::transform(n, n.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return n;
}

std::optional<std::string> id_text(const json::value& v) {
    std::string s;
    if (v.is_string()) {
        s = std::string(v.get_string());
    } else if (v.is_int64() && v.get_int64() > 0) {
        s = std::to_string(v.get_int64());
    } else if (v.is_uint64()) {
        s = std::to_string(v.get_uint64());
    }
    return all_digits(s, 20) ? std::optional(s) : std::nullopt;
}

constexpr std::pair<std::string_view, std::string_view> kV1Languages[] = {
    {"english", "en"},
    {"polish", "pl"},
    {"german", "de"},
    {"french", "fr"},
    {"spanish", "es"},
    {"italian", "it"},
    {"russian", "ru"},
    {"portuguese", "pt"},
    {"brazilian-portuguese", "pt-BR"},
    {"brazilian portuguese", "pt-BR"},
    {"czech", "cs"},
    {"hungarian", "hu"},
    {"turkish", "tr"},
    {"chinese", "zh"},
    {"japanese", "ja"},
    {"korean", "ko"},
    {"dutch", "nl"},
    {"swedish", "sv"},
    {"norwegian", "no"},
    {"danish", "da"},
    {"finnish", "fi"},
    {"greek", "el"},
    {"ukrainian", "uk"},
    {"arabic", "ar"},
    {"romanian", "ro"},
    {"bulgarian", "bg"},
    {"slovak", "sk"},
    {"serbian", "sr"},
    {"thai", "th"},
    {"latin american spanish", "es-MX"},
    {"spanish (latin american)", "es-MX"},
    {"portuguese (brazil)", "pt-BR"},
    {"simplified chinese", "zh-Hans"},
    {"chinese simplified", "zh-Hans"},
    {"traditional chinese", "zh-Hant"},
    {"chinese traditional", "zh-Hant"},
    {"hebrew", "he"},
    {"icelandic", "is"},
    {"estonian", "et"},
    {"latvian", "lv"},
    {"lithuanian", "lt"},
    {"slovenian", "sl"},
    {"croatian", "hr"},
    {"vietnamese", "vi"},
    {"indonesian", "id"},
    {"persian", "fa"},
    {"catalan", "ca"},
};

}  // namespace

std::string v1_language(std::string_view name) {
    std::string n = lower(name);
    while (!n.empty() && n.front() == ' ') {
        n.erase(0, 1);
    }
    while (!n.empty() && n.back() == ' ') {
        n.pop_back();
    }
    if (n.empty() || n == "neutral" || n == "*") {
        return "*";
    }
    for (const auto& [k, code] : kV1Languages) {
        if (k == n) {
            return std::string(code);
        }
    }
    std::cerr << "es-server: GOG v1: nieznana nazwa jezyka, zapisana jako '" << n.substr(0, 64) << "'\n";
    return n.substr(0, 64);
}

std::string v1_manifest_id(std::string_view gid, std::string_view timestamp, std::string_view name) {
    return crypto::to_hex(crypto::md5("gog-cs-v1:" + std::string(gid) + ":" + std::string(timestamp) + ":" +
                                      std::string(name)));
}

GogResult<V1Repository> parse_v1_repository(const json::value& v, std::string_view link,
                                            std::string_view pid) {
    if ((!link.starts_with(kV1Prefix) && !link.starts_with(kV1PrefixFastly)) ||
        !link.ends_with("/repository.json") || link.find_first_of("?#\\ {}") != std::string_view::npos ||
        link.find("..") != std::string_view::npos) {
        return bad();
    }
    const json::object* o = v.if_object();
    const json::value* product = o == nullptr ? nullptr : o->if_contains("product");
    const json::object* p = product == nullptr ? nullptr : product->if_object();
    const json::value* depots = p == nullptr ? nullptr : p->if_contains("depots");
    if (depots == nullptr || !depots->is_array() || depots->get_array().size() > kMaxMetaDepots) {
        return bad();
    }
    V1Repository out;
    out.base = std::string(link.substr(0, link.rfind('/')));
    const json::value* ts = p->if_contains("timestamp");
    auto stamp = ts == nullptr ? std::nullopt : id_text(*ts);
    if (!stamp) {
        return bad();
    }
    out.timestamp = *stamp;
    json::array meta_depots;
    for (const json::value& e : depots->get_array()) {
        const json::object* d = e.if_object();
        if (d == nullptr) {
            return bad();
        }
        if (const json::value* r = d->if_contains("redist"); r != nullptr && !r->is_null()) {
            const json::value* t = d->if_contains("targetDir");
            std::string target =
                t != nullptr && t->is_string() ? std::string(t->get_string()) : std::string();
            std::ranges::replace(target, '\\', '/');
            while (target.starts_with('/')) {
                target.erase(0, 1);
            }
            while (target.ends_with('/')) {
                target.pop_back();
            }
            if (!target.empty()) {
                auto safe = gog_rel(target);
                if (!safe) {
                    return bad();
                }
                target = std::move(*safe);
            }
            if (!r->is_string() || !valid_dependency_id(r->get_string())) {
                return bad();
            }
            out.redist[std::string(r->get_string())] = std::move(target);
            continue;
        }
        const json::value* man = d->if_contains("manifest");
        const json::value* gids = d->if_contains("gameIDs");
        if (man == nullptr || !man->is_string() || gids == nullptr || !gids->is_array() ||
            gids->get_array().empty()) {
            continue;
        }
        const std::string name(man->get_string());
        if (name.empty() || name.size() > 128 || name.front() == '.' ||
            name.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ._-") !=
                std::string::npos) {
            return bad();
        }
        bool windows = true;
        if (const json::value* sys = d->if_contains("systems");
            sys != nullptr && sys->is_array() && !sys->get_array().empty()) {
            windows = std::ranges::any_of(sys->get_array(), [](const json::value& s) {
                return s.is_string() && lower(s.get_string()) == "windows";
            });
        }
        if (!windows) {
            continue;
        }
        std::vector<std::string> ids;
        for (const json::value& g : gids->get_array()) {
            auto id = id_text(g);
            if (!id) {
                return bad();
            }
            ids.push_back(std::move(*id));
        }
        const std::string owner = std::ranges::find(ids, pid) != ids.end() ? std::string(pid) : ids.front();
        std::vector<std::string> langs;
        if (const json::value* ls = d->if_contains("languages"); ls != nullptr && ls->is_array()) {
            for (const json::value& l : ls->get_array()) {
                if (l.is_string()) {
                    langs.push_back(v1_language(l.get_string()));
                }
            }
        }
        std::ranges::sort(langs);
        langs.erase(std::ranges::unique(langs).begin(), langs.end());
        if (langs.empty()) {
            langs.emplace_back("*");
        }
        const std::string id = v1_manifest_id(owner, out.timestamp, name);
        json::array lang_json;
        for (const std::string& l : langs) {
            lang_json.emplace_back(l);
        }
        meta_depots.push_back(
            json::object{{"productId", owner}, {"languages", std::move(lang_json)}, {"manifest", id}});
        out.manifests.emplace(id, name);
    }
    const json::value* dir = p->if_contains("installDirectory");
    json::array products;
    if (const json::value* g = p->if_contains("gameIDs"); g != nullptr && g->is_array()) {
        for (const json::value& e : g->get_array()) {
            const json::object* x = e.if_object();
            const json::value* gid = x == nullptr ? nullptr : x->if_contains("gameID");
            auto id = gid == nullptr ? std::nullopt : id_text(*gid);
            const json::value* n = x == nullptr ? nullptr : x->if_contains("name");
            std::string name;
            if (n != nullptr && n->is_string()) {
                name = std::string(n->get_string());
            } else if (n != nullptr && n->is_object()) {
                const json::value* en = n->get_object().if_contains("en");
                if (en != nullptr && en->is_string()) {
                    name = std::string(en->get_string());
                } else if (!n->get_object().empty() && n->get_object().begin()->value().is_string()) {
                    name = std::string(n->get_object().begin()->value().get_string());
                }
            }
            if (id) {
                products.push_back(json::object{{"productId", *id}, {"name", name}});
            }
        }
    }
    json::array deps;
    json::object targets;
    for (const auto& [id, target] : out.redist) {
        deps.emplace_back(id);
        if (!target.empty()) {
            targets[id] = target;
        }
    }
    out.meta = json::object{{"installDirectory", dir != nullptr && dir->is_string() ? dir->get_string() : ""},
                            {"depots", std::move(meta_depots)},
                            {"dependencies", std::move(deps)},
                            {"v1RedistTargets", std::move(targets)},
                            {"products", std::move(products)}};
    return out;
}

GogResult<std::vector<V1File>> parse_v1_manifest(const json::value& v, std::string_view owner) {
    const json::object* o = v.if_object();
    const json::value* depot = o == nullptr ? nullptr : o->if_contains("depot");
    const json::object* d = depot == nullptr ? nullptr : depot->if_object();
    const json::value* files = d == nullptr ? nullptr : d->if_contains("files");
    if (files == nullptr || !files->is_array() || files->get_array().size() > manifest::kMaxFiles) {
        return bad();
    }
    std::vector<V1File> out;
    for (const json::value& e : files->get_array()) {
        const json::object* f = e.if_object();
        if (f == nullptr) {
            return bad();
        }
        if (const json::value* dir = f->if_contains("directory");
            dir != nullptr && dir->is_bool() && dir->get_bool()) {
            continue;
        }
        const json::value* path = f->if_contains("path");
        if (path == nullptr || !path->is_string()) {
            return bad();
        }
        V1File out_file;
        out_file.gid = std::string(owner);
        if (const json::value* url = f->if_contains("url");
            url != nullptr && url->is_string() && !url->get_string().empty()) {
            const std::string_view u = url->get_string();
            const auto slash = u.find('/');
            if (slash == std::string_view::npos || u.substr(slash) != "/main.bin" ||
                !all_digits(u.substr(0, slash), 20)) {
                return bad();
            }
            out_file.gid = std::string(u.substr(0, slash));
        }
        std::string rel(path->get_string());
        std::ranges::replace(rel, '\\', '/');
        while (rel.starts_with('/')) {
            rel.erase(0, 1);
        }
        const json::value* support = f->if_contains("support");
        out_file.support = support != nullptr && support->is_bool() && support->get_bool();
        if (out_file.support && rel.starts_with(out_file.gid + "/")) {
            rel.erase(0, out_file.gid.size() + 1);  // pliki support bez katalogu produktu (jak w v2)
        }
        auto safe = gog_rel(rel);
        if (!safe) {
            return std::unexpected(api::ErrorCode::validation_failed);
        }
        out_file.path = std::move(*safe);
        const json::value* size = f->if_contains("size");
        out_file.size = size == nullptr ? 0 : uint_of(size).value_or(manifest::kMaxFileSize + 1);
        if (out_file.size > manifest::kMaxFileSize) {
            return bad();
        }
        if (const json::value* h = f->if_contains("hash");
            h != nullptr && h->is_string() && !h->get_string().empty()) {
            out_file.md5 = md5_hex(h);
            if (!out_file.md5) {
                return bad();
            }
        }
        if (out_file.size > 0) {
            auto offset = uint_of(f->if_contains("offset"));
            if (!offset || *offset > UINT64_MAX - out_file.size) {
                return bad();
            }
            out_file.offset = *offset;
        } else if (out_file.md5 && *out_file.md5 != crypto::md5(std::string_view{})) {
            return bad();  // pusty plik z niepustym MD5
        }
        out.push_back(std::move(out_file));
    }
    std::vector<V1Key> keys;
    for (const V1File& f : out) {
        if (f.size > 0) {
            keys.emplace_back(f.gid, f.offset, f.size);
        }
    }
    std::ranges::sort(keys);
    keys.erase(std::ranges::unique(keys).begin(), keys.end());
    for (std::size_t i = 1; i < keys.size(); ++i) {
        const auto& [g0, o0, s0] = keys[i - 1];
        const auto& [g1, o1, s1] = keys[i];
        if (g0 == g1 && o1 < o0 + s0) {
            return bad();  // R5-03: zakresy jednego `main.bin` nakładają się częściowo
        }
    }
    return out;
}

std::vector<V1Unit> v1_units(std::vector<V1Key> keys) {
    std::erase_if(keys, [](const V1Key& k) { return std::get<2>(k) == 0; });
    std::ranges::sort(keys);
    keys.erase(std::ranges::unique(keys).begin(), keys.end());
    std::vector<V1Unit> units;
    for (const auto& [gid, off, size] : keys) {
        if (!units.empty() && units.back().gid == gid) {
            auto& cur = units.back().files;
            const std::uint64_t end = cur.back().first + cur.back().second;
            if (off >= end && off - end <= kV1Gap && off + size - cur.front().first <= kV1Span) {
                cur.emplace_back(off, size);
                continue;
            }
        }
        units.push_back({gid, {{off, size}}});
    }
    return units;
}

// ------------------------------------------------------------------------------- zależności (5a-7)
bool valid_dependency_id(std::string_view id) noexcept {
    return !id.empty() && id.size() <= 64 && std::ranges::all_of(id, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
               c == '-';
    });
}

GogResult<std::vector<Dependency>> parse_dependency_repository(const json::value& v) {
    const json::object* o = v.if_object();
    const json::value* depots = o == nullptr ? nullptr : o->if_contains("depots");
    if (depots == nullptr || !depots->is_array() || depots->get_array().size() > 4096) {
        return bad();
    }
    std::vector<Dependency> out;
    for (const json::value& e : depots->get_array()) {
        const json::object* d = e.if_object();
        const json::value* id = d == nullptr ? nullptr : d->if_contains("dependencyId");
        const json::value* man = d == nullptr ? nullptr : d->if_contains("manifest");
        if (id == nullptr || !id->is_string() || !valid_dependency_id(id->get_string()) || man == nullptr ||
            !man->is_string() || man->get_string().size() != 32 || !lower_hex(man->get_string())) {
            return bad();
        }
        Dependency dep;
        dep.id = std::string(id->get_string());
        dep.manifest = std::string(man->get_string());
        if (const json::value* ex = d->if_contains("executable"); ex != nullptr && ex->is_object()) {
            const json::value* path = ex->get_object().if_contains("path");
            dep.installer = path != nullptr && path->is_string() && !path->get_string().empty();
        }
        dep.bitness = sorted_strings(d->if_contains("osBitness"), 2);
        if (std::ranges::any_of(dep.bitness, [](const std::string& b) { return b != "32" && b != "64"; })) {
            return bad();
        }
        out.push_back(std::move(dep));
    }
    return out;
}

void move_under(std::vector<CdnFile>& files, std::string_view target) {
    if (target.empty()) {
        return;
    }
    const std::string prefix =
        common::fold_path_utf8(std::string(target) + "/").value_or(std::string(target) + "/");
    if (std::ranges::all_of(files, [&](const CdnFile& f) {
            return common::fold_path_utf8(f.path).value_or(f.path).starts_with(prefix);
        })) {
        return;
    }
    for (CdnFile& f : files) {
        f.path = std::string(target) + "/" + f.path;
    }
}

}  // namespace es::srv::gog
