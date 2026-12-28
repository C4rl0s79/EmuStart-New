#include "es/srv/emu/core_catalog.hpp"

#include "es/common/path.hpp"
#include "es/common/utf8.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/bios_store.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <fstream>
#include <ranges>

namespace es::srv::emu {
namespace {
namespace fs = std::filesystem;
constexpr std::string_view kBinary = "_libretro.dll.zip";
constexpr std::string_view kInfo = "_libretro.info";
constexpr int kNewCore = 10000;  // kolejność rdzeni spoza `cores.json`: zawsze po sprawdzonych

bool valid_name(std::string_view name) {
    return !name.empty() && name.size() <= 64 && name != kCapsimg &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyz_0123456789") == std::string_view::npos &&
           common::safe_rel(name).has_value();
}

std::string normalize(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            result += c;
        }
    }
    return result;
}

bool includes_value(std::string_view fields, std::string_view expected) {
    const auto key = normalize(expected);
    if (key.empty()) {
        return false;
    }
    for (auto part : std::views::split(fields, '|')) {
        if (normalize(std::string_view(part)) == key) {
            return true;
        }
    }
    return false;
}

std::expected<CoreSnapshot, std::string> read_snapshot(const archive::ArchiveExtractor& extractor,
                                                       const fs::path& work, std::string_view listing) {
    CoreSnapshot result;
    // Z listy odczytujemy wyłącznie nazwy. URL pobrania ustala buildbot_url.
    for (auto end = listing.find(kBinary); end != std::string_view::npos;
         end = listing.find(kBinary, end + kBinary.size())) {
        // Nazwa ma najwyżej 64 znaki: bez przeszukiwania całej listy wstecz.
        const auto from = end > 80 ? end - 80 : 0;
        const auto cut = listing.substr(from, end - from).find_last_of("/\"'> \n\t");
        const auto start = cut == std::string_view::npos ? cut : from + cut;
        if (start == std::string_view::npos || end + kBinary.size() == listing.size() ||
            std::string_view("\"'< \r\n").find(listing[end + kBinary.size()]) == std::string_view::npos) {
            continue;
        }
        const auto name = listing.substr(start + 1, end - start - 1);
        if (valid_name(name)) {
            result.binaries.emplace(name);
        }
    }
    if (result.binaries.size() < 50 || result.binaries.size() > 2048) {
        return std::unexpected("niepełna lista Windows x86_64");
    }
    const fs::path folder = work / "info";
    if (auto r = extractor.extract(work / "info.zip", folder, {16ULL << 20, 2048, 200}); !r) {
        return std::unexpected(r.error());
    }
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const auto filename = common::utf8_of(it->path().filename());
        if (!filename.ends_with(kInfo)) {
            continue;
        }
        const auto name = filename.substr(0, filename.size() - kInfo.size());
        if (!valid_name(name)) {
            continue;
        }
        std::ifstream input(it->path(), std::ios::binary | std::ios::ate);
        const auto size = static_cast<std::streamoff>(input.tellg());
        if (size < 0 || size > 256LL * 1024 || result.info.contains(name)) {
            return std::unexpected("uszkodzone archiwum info.zip");
        }
        std::string data(static_cast<std::size_t>(size), '\0');
        if (!input.seekg(0) || !input.read(data.data(), size)) {
            return std::unexpected("odczyt .info");
        }
        result.info.emplace(name, std::move(data));
    }
    if (ec || result.info.size() < 50) {
        return std::unexpected("niepełne archiwum info.zip");
    }
    return result;
}

struct Candidate {
    std::string name;
    std::string display;
    CoreInfoMeta metadata;
    std::map<std::string, int> priorities;
};

