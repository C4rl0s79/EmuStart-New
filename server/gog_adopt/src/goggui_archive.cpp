#include "es/srv/gog_adopt/goggui_archive.hpp"

#include "es/common/error_text.hpp"
#include "es/common/path.hpp"
#include "es/manifest/canonical.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/infra/content_store.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <span>
#include <system_error>
#include <utility>

namespace es::srv::gog_adopt {

namespace {

namespace fs = std::filesystem;
namespace json = boost::json;

constexpr std::string_view kFormat = "goggui-depot-archive";
constexpr std::string_view kServerFormat = "es-server-gog-store";
constexpr std::int64_t kVersion = 1;
constexpr std::size_t kMaxRecordBytes = std::size_t{1} << 20U;

std::unexpected<ArchiveError> fail(ArchiveErrc code, std::string message) {
    return std::unexpected(ArchiveError{code, std::move(message)});
}

bool digits(std::string_view s) noexcept {
    return !s.empty() && s.size() <= 20 &&
           std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}

// Identyfikator manifestu jak `_SAFE_ID` w GogGui, min. 4 znaki (dwa poziomy katalogów).
bool manifest_id(std::string_view s) noexcept {
    return s.size() >= 4 && s.size() <= 128 && std::ranges::all_of(s, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '_' || c == '-' || c == '.';
           });
}

// Treść pliku (bez blokowania zapisu innym: ifstream otwiera z pełnym współdzieleniem); nullopt = brak pliku.
template <class Buf = std::string>
ArchiveResult<std::optional<Buf>> read_file(const fs::path& p, std::size_t limit) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) {
        std::error_code ec;
        if (!fs::exists(p, ec) && !ec) {
            return std::nullopt;
        }
        return fail(ArchiveErrc::io_error, "nie można otworzyć pliku");
    }
    const auto end = in.tellg();
    if (end < 0 || static_cast<std::uint64_t>(end) > limit) {
        return fail(ArchiveErrc::unsupported_format, "plik większy niż limit");
    }
    const auto size = static_cast<std::size_t>(end);
    in.seekg(0);
    Buf out(size, {});
    in.read(
        reinterpret_cast<char*>(out.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bajty
        static_cast<std::streamsize>(out.size()));
    if (static_cast<std::size_t>(in.gcount()) != out.size()) {  // plik skrócony w trakcie odczytu
        return fail(ArchiveErrc::io_error, "błąd odczytu");
    }
    return out;
}

std::optional<json::value> parse_json(std::string_view text) {
    boost::system::error_code ec;
    json::value v = json::parse(text, ec);
    return ec ? std::nullopt : std::optional<json::value>(std::move(v));
}

std::string_view str_field(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    return v != nullptr && v->is_string() ? std::string_view(v->get_string()) : std::string_view();
}

// Rekord buildu; nullopt = pominięty (zły JSON, obcy format, zły identyfikator manifestu).
std::optional<BuildRecord> parse_record(std::string_view text, std::string pid, std::string build) {
    auto v = parse_json(text);
    const json::object* o = v ? v->if_object() : nullptr;
    if (o == nullptr || str_field(*o, "format") != kFormat) {
        return std::nullopt;
    }
    BuildRecord r;
    r.product_id = std::move(pid);
    r.build_id = std::move(build);
    r.complete = str_field(*o, "state") == "complete";
    for (const auto& [key, dependency] : {std::pair{"depots", false}, std::pair{"dependencies", true}}) {
        const json::value* list = o->if_contains(key);
        if (list == nullptr || list->is_null()) {
            continue;
        }
        if (!list->is_array()) {
            return std::nullopt;
        }
        for (const json::value& d : list->get_array()) {
            const json::object* dobj = d.if_object();
            const std::string_view id = dobj == nullptr ? std::string_view() : str_field(*dobj, "manifest");
            if (!manifest_id(id)) {
                return std::nullopt;
            }
            r.manifests.push_back({dependency, std::string(id)});
        }
    }
    return r;
}

}  // namespace

bool pending_cleanup(std::string_view phase) noexcept {
    return phase == "committed" || phase == "cleanup" || phase == "cleanup_failed";
}

ArchiveResult<GogGuiArchive> GogGuiArchive::open(fs::path root, std::string_view server_id) {
    auto text = read_file(root / "archive.json", kMaxRecordBytes);
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    if (!*text) {
        return fail(ArchiveErrc::not_archive, "brak archive.json");
    }
    auto v = parse_json(**text);
    const json::object* o = v ? v->if_object() : nullptr;
    const json::value* ver = o == nullptr ? nullptr : o->if_contains("version");
    const bool ours = o != nullptr && !server_id.empty() && str_field(*o, "format") == kServerFormat &&
                      str_field(*o, "server_id") == server_id;
    if (o == nullptr || (str_field(*o, "format") != kFormat && !ours)) {
        return fail(ArchiveErrc::unsupported_format, "archive.json: obcy format");
    }
    if (ver == nullptr || !ver->is_int64() || ver->get_int64() != kVersion) {
        return fail(ArchiveErrc::unsupported_format, "archive.json: nieobsługiwana wersja");
    }
    return GogGuiArchive(std::move(root));
}

