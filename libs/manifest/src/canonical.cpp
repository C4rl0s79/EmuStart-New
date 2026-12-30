#include "es/manifest/canonical.hpp"

#include "es/common/utf8.hpp"

#include <boost/json/error.hpp>
#include <boost/json/parse.hpp>
#include <boost/json/parse_options.hpp>

#include <algorithm>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unicode/unorm2.h>
#endif

namespace es::manifest {

namespace json = boost::json;

std::string_view to_string(ManifestErrc code) noexcept {
    switch (code) {
        case ManifestErrc::unsupported_format:
            return "unsupported_format";
        case ManifestErrc::non_canonical:
            return "non_canonical";
        case ManifestErrc::invalid_path:
            return "invalid_path";
        case ManifestErrc::duplicate_path:
            return "duplicate_path";
        case ManifestErrc::path_prefix_conflict:
            return "path_prefix_conflict";
        case ManifestErrc::chunk_gap:
            return "chunk_gap";
        case ManifestErrc::chunk_overlap:
            return "chunk_overlap";
        case ManifestErrc::size_mismatch:
            return "size_mismatch";
        case ManifestErrc::limit_exceeded:
            return "limit_exceeded";
        case ManifestErrc::decompression_limit:
            return "decompression_limit";
        case ManifestErrc::ambiguous_path:
            return "ambiguous_path";
        case ManifestErrc::hash_mismatch:
            return "hash_mismatch";
    }
    return {};
}

bool is_nfc(std::string_view utf8) {
    if (utf8.empty()) {
        return true;
    }
    // Same znaki ASCII są zawsze w NFC; to zdecydowana większość ścieżek, więc bez wywołania systemowego.
    if (std::ranges::all_of(utf8, [](char c) { return static_cast<unsigned char>(c) < 0x80U; })) {
        return true;
    }
    auto wide = common::utf8_to_utf16(utf8);
    if (!wide) {
        return false;
    }
#ifdef _WIN32
    static_assert(sizeof(wchar_t) == sizeof(char16_t));
    return IsNormalizedString(NormalizationC,
                              reinterpret_cast<LPCWSTR>(wide->data()),  // NOLINT: UTF-16 Windows
                              static_cast<int>(wide->size())) != FALSE;
#else
    UErrorCode err = U_ZERO_ERROR;
    const UNormalizer2* nfc = unorm2_getNFCInstance(&err);
    const UBool ok = unorm2_isNormalized(nfc, wide->data(), static_cast<std::int32_t>(wide->size()), &err);
    return U_SUCCESS(err) && ok;
#endif
}

std::optional<std::string> to_nfc(std::string_view utf8) {
    if (is_nfc(utf8)) {  // także: poprawne UTF-8
        return std::string(utf8);
    }
    auto wide = common::utf8_to_utf16(utf8);
    if (!wide) {
        return std::nullopt;
    }
#ifdef _WIN32
    const auto* src = reinterpret_cast<LPCWSTR>(wide->data());  // NOLINT: UTF-16 Windows
    const int len = static_cast<int>(wide->size());
    int need = NormalizeString(NormalizationC, src, len, nullptr, 0);
    for (int attempt = 0; need > 0 && attempt < 4; ++attempt) {  // rozmiar jest szacunkiem (dokumentacja)
        std::u16string out(static_cast<std::size_t>(need), u'\0');
        const int got =
            NormalizeString(NormalizationC, src, len, reinterpret_cast<LPWSTR>(out.data()),  // NOLINT
                            need);
        if (got > 0) {
            out.resize(static_cast<std::size_t>(got));
            auto back = common::utf16_to_utf8(out);
            return back ? std::optional<std::string>(std::move(*back)) : std::nullopt;
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
            return std::nullopt;
        }
        need = -got;
    }
    return std::nullopt;
#else
    UErrorCode err = U_ZERO_ERROR;
    const UNormalizer2* nfc = unorm2_getNFCInstance(&err);
    std::u16string out(wide->size() * 3, u'\0');  // NFC wydłuża UTF-16 najwyżej trzykrotnie
    const std::int32_t got = unorm2_normalize(nfc, wide->data(), static_cast<std::int32_t>(wide->size()),
                                              out.data(), static_cast<std::int32_t>(out.size()), &err);
    if (U_FAILURE(err)) {
        return std::nullopt;
    }
    out.resize(static_cast<std::size_t>(got));
    auto back = common::utf16_to_utf8(out);
    return back ? std::optional<std::string>(std::move(*back)) : std::nullopt;
#endif
}

namespace {

bool has_control(std::string_view s) noexcept {
    return std::ranges::any_of(s, [](char c) { return static_cast<unsigned char>(c) < 0x20U; });
}

MResult<void> append_string(std::string& out, std::string_view s) {
    if (has_control(s)) {
        return fail(ManifestErrc::non_canonical, "znak sterujący U+0000-U+001F w tekście");
    }
    if (!common::is_valid_utf8(s)) {
        return fail(ManifestErrc::non_canonical, "niepoprawne UTF-8");
    }
    if (!is_nfc(s)) {
        return fail(ManifestErrc::non_canonical, "tekst nie jest w NFC");
    }
    out.push_back('"');
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return {};
}

MResult<void> append_value(std::string& out, const json::value& v, std::size_t depth) {
    if (depth > kMaxJsonDepth) {
        return fail(ManifestErrc::limit_exceeded, "zbyt głęboki dokument");
    }
    switch (v.kind()) {
        case json::kind::null:
            return fail(ManifestErrc::non_canonical, "null zamiast pominięcia pola");
        case json::kind::double_:
            return fail(ManifestErrc::non_canonical, "liczba niecałkowita");
        case json::kind::bool_:
            out += v.get_bool() ? "true" : "false";
            return {};
        case json::kind::int64: {
            const std::int64_t n = v.get_int64();
            if (n < 0 || static_cast<std::uint64_t>(n) > kMaxSafeInteger) {
                return fail(ManifestErrc::non_canonical, "liczba poza zakresem 0..2^53-1");
            }
            out += std::to_string(n);
            return {};
        }
        case json::kind::uint64: {
            const std::uint64_t n = v.get_uint64();
            if (n > kMaxSafeInteger) {
                return fail(ManifestErrc::non_canonical, "liczba poza zakresem 0..2^53-1");
            }
            out += std::to_string(n);
            return {};
        }
        case json::kind::string:
            return append_string(out, v.get_string());
        case json::kind::array: {
            out.push_back('[');
            bool first = true;
            for (const json::value& item : v.get_array()) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                if (auto r = append_value(out, item, depth + 1); !r) {
                    return r;
                }
            }
            out.push_back(']');
            return {};
        }
        case json::kind::object: {
            const json::object& obj = v.get_object();
            std::vector<const json::key_value_pair*> entries;
            entries.reserve(obj.size());
            for (const auto& kv : obj) {
                entries.push_back(&kv);
            }
            // Kolejność bajtowa: std::char_traits<char>::lt porównuje jako unsigned char.
            std::ranges::sort(entries, [](const json::key_value_pair* a, const json::key_value_pair* b) {
                return std::string_view(a->key()) < std::string_view(b->key());
            });
            out.push_back('{');
            bool first = true;
            for (const json::key_value_pair* kv : entries) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                if (auto r = append_string(out, kv->key()); !r) {
                    return r;
                }
                out.push_back(':');
                if (auto r = append_value(out, kv->value(), depth + 1); !r) {
                    return r;
                }
            }
            out.push_back('}');
            return {};
        }
    }
    return fail(ManifestErrc::non_canonical, "nieznany rodzaj wartości");
}

}  // namespace