std::vector<Candidate> match(const SystemsCatalog& systems, const EmulatorCatalog& bootstrap,
                             const CoreSnapshot& snapshot) {
    std::vector<Candidate> candidates;
    for (const auto& [name, text] : snapshot.info) {
        if (!snapshot.binaries.contains(name) || !valid_name(name) || !common::is_valid_utf8(text)) {
            continue;
        }
        Candidate c{name, {}, parse_core_info(text), {}};
        auto& fields = c.metadata.fields;
        if (!includes_value(fields["categories"], "Emulator") || fields["supported_extensions"].empty()) {
            continue;
        }
        c.display = fields["display_name"].empty() ? fields["corename"] : fields["display_name"];
        if (c.display.empty() || c.display.size() > 150 ||
            std::ranges::any_of(c.display, [](unsigned char ch) { return ch < 32 || ch == 127; })) {
            continue;
        }
        const auto def = std::ranges::find(bootstrap.cores, name, &CoreDef::name);
        for (const auto& system : systems.systems) {
            const bool known = def != bootstrap.cores.end() &&
                               std::ranges::find(def->systems, system.id) != def->systems.end();
            // Nie dziedziczymy wymagań odmian po wspólnej bazie ROM-ów.
            const bool special = system.id == "snesmsu1" || system.id.starts_with("amigawhd") ||
                                 system.id == "n64dd" || system.family == "arcade";
            const bool exact = includes_value(fields["database"], system.libretro_db);
            const bool fallback = fields["database"].empty() && !system.libretro_db.empty() &&
                                  normalize(fields["systemname"]) == normalize(system.name) &&
                                  normalize(fields["systemid"]) == normalize(system.id);
            if (!known && (special || (!exact && !fallback))) {
                continue;
            }
            if (!known && system.kind == "cart" &&
                !std::ranges::any_of(std::views::split(system.exts, ','), [&](auto ext) {
                    const std::string_view e(ext);
                    return e != "zip" && e != "7z" && includes_value(fields["supported_extensions"], e);
                })) {
                continue;
            }
            const auto rank = known ? static_cast<int>(def - bootstrap.cores.begin()) + 1
                                    : kNewCore + static_cast<int>(candidates.size()) +
                                          (normalize(fields["is_experimental"]) == "true" ? 5000 : 0);
            c.priorities.emplace(system.id, rank);
        }
        if (!c.priorities.empty()) {
            candidates.push_back(std::move(c));
        }
    }
    return candidates;
}
}  // namespace

std::expected<std::string, std::string> publish_core_snapshot(db::Database& db, const SystemsCatalog& systems,
                                                              const EmulatorCatalog& bootstrap,
                                                              const CoreSnapshot& snapshot) {
    auto candidates = app::DbLock::unlocked([&] { return match(systems, bootstrap, snapshot); });
    if (candidates.empty() || candidates.size() > 2048) {
        return std::unexpected("brak zgodnych rdzeni lub przekroczony limit");
    }
    crypto::Sha256 digest;
    for (const auto& c : candidates) {
        const auto& text = snapshot.info.at(c.name);
        const std::string row = c.name + ":" + crypto::to_hex(crypto::sha256(text)) + "\n";
        digest.update(row);
    }
    const auto id = crypto::to_hex(digest.finalize());
    // Dotychczasowa kolejność nowych rdzeni zostaje: świeży rdzeń nie zmienia domyślnego.
    std::map<std::pair<std::string, std::string>, int> order;
    int last = kNewCore;
    {
        auto old = db.prepare(
            "SELECT system_id, substr(choice_key, 6), priority FROM system_defaults WHERE choice_key LIKE "
            "'core:%' AND priority >= ?1");
        if (!old || !old->bind_int(1, kNewCore)) {
            return std::unexpected("kolejność rdzeni");
        }
        while (true) {
            const auto row = old->step();
            if (!row) {
                return std::unexpected("kolejność rdzeni");
            }
            if (!*row) {
                break;
            }
            const auto rank = static_cast<int>(old->column_int(2));
            order[{old->column_text(0), old->column_text(1)}] = rank;
            last = std::max(last, rank + 1);
        }
    }
    for (auto& c : candidates) {
        for (auto& [system, rank] : c.priorities) {
            if (rank >= kNewCore) {
                const auto it = order.find({system, c.name});
                rank = it != order.end() ? it->second : rank - kNewCore + last;
            }
        }
    }
    auto tx = db.begin();
    if (!tx || !db.execute("DELETE FROM system_defaults WHERE choice_key LIKE 'core:%'") ||
        !db.execute("UPDATE libretro_snapshot SET active=0")) {
        return std::unexpected("zapis katalogu libretro");
    }
    auto core = db.prepare(
        "INSERT INTO cores(name,display,systems_json,info_display_version) VALUES(?1,?2,?3,?4) "
        "ON CONFLICT(name) DO UPDATE SET display=excluded.display,systems_json=excluded.systems_json,"
        "info_display_version=excluded.info_display_version");
    auto meta = db.prepare(
        "INSERT INTO libretro_snapshot(name,snapshot,info,license,experimental,active) "
        "VALUES(?1,?2,?3,?4,?5,1) ON CONFLICT(name) DO UPDATE SET snapshot=excluded.snapshot,"
        "info=excluded.info,license=excluded.license,"
        "experimental=excluded.experimental,active=1");
    auto link = db.prepare("INSERT INTO system_defaults(system_id,choice_key,priority) VALUES(?1,?2,?3)");
    for (auto& c : candidates) {
        boost::json::array ids;
        for (const auto& [system, rank] : c.priorities) {
            ids.emplace_back(system);
            if (!link || !link->reset() || !link->bind_text(1, system) ||
                !link->bind_text(2, "core:" + c.name) || !link->bind_int(3, rank) || !link->step()) {
                return std::unexpected("powiązania rdzeni");
            }
        }
        auto& fields = c.metadata.fields;
        if (!core || !core->reset() || !core->bind_text(1, c.name) || !core->bind_text(2, c.display) ||
            !core->bind_text(3, boost::json::serialize(ids)) ||
            !core->bind_text(4, c.metadata.display_version) || !core->step() || !meta || !meta->reset() ||
            !meta->bind_text(1, c.name) || !meta->bind_text(2, id) ||
            !meta->bind_text(3, snapshot.info.at(c.name)) || !meta->bind_text(4, fields["license"]) ||
            !meta->bind_int(5, normalize(fields["is_experimental"]) == "true" ? 1 : 0) || !meta->step()) {
            return std::unexpected("metadane rdzeni");
        }
    }
    if (!tx->commit()) {
        return std::unexpected("zatwierdzenie katalogu libretro");
    }
    return std::to_string(candidates.size()) + " rdzeni, SHA-256 " + id;
}