ArchiveResult<ArchiveScan> GogGuiArchive::scan() const {
    ArchiveScan out;
    std::error_code ec;
    for (fs::directory_iterator pd(root_ / "products", ec), end; !ec && pd != end; pd.increment(ec)) {
        if (!pd->is_directory(ec)) {
            continue;
        }
        const std::string pid = common::utf8_of(pd->path().filename());
        if (!digits(pid)) {
            ++out.rejected;
            continue;
        }
        for (fs::directory_iterator f(pd->path(), ec); !ec && f != end; f.increment(ec)) {
            const std::string name = common::utf8_of(f->path().filename());
            if (!name.ends_with(".json") || name.ends_with(".meta.json")) {
                continue;
            }
            std::string build = name.substr(0, name.size() - 5);
            auto text = digits(build) ? read_file(f->path(), kMaxRecordBytes)
                                      : ArchiveResult<std::optional<std::string>>(std::nullopt);
            if (!text) {
                return std::unexpected(std::move(text.error()));
            }
            auto rec = *text ? parse_record(**text, pid, build) : std::nullopt;
            if (!rec) {
                ++out.rejected;
                continue;
            }
            std::error_code mec;
            rec->has_meta = fs::is_regular_file(pd->path() / (build + ".meta.json"), mec);
            out.records.push_back(std::move(*rec));
        }
    }
    if (ec && ec != std::errc::no_such_file_or_directory) {
        return fail(ArchiveErrc::io_error, "products: " + es::common::error_text(ec));
    }
    ec.clear();
    for (fs::directory_iterator f(root_ / "migrations", ec), end; !ec && f != end; f.increment(ec)) {
        const std::string name = common::utf8_of(f->path().filename());
        if (!name.ends_with(".json")) {
            continue;
        }
        const std::string pid = name.substr(0, name.size() - 5);
        auto text = digits(pid) ? read_file(f->path(), kMaxRecordBytes)
                                : ArchiveResult<std::optional<std::string>>(std::nullopt);
        if (!text) {
            return std::unexpected(std::move(text.error()));
        }
        auto v = *text ? parse_json(**text) : std::nullopt;
        const json::object* o = v ? v->if_object() : nullptr;
        if (o == nullptr) {
            ++out.rejected;
            continue;
        }
        out.journals.push_back({pid, std::string(str_field(*o, "phase"))});
    }
    if (ec && ec != std::errc::no_such_file_or_directory) {
        return fail(ArchiveErrc::io_error, "migrations: " + es::common::error_text(ec));
    }
    return out;
}

ArchiveResult<std::optional<std::vector<gog::CdnChunk>>> GogGuiArchive::manifest_chunks(
    const ManifestRef& m) const {
    if (!manifest_id(m.id)) {
        return fail(ArchiveErrc::unsupported_format, "identyfikator manifestu");
    }
    auto text = read_file(manifest_path(m), manifest::kMaxDocumentBytes);
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    if (!*text) {
        return std::nullopt;
    }
    auto v = parse_json(**text);
    auto content = v ? gog::parse_depot_manifest(*v)
                     : gog::GogResult<gog::DepotContent>(std::unexpected(api::ErrorCode::unsupported_format));
    if (!content) {
        return fail(ArchiveErrc::unsupported_format, "manifest " + m.id);
    }
    std::vector<gog::CdnChunk> out = std::move(content->sfc);
    for (auto& f : content->files) {
        std::ranges::move(f.chunks, std::back_inserter(out));
    }
    return out;
}

fs::path GogGuiArchive::manifest_path(const ManifestRef& m) const {
    return root_ / "manifests" / (m.dependency ? "dep" : "depot") / m.id.substr(0, 2) / m.id.substr(2, 2) /
           (m.id + ".json");
}

fs::path GogGuiArchive::chunk_path(const crypto::Md5Digest& md5c) const {
    return root_ / infra::ContentStore::gog_chunk_rel(md5c);
}

ChunkState GogGuiArchive::check_chunk(const gog::CdnChunk& c) const {
    auto bytes = read_file<std::vector<std::uint8_t>>(
        chunk_path(c.md5c), static_cast<std::size_t>(manifest::max_zlib_csize(c.size)));
    if (bytes && !*bytes) {
        return ChunkState::missing;
    }
    if (!bytes) {
        return ChunkState::corrupt;  // za duży albo nieczytelny
    }
    return infra::ContentStore::verify_gog_chunk(**bytes, c.md5c, c.size, c.md5) ? ChunkState::ok
                                                                                 : ChunkState::corrupt;
}

}  // namespace es::srv::gog_adopt
