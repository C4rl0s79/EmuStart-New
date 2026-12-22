#include "es/srv/emu/arcade_index.hpp"

#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/release_source.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <optional>
#include <system_error>
#include <utility>

namespace es::srv::emu {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kFbneoUrl =
    "https://raw.githubusercontent.com/libretro/FBNeo/master/dats/"
    "FinalBurn%20Neo%20(ClrMame%20Pro%20XML,%20Arcade%20only).dat";
constexpr std::string_view kMameLatest = "https://api.github.com/repos/mamedev/mame/releases/latest";
constexpr std::string_view kDueKey = "arcade.next_refresh";
constexpr std::int64_t kDayMs = std::int64_t{24} * 3600 * 1000;
constexpr std::int64_t kRefreshMs = 30 * kDayMs;
constexpr std::size_t kMaxElement = std::size_t{64} << 20U;  // jedna maszyna; więcej = to nie ta lista

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string text_of(std::string_view s) {
    static constexpr std::pair<std::string_view, char> kEntities[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
    std::string out;
    while (!s.empty()) {
        const auto* hit =
            std::ranges::find_if(kEntities, [&](const auto& e) { return s.starts_with(e.first); });
        if (hit != std::end(kEntities)) {
            out.push_back(hit->second);
            s.remove_prefix(hit->first.size());
        } else {
            out.push_back(s.front());
            s.remove_prefix(1);
        }
    }
    return out;
}

std::string attribute(std::string_view tag, std::string_view key) {
    const std::string pattern = " " + std::string(key) + "=\"";
    const auto at = tag.find(pattern);
    if (at == std::string_view::npos) {
        return {};
    }
    const std::string_view rest = tag.substr(at + pattern.size());
    return text_of(rest.substr(0, rest.find('"')));
}

void add_set(ArcadeSets& out, std::string_view element) {
    const std::string_view tag = element.substr(0, element.find('>'));
    std::string name = lower(attribute(tag, "name"));
    if (name.empty()) {
        return;
    }
    ArcadeSet s;
    constexpr std::string_view kOpen = "<description>";
    if (const auto from = element.find(kOpen); from != std::string_view::npos) {
        const std::string_view rest = element.substr(from + kOpen.size());
        s.title = text_of(rest.substr(0, rest.find('<')));
    }
    if (s.title.empty()) {
        s.title = name;
    }
    s.parent = lower(attribute(tag, "cloneof"));
    s.romof = lower(attribute(tag, "romof"));
    s.support = attribute(tag, "isbios") == "yes" || attribute(tag, "isdevice") == "yes" ||
                attribute(tag, "runnable") == "no";
    out.insert_or_assign(std::move(name), std::move(s));
}

std::expected<ArcadeSets, std::string> fbneo_sets(const EmuNet& net, const fs::path& work) {
    const fs::path file = work / "fbneo.dat";
    if (auto sha = download_file(net, std::string(kFbneoUrl), file, std::nullopt); !sha) {
        return std::unexpected(sha.error());
    }
    return app::DbLock::unlocked([&] { return read_arcade_xml(file); });
}

std::expected<ArcadeSets, std::string> mame_sets(const EmuNet& net,
                                                 const archive::ArchiveExtractor& extractor,
                                                 const fs::path& work) {
    auto text = fetch_text(net, std::string(kMameLatest));
    if (!text) {
        return std::unexpected(text.error());
    }
    const auto latest = parse_github_release(*text, R"(^mame\d+lx\.zip$)");
    if (!latest) {
        return std::unexpected(latest.error());
    }
    const fs::path archive = work / "mame.zip";
    if (auto sha = download_file(net, latest->url, archive, latest->digest); !sha) {
        return std::unexpected(sha.error());
    }
    return app::DbLock::unlocked([&]() -> std::expected<ArcadeSets, std::string> {
        const fs::path dir = work / "mame";
        if (auto x = extractor.extract(archive, dir); !x) {
            return std::unexpected(x.error());
        }
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            if (e.path().extension() == ".xml") {
                return read_arcade_xml(e.path());
            }
        }
        return std::unexpected("paczka bez pliku XML");
    });
}

}  // namespace

std::expected<ArcadeSets, std::string> read_arcade_xml(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::unexpected("brak listy gier");
    }
    ArcadeSets out;
    std::string buffer;
    std::string block(std::size_t{1} << 20U, '\0');
    while (in) {
        in.read(block.data(), static_cast<std::streamsize>(block.size()));
        buffer.append(block.data(), static_cast<std::size_t>(in.gcount()));
        std::size_t from = 0;
        while (true) {
            const std::size_t open = std::min(buffer.find("<machine ", from), buffer.find("<game ", from));
            if (open == std::string::npos) {
                from = buffer.size() - std::min<std::size_t>(buffer.size() - from, 16);  // urwany znacznik
                break;
            }
            const std::string_view end = buffer.compare(open, 6, "<game ") == 0 ? "</game>" : "</machine>";
            const std::size_t close = buffer.find(end, open);
            if (close == std::string::npos) {
                from = open;
                break;
            }
            add_set(out, std::string_view(buffer).substr(open, close - open));
            from = close + end.size();
        }
        buffer.erase(0, from);
        if (buffer.size() > kMaxElement) {
            return std::unexpected("lista gier ma nieznany format");
        }
    }
    if (out.empty()) {
        return std::unexpected("lista bez gier");
    }
    return out;
}