std::expected<std::string, std::string> refresh_core_catalog(db::Database& db, const SystemsCatalog& systems,
                                                             const EmulatorCatalog& bootstrap,
                                                             const EmuNet& net,
                                                             const archive::ArchiveExtractor& extractor,
                                                             const fs::path& work) {
    const auto listing = fetch_text(net, "https://buildbot.libretro.com/nightly/windows/x86_64/latest/");
    if (!listing || listing->size() > 4ULL * 1024 * 1024) {
        return std::unexpected(listing ? "za duży indeks" : listing.error());
    }
    std::error_code ec;
    fs::remove_all(work, ec);
    if (ec) {
        return std::unexpected("katalog roboczy libretro");
    }
    if (auto zip = download_file(net, std::string(kRetroarchInfoUrl), work / "info.zip", {}, 4ULL << 20);
        !zip) {
        return std::unexpected(zip.error());
    }
    auto snapshot = app::DbLock::unlocked([&] { return read_snapshot(extractor, work, *listing); });
    fs::remove_all(work, ec);
    if (!snapshot) {
        return std::unexpected(snapshot.error());
    }
    // Ucięta lista nie może zabrać rdzeni, których ktoś używa.
    // shortcut: twórcy usuną naraz ponad 1/5 rdzeni -> zostaje stara lista, do czasu zmiany progu.
    const auto known = db.query_text("SELECT count(*) FROM libretro_snapshot WHERE active = 1");
    if (!known) {
        return std::unexpected("odczyt katalogu libretro");
    }
    const auto before = *known && **known != "0" ? std::stoull(**known) : bootstrap.cores.size();
    const auto now = app::DbLock::unlocked([&] { return match(systems, bootstrap, *snapshot).size(); });
    if (now * 5 < before * 4) {
        return std::unexpected("lista dużo krótsza niż poprzednia (" + std::to_string(now) + " z " +
                               std::to_string(before) + ")");
    }
    return publish_core_snapshot(db, systems, bootstrap, *snapshot);
}

}  // namespace es::srv::emu
