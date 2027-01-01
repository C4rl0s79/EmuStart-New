#include "es/srv/emu/arcade_categories.hpp"

#include "es/api/enums.hpp"
#include "es/common/path.hpp"
#include "es/srv/infra/library_store.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <optional>
#include <string_view>
#include <system_error>

namespace es::srv::emu {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

std::optional<fs::path> find_ci(const fs::path& dir, std::string_view want_lower) {
    std::error_code ec;
    // Bez `fs::is_directory` / `is_regular_file`: w MSVC STL dają fałszywy alarm clang-tidy
    // (EnumCastOutOfRange).
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (lower(common::utf8_of(it->path().filename())) == want_lower) {
            return it->path();
        }
    }
    return std::nullopt;
}

std::string file_sig(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        return {};
    }
    std::uint64_t hash = 14695981039346656037ULL;
    std::uint64_t total = 0;
    std::array<char, 8192> buf{};
    while (in.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in.gcount() > 0) {
        const auto n = static_cast<std::size_t>(in.gcount());
        total += n;
        for (std::size_t i = 0; i < n; ++i) {
            hash ^= static_cast<unsigned char>(buf[i]);
            hash *= 1099511628211ULL;
        }
    }
    return std::to_string(total) + ":" + std::to_string(hash);
}

std::string map_genre(std::string_view top_lower) {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 19> kMap{{
        {"fighter", "Fighting"},
        {"platform", "Platform"},
        {"climbing", "Platform"},
        {"shooter", "Shooter"},
        {"ttl * shooter", "Shooter"},
        {"puzzle", "Puzzle"},
        {"driving", "Racing"},
        {"ttl * driving", "Racing"},
        {"sports", "Sports"},
        {"ttl * sports", "Sports"},
        {"simulation", "Simulation"},
        {"quiz", "Quiz & Trivia"},
        {"ttl * quiz", "Quiz & Trivia"},
        {"music game", "Music"},
        {"card games", "Card & Board Game"},
        {"board game", "Card & Board Game"},
        {"tabletop", "Card & Board Game"},
        {"arcade", "Arcade"},
        {"maze", "Arcade"},
    }};
    for (const auto& [k, v] : kMap) {
        if (top_lower == k) {
            return std::string(v);
        }
    }
    if (top_lower == "ttl * maze" || top_lower == "ball & paddle" || top_lower == "ttl * ball & paddle" ||
        top_lower == "multigame" || top_lower == "multiplay") {
        return "Arcade";
    }
    return {};
}

std::uint32_t map_flags(std::string_view full_lower, std::string_view top_lower) {
    using F = api::GameFlag;
    std::uint32_t f = 0;
    if (full_lower.find("* mature *") != std::string_view::npos) {
        f |= api::mask_bit(F::mature);
    }
    if (full_lower.find("mahjong") != std::string_view::npos) {
        f |= api::mask_bit(F::mahjong);
    }
    if (top_lower == "casino" || top_lower == "gambling" || top_lower == "slot machine" ||
        top_lower == "medal game" || top_lower == "redemption game") {
        f |= api::mask_bit(F::casino);
    }
    if (top_lower == "quiz" || top_lower == "ttl * quiz") {
        f |= api::mask_bit(F::quiz);
    }
    static constexpr std::array<std::string_view, 27> kNonArcade{{
        "system",
        "computer",
        "computer graphic workstation",
        "calculator",
        "digital camera",
        "game console",
        "game console/computer",
        "handheld",
        "medical equipment",
        "music player",
        "musical instrument",
        "musical instrument accessory",
        "non arcade",
        "player",
        "printer",
        "radio",
        "road indicator",
        "robot",
        "tablet",
        "telephone",
        "tv bundle",
        "utilities",
        "watch",
        "electromechanical",
        "luna park",
        "whac-a-mole",
        "bartop",
    }};
    if (std::ranges::contains(kNonArcade, top_lower)) {
        f |= api::mask_bit(F::non_arcade);
    }
    return f;
}

void parse_catver(const fs::path& file, ArcadeCategories& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return;
    }
    bool in_category = false;
    std::string line;
    while (std::getline(in, line)) {
        const std::string_view s = trim(line);
        if (s.empty() || s.front() == ';') {
            continue;
        }
        if (s.front() == '[') {
            in_category = lower(s) == "[category]";
            continue;
        }
        if (!in_category) {
            continue;
        }
        const auto eq = s.find('=');
        if (eq == std::string_view::npos || eq == 0) {
            continue;
        }
        std::string set = lower(trim(s.substr(0, eq)));
        const std::string cat_lower = lower(trim(s.substr(eq + 1)));
        if (set.empty() || cat_lower.empty()) {
            continue;
        }
        const auto slash = cat_lower.find(" / ");
        const std::string_view top = trim(std::string_view(cat_lower).substr(0, slash));
        ArcadeCategory& entry = out.sets[std::move(set)];
        entry.flags |= map_flags(cat_lower, top);
        if (entry.genre.empty()) {
            entry.genre = map_genre(top);
        }
    }
}

