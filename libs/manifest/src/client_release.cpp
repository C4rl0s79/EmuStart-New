#include "es/manifest/client_release.hpp"

#include "es/crypto/ed25519.hpp"
#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <charconv>
#include <span>
#include <utility>

namespace es::manifest {

namespace {

namespace json = boost::json;

constexpr std::uint64_t kMaxZip = 1ULL << 30U;

std::optional<json::object> object_of(std::string_view text) {
    boost::system::error_code ec;
    json::value v = json::parse(text, ec);
    return ec || !v.is_object() ? std::nullopt : std::optional(std::move(v.get_object()));
}

std::string text(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    return v != nullptr && v->is_string() ? std::string(v->get_string()) : std::string{};
}

std::int64_t number(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    return v != nullptr && v->is_int64() ? v->get_int64() : -1;
}

std::optional<json::object> outer_of(std::string_view document) {
    return document.size() > kMaxClientRelease ? std::nullopt : object_of(document);
}

// Sama nazwa pliku paczki: opis nie wskaże niczego spoza katalogu wydań.
bool plain_release_file(std::string_view s, std::string_view platform) {
    const std::string_view ext = platform == "android" ? ".apk" : ".zip";
    return s.size() <= 100 && s.ends_with(ext) && !s.starts_with('.') && std::ranges::all_of(s, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                      c == '.' || c == '-';
           });
}

std::expected<ClientRelease, std::string> fields_of(std::string_view signed_text, std::string_view product,
                                                    std::string_view platform) {
    const auto release = object_of(signed_text);
    if (!release || number(*release, "api") != 1 || text(*release, "product") != product ||
        text(*release, "platform") != platform) {
        return std::unexpected("to nie jest program dla tego urządzenia");
    }
    const std::int64_t size = number(*release, "size");
    ClientRelease out{text(*release, "version"), static_cast<std::uint64_t>(size), text(*release, "sha256"),
                      text(*release, "file"), text(*release, "server_min")};
    if (!parse_version(out.version) || !crypto::sha256_from_hex(out.sha256) || size <= 0 ||
        out.size > kMaxZip || !plain_release_file(out.file, platform)) {
        return std::unexpected("zły opis");
    }
    return out;
}

}  // namespace

std::optional<ProgramVersion> parse_version(std::string_view text) {
    ProgramVersion out{};
    const char* p = text.data();
    const char* const end = p + text.size();
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (i > 0) {
            if (p == end || *p != '.') {
                return std::nullopt;
            }
            ++p;
        }
        const auto r = std::from_chars(p, end, out.at(i));
        if (r.ec != std::errc{}) {
            return std::nullopt;
        }
        p = r.ptr;
    }
    return p == end ? std::optional(out) : std::nullopt;
}

std::expected<ClientRelease, std::string> read_client_release(std::string_view document,
                                                              std::string_view platform) {
    const auto outer = outer_of(document);
    return outer ? fields_of(text(*outer, "release"), kClientProduct, platform)
                 : std::unexpected(std::string("zły opis"));
}

std::expected<ClientRelease, std::string> parse_client_release(std::string_view document,
                                                               std::string_view key_hex,
                                                               std::string_view product,
                                                               std::string_view platform) {
    const auto outer = outer_of(document);
    if (!outer) {
        return std::unexpected("zły opis");
    }
    const std::string signed_text = text(*outer, "release");
    const auto signature = crypto::from_hex(text(*outer, "signature"));
    const auto key = crypto::from_hex(key_hex);
    if (!signature || !key ||
        !crypto::ed25519_verify(
            *key,
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bajty podpisanego tekstu
            std::span(reinterpret_cast<const std::uint8_t*>(signed_text.data()), signed_text.size()),
            *signature)) {
        return std::unexpected("zły podpis");
    }
    return fields_of(signed_text, product, platform);
}

}  // namespace es::manifest