std::expected<ArcadeSets, std::string> load_arcade_sets(db::Database& db) {
    auto st = db.prepare("SELECT name, title, parent, romof, support FROM arcade_sets");
    ArcadeSets out;
    while (st) {
        const auto row = st->step();
        if (!row) {
            break;
        }
        if (!*row) {
            return out;
        }
        out.emplace(st->column_text(0), ArcadeSet{st->column_text(1), st->column_text(2), st->column_text(3),
                                                  st->column_int(4) != 0});
    }
    return std::unexpected("indeks gier z automatów: baza");
}

std::vector<std::string> arcade_dependencies(const ArcadeSets& sets, std::string_view set) {
    std::vector<std::string> out;
    std::string current(set);
    while (true) {
        const auto it = sets.find(current);
        if (it == sets.end() || it->second.romof.empty() || it->second.romof == set ||
            std::ranges::contains(out, it->second.romof)) {
            return out;
        }
        current = it->second.romof;
        out.push_back(current);
    }
}

std::expected<bool, std::string> arcade_index_due(db::Database& db, std::int64_t now_ms) {
    auto st = db.prepare(
        "SELECT EXISTS(SELECT 1 FROM rom_variants v JOIN systems s ON s.id = v.system_id "
        "WHERE s.family = 'arcade'), (SELECT value FROM settings WHERE key = ?1)");
    if (!st || !st->bind_text(1, kDueKey)) {
        return std::unexpected("termin listy gier z automatów: baza");
    }
    const auto row = st->step();
    if (!row || !*row) {
        return std::unexpected("termin listy gier z automatów: baza");
    }
    if (st->column_int(0) == 0) {
        return false;
    }
    const std::string text = st->column_text(1);
    std::int64_t due = 0;
    std::from_chars(text.data(), text.data() + text.size(), due);
    return now_ms >= due;
}

std::expected<std::string, std::string> refresh_arcade_index(db::Database& db, const EmuNet& net,
                                                             const archive::ArchiveExtractor& extractor,
                                                             const fs::path& work, std::int64_t now_ms) {
    std::error_code ec;
    fs::remove_all(work, ec);
    auto fbneo = fbneo_sets(net, work);
    auto mame = mame_sets(net, extractor, work);
    fs::remove_all(work, ec);
    if (!fbneo && !mame) {
        return std::unexpected("FinalBurn Neo: " + fbneo.error() + "; MAME: " + mame.error());
    }
    const bool complete = fbneo && mame;
    std::string note;
    if (!complete) {
        note = !mame ? "; MAME: " + mame.error() : "; FinalBurn Neo: " + fbneo.error();
    }
    ArcadeSets sets = mame ? std::move(*mame) : ArcadeSets{};
    if (fbneo) {
        sets.merge(*fbneo);  // tylko zestawy, których MAME nie ma
    }

    const auto broken = [] { return std::unexpected(std::string("zapis indeksu gier z automatów: baza")); };
    auto tx = db.begin();
    // Przy jednej liście zostają zestawy z poprzedniego, pełniejszego indeksu.
    if (!tx || (complete && !db.execute("DELETE FROM arcade_sets"))) {
        return broken();
    }
    auto st = db.prepare(
        "INSERT INTO arcade_sets(name, title, parent, romof, support) VALUES(?1, ?2, ?3, ?4, ?5) "
        "ON CONFLICT(name) DO UPDATE SET title = excluded.title, parent = excluded.parent, "
        "romof = excluded.romof, support = excluded.support");
    if (!st) {
        return broken();
    }
    for (const auto& [name, s] : sets) {
        if (!st->reset() || !st->bind_text(1, name) || !st->bind_text(2, s.title) ||
            !st->bind_text(3, s.parent) || !st->bind_text(4, s.romof) ||
            !st->bind_int(5, s.support ? 1 : 0) || !st->step()) {
            return broken();
        }
    }
    auto due = db.prepare(
        "INSERT INTO settings(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET value = "
        "excluded.value");
    if (!due || !due->bind_text(1, kDueKey) ||
        !due->bind_text(2, std::to_string(now_ms + (complete ? kRefreshMs : kDayMs))) || !due->step() ||
        !tx->commit()) {
        return broken();
    }
    return std::to_string(sets.size()) + " zestawów" + note;
}

}  // namespace es::srv::emu
