#include "xml_elements.hpp"

#include "es/common/utf8.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <optional>
#include <utility>
#include <vector>

namespace es::srv::emu {

namespace {

constexpr std::size_t kMaxElement = std::size_t{4} << 20U;

std::optional<char32_t> numeric_entity(std::string_view body) {  // „#10” albo „#xA”
    body.remove_prefix(1);
    const bool hex = body.starts_with('x') || body.starts_with('X');
    if (hex) {
        body.remove_prefix(1);
    }
    std::uint32_t cp = 0;
    const auto [end, ec] = std::from_chars(body.data(), body.data() + body.size(), cp, hex ? 16 : 10);
    if (ec != std::errc{} || end != body.data() + body.size() || cp == 0 || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF)) {
        return std::nullopt;
    }
    return static_cast<char32_t>(cp);
}

}  // namespace

std::string xml_text(std::string_view s) {
    static constexpr std::pair<std::string_view, char> kEntities[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
    std::string out;
    out.reserve(s.size());
    while (!s.empty()) {
        if (s.front() == '&') {
            const auto* hit =
                std::ranges::find_if(kEntities, [&](const auto& e) { return s.starts_with(e.first); });
            if (hit != std::end(kEntities)) {
                out.push_back(hit->second);
                s.remove_prefix(hit->first.size());
                continue;
            }
            const std::size_t end = s.substr(0, 12).find(';');
            if (s.starts_with("&#") && end != std::string_view::npos) {
                if (const auto cp = numeric_entity(s.substr(1, end - 1))) {
                    out += common::utf32_to_utf8(std::u32string(1, *cp));
                    s.remove_prefix(end + 1);
                    continue;
                }
            }
        }
        out.push_back(s.front());
        s.remove_prefix(1);
    }
    return out;
}

std::string xml_child(std::string_view element, std::string_view name) {
    const std::string open = "<" + std::string(name) + ">";
    const auto from = element.find(open);
    if (from == std::string_view::npos) {
        return {};
    }
    const std::string_view rest = element.substr(from + open.size());
    return xml_text(rest.substr(0, rest.find('<')));
}

std::expected<void, std::string> for_each_xml_element(
    const std::filesystem::path& file, std::span<const XmlElement> elements,
    const std::function<void(std::size_t, std::string_view)>& fn) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::unexpected("brak listy gier");
    }
    std::string buffer;
    std::string block(std::size_t{1} << 20U, '\0');
    while (in) {
        in.read(block.data(), static_cast<std::streamsize>(block.size()));
        buffer.append(block.data(), static_cast<std::size_t>(in.gcount()));
        // Następne wystąpienie każdego znacznika; szukane od nowa dopiero po jego minięciu.
        std::vector<std::size_t> next;
        for (const XmlElement& e : elements) {
            next.push_back(buffer.find(e.open));
        }
        std::size_t from = 0;
        while (true) {
            const auto it = std::ranges::min_element(next);
            const std::size_t open = *it;
            if (open == std::string::npos) {
                from = std::max(from,
                                buffer.size() - std::min<std::size_t>(buffer.size(), 32));  // urwany znacznik
                break;
            }
            const auto which = static_cast<std::size_t>(it - next.begin());
            const std::string_view end = elements[which].close;
            const std::size_t close = buffer.find(end, open);
            if (close == std::string::npos) {
                from = open;
                break;
            }
            fn(which, std::string_view(buffer).substr(open, close - open));
            from = close + end.size();
            for (std::size_t i = 0; i < next.size(); ++i) {
                if (next[i] < from) {
                    next[i] = buffer.find(elements[i].open, from);
                }
            }
        }
        buffer.erase(0, from);
        if (buffer.size() > kMaxElement) {
            return std::unexpected("lista gier ma nieznany format");
        }
    }
    return {};
}

}  // namespace es::srv::emu
