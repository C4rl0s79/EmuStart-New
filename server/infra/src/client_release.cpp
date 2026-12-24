#include "es/srv/infra/client_release.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <fstream>

namespace es::srv::infra {

namespace json = boost::json;

namespace {

constexpr std::size_t kMaxDocument = 16384;

std::string text(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    return v != nullptr && v->is_string() ? std::string(v->get_string()) : std::string{};
}

std::optional<json::object> object_of(std::string_view s) {
    boost::system::error_code ec;
    json::value v = json::parse(s, ec);
    return ec || !v.is_object() ? std::nullopt : std::optional(std::move(v.get_object()));
}

// Sama nazwa pliku ZIP: opis nie wskaże niczego spoza katalogu wydań.
bool plain_zip(std::string_view s) {
    return s.size() <= 100 && s.ends_with(".zip") && !s.starts_with('.') &&
           std::ranges::all_of(s, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '.' || c == '-';
           });
}

}  // namespace

std::optional<ClientRelease> find_client_release(const std::filesystem::path& clients_dir,
                                                 std::string_view platform) {
    if (platform != "windows") {
        return std::nullopt;
    }
    std::ifstream in(clients_dir / (std::string(platform) + ".json"), std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    ClientRelease out;
    out.document.resize(kMaxDocument);
    in.read(out.document.data(), static_cast<std::streamsize>(out.document.size()));
    out.document.resize(static_cast<std::size_t>(in.gcount()));
    const auto outer = object_of(out.document);
    const auto release = outer ? object_of(text(*outer, "release")) : std::nullopt;
    if (!release) {
        return std::nullopt;
    }
    const std::string name = text(*release, "file");
    out.sha256 = text(*release, "sha256");
    if (!plain_zip(name) || !crypto::sha256_from_hex(out.sha256)) {
        return std::nullopt;
    }
    out.file = clients_dir / name;
    // Bez `fs::file_size`: w STL daje fałszywy alarm clang-tidy (EnumCastOutOfRange).
    std::ifstream zip(out.file, std::ios::binary | std::ios::ate);
    out.size = zip ? static_cast<std::uint64_t>(zip.tellg()) : 0;
    const json::value* size = release->if_contains("size");
    if (out.size == 0 || size == nullptr || !size->is_int64() ||
        static_cast<std::uint64_t>(size->get_int64()) != out.size) {
        return std::nullopt;
    }
    return out;
}

}  // namespace es::srv::infra
