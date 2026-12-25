#include "es/srv/domain/library.hpp"

#include <charconv>

namespace es::srv::domain {

namespace {

std::string to_hex(const Sha256& digest) {
    static constexpr std::string_view kDigits = "0123456789abcdef";
    std::string out;
    out.reserve(digest.size() * 2);
    for (const std::uint8_t b : digest) {
        out.push_back(kDigits[b >> 4U]);
        out.push_back(kDigits[b & 0x0FU]);
    }
    return out;
}

// Liczba dziesiętna bez znaku i bez zer wiodących (poza "0"), ≤ 2^53 - 1.
std::optional<std::int64_t> read_number(std::string_view s) noexcept {
    if (s.empty() || s.size() > 16 || (s.size() > 1 && s.front() == '0')) {
        return std::nullopt;
    }
    std::int64_t v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size() || v < 0 || v > api::kMaxId) {
        return std::nullopt;
    }
    return v;
}

}  // namespace

std::optional<GameKeyParts> split_game_key(std::string_view key) {
    if (!api::valid_game_key(key)) {
        return std::nullopt;
    }
    const auto colon = key.find(':');
    const auto source = api::parse<api::GameSource>(key.substr(0, colon));
    if (!source) {
        return std::nullopt;
    }
    return GameKeyParts{*source, std::string(key.substr(colon + 1))};
}

api::LibraryItem to_item(const Game& game) {
    api::LibraryItem item;
    item.id = game.key;
    item.source = game.source;
    item.system_id = game.system_id;
    item.title = game.title;
    item.sort_title = game.sort_title;
    item.year = game.year;
    item.genres = game.genres;
    item.players = game.players;
    item.developer = game.developer;
    item.regions = game.regions;
    item.size = game.size;
    if (game.cover_sha256) {
        item.cover_sha256 = to_hex(*game.cover_sha256);
    }
    for (std::size_t i = 0; i < api::EnumTraits<api::GameFlag>::count; ++i) {
        const auto flag = static_cast<api::GameFlag>(i);
        if ((game.flags & api::mask_bit(flag)) != 0U) {
            item.flags.push_back(flag);
        }
    }
    item.rev = game.rev;
    return item;
}

std::uint32_t flags_mask(const std::vector<api::GameFlag>& flags) noexcept {
    std::uint32_t mask = 0;
    for (const api::GameFlag f : flags) {
        mask |= api::mask_bit(f);
    }
    return mask;
}

std::string encode_cursor(const LibraryCursor& cursor) {
    if (const auto* s = std::get_if<SnapshotCursor>(&cursor)) {
        return "s" + std::to_string(s->rev) + "-" + std::to_string(s->after_id);
    }
    return "d" + std::to_string(std::get<DeltaCursor>(cursor).after_rev);
}

std::optional<LibraryCursor> decode_cursor(std::string_view text) noexcept {
    if (text.size() < 2) {
        return std::nullopt;
    }
    const char mode = text.front();
    text.remove_prefix(1);
    if (mode == 'd') {
        const auto rev = read_number(text);
        return rev ? std::optional<LibraryCursor>(DeltaCursor{*rev}) : std::nullopt;
    }
    if (mode != 's') {
        return std::nullopt;
    }
    const std::size_t dash = text.find('-');
    if (dash == std::string_view::npos) {
        return std::nullopt;
    }
    const auto rev = read_number(text.substr(0, dash));
    const auto id = read_number(text.substr(dash + 1));
    if (!rev || !id || *id < 1) {
        return std::nullopt;
    }
    return LibraryCursor{SnapshotCursor{*rev, *id}};
}

}  // namespace es::srv::domain
