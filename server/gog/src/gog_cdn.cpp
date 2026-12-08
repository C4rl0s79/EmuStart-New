#include "es/srv/gog/gog_cdn.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/inflate.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/infra/content_store.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <cstring>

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
    if (!bytes.empty() && (bytes.front() == '{' || bytes.front() == '[')) {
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

std::optional<std::string> galaxy_path(std::string_view hex) {
    if ((hex.size() != 32 && hex.size() != 64) || !lower_hex(hex)) {
        return std::nullopt;
    }
    return std::string(hex.substr(0, 2)) + "/" + std::string(hex.substr(2, 2)) + "/" + std::string(hex);
}

GogResult<BuildMeta> parse_meta(const json::value& v) {
    const json::object* o = v.if_object();
    const json::value* depots = o == nullptr ? nullptr : o->if_contains("depots");
    if (depots == nullptr || !depots->is_array() || depots->get_array().size() > manifest::kMaxUnits) {
        return bad();
    }
    BuildMeta out;
    const json::value* dir = o->if_contains("installDirectory");
    if (dir == nullptr || !dir->is_string()) {
        return bad();
    }
    out.install_dir = std::string(dir->get_string());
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
        md.languages = sorted_strings(d->if_contains("languages"), 35);
        std::erase(md.languages, "*");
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
    const auto chunk_of = [](const json::value& ce) -> std::optional<CdnChunk> {
        const json::object* c = ce.if_object();
        auto md5c = md5_hex(c == nullptr ? nullptr : c->if_contains("compressedMd5"));
        auto size = uint_of(c == nullptr ? nullptr : c->if_contains("size"));
        auto csize = uint_of(c == nullptr ? nullptr : c->if_contains("compressedSize"));
        // R5-03: rozmiary z manifestu ograniczone, zanim cokolwiek zostanie pobrane.
        if (!md5c || !size || !csize || *size == 0 || *size > manifest::kMaxChunkSize || *csize == 0 ||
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
            auto c = chunk_of(ce);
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
        auto safe = common::safe_rel(rel);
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

}  // namespace es::srv::gog