MResult<std::string> to_canonical(const json::value& value) {
    std::string out;
    if (auto r = append_value(out, value, 1); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return out;
}

MResult<json::value> parse_canonical(std::string_view bytes) {
    if (bytes.size() > kMaxDocumentBytes) {
        return fail(ManifestErrc::limit_exceeded, "dokument większy niż 256 MiB");
    }
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        return fail(ManifestErrc::non_canonical, "BOM");
    }
    json::parse_options opts;
    opts.max_depth = kMaxJsonDepth;
    opts.allow_comments = false;
    opts.allow_trailing_commas = false;
    opts.allow_invalid_utf8 = false;
    opts.numbers = json::number_precision::precise;
    boost::system::error_code ec;
    json::value v = json::parse(bytes, ec, json::storage_ptr{}, opts);
    if (ec == json::error::too_deep) {
        return fail(ManifestErrc::limit_exceeded, "zbyt głęboki dokument");
    }
    if (ec) {
        return fail(ManifestErrc::non_canonical, "niepoprawny JSON");
    }
    auto again = to_canonical(v);
    if (!again) {
        return std::unexpected(std::move(again.error()));
    }
    // Duplikat klucza, białe znaki, inna kolejność, `-0`, `1.0`, wiodące zero, escape: inne bajty.
    if (*again != bytes) {
        return fail(ManifestErrc::non_canonical, "ponowny zapis daje inne bajty");
    }
    return v;
}

}  // namespace es::manifest
