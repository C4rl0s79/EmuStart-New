#include "es/srv/domain/description.hpp"

#include <algorithm>
#include <utility>

namespace es::srv::domain {

namespace {

bool is_space(unsigned char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == 0xA0;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && is_space(static_cast<unsigned char>(s.front()))) {
        s.remove_prefix(1);
    }
    while (!s.empty() && is_space(static_cast<unsigned char>(s.back()))) {
        s.remove_suffix(1);
    }
    return s;
}

}  // namespace

std::vector<DescriptionKey> find_keys(std::string_view text) {
    constexpr std::string_view kPrefix = "product_";
    std::vector<DescriptionKey> out;
    for (std::size_t at = text.find(kPrefix); at != std::string_view::npos; at = text.find(kPrefix, at + 1)) {
        std::string_view rest = text.substr(at + kPrefix.size());
        DescriptionRef ref;
        if (rest.starts_with("description_")) {
            rest.remove_prefix(12);
        } else if (rest.starts_with("feature_")) {
            ref.feature = true;
            rest.remove_prefix(8);
        } else {
            continue;
        }
        const auto digits = static_cast<std::size_t>(
            std::ranges::find_if(rest, [](char c) { return c < '0' || c > '9'; }) - rest.begin());
        if (digits == 0) {
            continue;
        }
        ref.product_id = std::string(rest.substr(0, digits));
        const std::size_t len = text.size() - at - rest.size() + digits;
        out.push_back({at, len, std::move(ref)});
        at += len - 1;
    }
    return out;
}

std::optional<DescriptionRef> find_reference(std::string_view text) {
    text = trim(text);
    auto keys = find_keys(text);
    if (keys.size() != 1 || keys[0].pos != 0 || keys[0].len != text.size() ||
        keys[0].ref.product_id.size() < 6 || keys[0].ref.product_id.size() > 12) {
        return std::nullopt;
    }
    return std::move(keys[0].ref);
}

std::optional<DescriptionRef> find_reference(const std::vector<api::DescriptionBlock>& blocks) {
    for (const api::DescriptionBlock& b : blocks) {
        std::string joined;
        for (const api::DescriptionSpan& s : b.spans) {
            joined += s.t;
        }
        if (auto ref = find_reference(joined)) {
            return ref;
        }
    }
    return std::nullopt;
}

std::string text_as_html(std::string_view text) {
    std::string out;
    for (const char c : text) {
        switch (c) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '\n':
                out += "<br>";
                break;
            default:
                out.push_back(c);
        }
    }
    return out;
}

int source_rank(api::DescriptionSource source) noexcept {
    switch (source) {
        case api::DescriptionSource::manual:
            return 0;
        case api::DescriptionSource::gog:
            return 1;
        case api::DescriptionSource::steam:
            return 2;
        case api::DescriptionSource::launchbox:
            return 3;
        case api::DescriptionSource::igdb:
            return 4;
        case api::DescriptionSource::local_file:
            return 5;
    }
    return 6;
}

}  // namespace es::srv::domain