void parse_mature(const fs::path& file, ArcadeCategories& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return;
    }
    bool in_root = false;
    std::string line;
    while (std::getline(in, line)) {
        const std::string_view s = trim(line);
        if (s.empty() || s.front() == ';') {
            continue;
        }
        if (s.front() == '[') {
            in_root = lower(s) == "[root_folder]";
            continue;
        }
        if (!in_root) {
            continue;
        }
        out.sets[lower(s)].flags |= api::mask_bit(api::GameFlag::mature);
    }
}

}  // namespace

ArcadeCategories load_arcade_categories(const fs::path& dir) {
    ArcadeCategories out;
    if (const auto catver = find_ci(dir, "catver.ini")) {
        parse_catver(*catver, out);
        out.signature += "c:" + file_sig(*catver) + ";";
    }
    if (const auto mature = find_ci(dir, "mature.ini")) {
        parse_mature(*mature, out);
        out.signature += "m:" + file_sig(*mature) + ";";
    }
    return out;
}

bool apply_arcade_categories(db::Database& db, const ArcadeCategories& categories) {
    infra::LibraryStore library(db);
    using F = api::GameFlag;
    constexpr std::uint32_t kMask = api::mask_bit(F::mature) | api::mask_bit(F::casino) |
                                    api::mask_bit(F::mahjong) | api::mask_bit(F::quiz) |
                                    api::mask_bit(F::non_arcade);
    auto rows = db.prepare(
        "SELECT g.id, g.flags, lower(e.ext_id) FROM games g "
        "JOIN game_ext_ids e ON e.game_id = g.id AND e.source = 'emu' "
        "WHERE g.source = 'emu' AND g.deleted = 0");
    if (!rows) {
        return false;
    }
    struct Update {
        std::int64_t id = 0;
        std::uint32_t flags = 0;
        std::string genre;
    };
    std::vector<Update> updates;
    for (;;) {
        const auto step = rows->step();
        if (!step) {
            return false;
        }
        if (!*step) {
            break;
        }
        const std::int64_t id = rows->column_int(0);
        const auto had = static_cast<std::uint32_t>(rows->column_int(1));
        const std::string ext_id = rows->column_text(2);
        const auto it = categories.sets.find(ext_id);
        const std::uint32_t cat_flags = it != categories.sets.end() ? (it->second.flags & kMask) : 0U;
        const std::uint32_t now_flags = (had & ~kMask) | cat_flags;
        const std::string genre = it != categories.sets.end() ? it->second.genre : std::string();
        if (now_flags != had || !genre.empty()) {
            updates.push_back({id, now_flags != had ? now_flags : 0xFFFFFFFFU, genre});
        }
    }
    auto upd_flags = db.prepare("UPDATE games SET flags = ?1 WHERE id = ?2");
    auto upd_genre = db.prepare(
        "INSERT INTO game_meta(game_id, genres_json) VALUES(?1, ?2) "
        "ON CONFLICT(game_id) DO UPDATE SET genres_json = excluded.genres_json "
        "WHERE game_meta.genres_json IS NULL OR game_meta.genres_json = '' OR game_meta.genres_json = '[]'");
    if (!upd_flags || !upd_genre) {
        return false;
    }
    for (const Update& u : updates) {
        bool changed = false;
        if (u.flags != 0xFFFFFFFFU) {
            if (!upd_flags->reset() || !upd_flags->bind_int(1, static_cast<std::int64_t>(u.flags)) ||
                !upd_flags->bind_int(2, u.id) || !upd_flags->step()) {
                return false;
            }
            changed = true;
        }
        if (!u.genre.empty()) {
            const std::string json = boost::json::serialize(boost::json::array{u.genre});
            if (!upd_genre->reset() || !upd_genre->bind_int(1, u.id) || !upd_genre->bind_text(2, json) ||
                !upd_genre->step()) {
                return false;
            }
            if (db.changes() > 0) {
                changed = true;
            }
        }
        if (changed && !library.log_game(u.id, false)) {
            return false;
        }
    }
    return true;
}

}  // namespace es::srv::emu
