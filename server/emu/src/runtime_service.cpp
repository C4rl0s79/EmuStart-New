#include "es/srv/emu/runtime_service.hpp"

#include "es/crypto/hex.hpp"
#include "es/srv/emu/rom_rules.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <cctype>
#include <limits>
#include <map>
#include <ranges>
#include <regex>
#include <set>
#include <string>
#include <tuple>

namespace es::srv::emu {

namespace {

namespace json = boost::json;

std::vector<std::string> parse_str_array(std::string_view text, std::vector<std::string> fallback) {
    if (text.empty()) {
        return fallback;
    }
    boost::system::error_code ec;
    const json::value v = json::parse(text, ec);
    if (ec || !v.is_array()) {
        return fallback;
    }
    std::vector<std::string> out;
    for (const json::value& el : v.as_array()) {
        if (el.is_string()) {
            out.emplace_back(el.as_string());
        }
    }
    return out;
}

bool ascii_iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

std::size_t rank_in(const std::vector<std::string>& needle_list,
                    const std::vector<std::string>& hay) noexcept {
    for (std::size_t i = 0; i < needle_list.size(); ++i) {
        for (const std::string& v : hay) {
            if (ascii_iequals(needle_list[i], v)) {
                return i;
            }
        }
    }
    return (std::numeric_limits<std::size_t>::max)();
}

std::size_t lang_rank(const std::vector<std::string>& prefs, std::string_view candidate) noexcept {
    const std::string_view base = candidate.substr(0, candidate.find('-'));
    for (std::size_t i = 0; i < prefs.size(); ++i) {
        const std::string_view pbase = std::string_view(prefs[i]).substr(0, prefs[i].find('-'));
        if (ascii_iequals(prefs[i], candidate) || ascii_iequals(pbase, base)) {
            return i;
        }
    }
    return (std::numeric_limits<std::size_t>::max)();
}

std::string serialize_str_array(const std::vector<std::string>& items) {
    json::array a;
    for (const std::string& s : items) {
        a.emplace_back(s);
    }
    return json::serialize(a);
}

std::optional<std::int64_t> account_choice(db::Database& db, std::int64_t user_id, std::int64_t game_id) {
    // Wersja wydania, które już nie należy do tej gry (8-11), nie jest wyborem.
    auto st = db.prepare(
        "SELECT c.variant_id FROM user_variant_choice c JOIN rom_variants v ON v.id=c.variant_id JOIN games "
        "g "
        "ON g.id=v.game_id WHERE c.user_id=?1 AND c.game_id=?2 AND (g.id=?2 OR g.main_id=?2)");
    if (st && st->bind_int(1, user_id) && st->bind_int(2, game_id)) {
        if (auto r = st->step(); r && *r && !st->column_is_null(0)) {
            return st->column_int(0);
        }
    }
    return std::nullopt;
}

// Wszystkie wersje gry od najlepszej dla konta (ADR 0021); pierwsza = domyślna.
// „(Rev 2)” → 2, „(Rev B)” → 2, bez rewizji 0.
int revision_of(const std::string& name) {
    static const std::regex kRev(R"(\(rev ?(?:(\d{1,4})|([a-z]))[).])", std::regex::icase);
    std::smatch m;
    if (!std::regex_search(name, m, kRev)) {
        return 0;
    }
    return m[1].matched ? std::stoi(m[1].str())
                        : std::tolower(static_cast<unsigned char>(m[2].str().front())) - 'a' + 1;
}

std::expected<std::vector<api::RomVariant>, std::string> ranked_variants(db::Database& db,
                                                                         std::int64_t user_id,
                                                                         std::int64_t game_id) {
    const UserEmuPrefs prefs = get_user_emu_prefs(db, user_id).value_or(UserEmuPrefs{});
    auto st = db.prepare(
        "SELECT id, COALESCE(regions_json, '[]'), COALESCE(languages_json, '[]'), COALESCE(tags, 0), "
        "COALESCE(trans_lang, ''), COALESCE(name, ''), COALESCE(discs, 1), COALESCE(size, 0), "
        "COALESCE(verified, 0), system_id, (SELECT system_id FROM games WHERE id = ?1), "
        "EXISTS (SELECT 1 FROM rom_files f WHERE f.variant_id = rom_variants.id AND NOT EXISTS "
        "(SELECT 1 FROM root_file_paths p WHERE p.object_id = f.object_id)) "
        "FROM rom_variants WHERE game_id IN "
        "(SELECT id FROM games WHERE id = ?1 OR main_id = ?1) ORDER BY id ASC");
    if (!st || !st->bind_int(1, game_id)) {
        return std::unexpected("wersje gry: baza");
    }
    constexpr std::uint32_t kHiddenMask =
        api::mask_bit(api::RomVariantTag::beta) | api::mask_bit(api::RomVariantTag::demo) |
        api::mask_bit(api::RomVariantTag::pirate) | api::mask_bit(api::RomVariantTag::unlicensed) |
        api::mask_bit(api::RomVariantTag::program) | api::mask_bit(api::RomVariantTag::bad_dump);
    constexpr std::size_t kNone = (std::numeric_limits<std::size_t>::max)();
    using Score = std::tuple<bool, int, bool, int, int, std::size_t, std::size_t, bool, int, std::int64_t>;
    std::vector<std::pair<Score, api::RomVariant>> scored;
    while (true) {
        const auto r = st->step();
        if (!r) {
            return std::unexpected("wersje gry: baza");
        }
        if (!*r) {
            break;
        }
        api::RomVariant v;
        v.id = st->column_int(0);
        v.package = "rom:" + std::to_string(v.id);
        v.regions = parse_str_array(st->column_text(1), {});
        v.languages = parse_str_array(st->column_text(2), {});
        const auto tags = static_cast<std::uint32_t>(st->column_int(3));
        for (std::size_t i = 0; i < api::enum_count<api::RomVariantTag>; ++i) {
            const auto tag = static_cast<api::RomVariantTag>(i);
            if ((tags & api::mask_bit(tag)) != 0U) {
                v.tags.push_back(tag);
            }
        }
        const std::string system = st->column_text(9);
        if (system != st->column_text(10)) {
            v.system_id = system;
        }
        const std::string tlang = st->column_text(4);
        v.name = st->column_text(5);
        if (v.name.empty()) {
            v.name = v.package;
        }
        v.discs = static_cast<int>(std::clamp<std::int64_t>(st->column_int(6), 1, 16));
        v.size = std::max<std::int64_t>(0, st->column_int(7));
        v.verified = st->column_int(8) != 0;
        v.hidden = (tags & kHiddenMask) != 0U;
        const bool is_trans = !tlang.empty() || (tags & api::mask_bit(api::RomVariantTag::translation)) != 0U;
        if (is_trans) {
            // `?` = tłumaczenie bez podanego języka; w BCP 47 `und`.
            v.translation_lang = tlang.empty() || tlang == "?" ? "und" : tlang;
        }
        const std::size_t region = rank_in(prefs.rom_regions, v.regions);
        std::size_t language = rank_in(prefs.rom_languages, v.languages);
        if (!tlang.empty()) {
            language = std::min(language, lang_rank(prefs.rom_languages, tlang));
        }
        int trans_pen = is_trans ? 1 : 0;
        if (prefs.prefer_translation) {
            const std::size_t rank = tlang.empty() ? language : lang_rank(prefs.rom_languages, tlang);
            trans_pen = !is_trans ? 1 : (rank < kNone ? 0 : 2);
        }
        // Zwykłe wydanie zawsze przed betą, prototypem czy hackiem (8-20); ustawienie konta tylko je
        // pokazuje.
        constexpr std::uint32_t kOddMask = kHiddenMask | api::mask_bit(api::RomVariantTag::prototype) |
                                           api::mask_bit(api::RomVariantTag::hack);
        const int odd_pen = (tags & kOddMask) != 0U ? 1 : 0;
        // Klon z automatu dopiero za zestawem głównym (NXT: domyślny jest rodzic).
        const int alt_pen = (tags & api::mask_bit(api::RomVariantTag::alternate)) != 0U ? 1 : 0;
        const bool missing = st->column_int(11) != 0;  // wersja bez plików na serwerze na końcu (8-98)
        const Score score{missing,
                          odd_pen,
                          system == "mame",
                          trans_pen,
                          alt_pen,
                          region,
                          language,
                          is_reissue(v.name),
                          -revision_of(v.name),
                          v.id};
        scored.emplace_back(score, std::move(v));
    }
    std::ranges::sort(scored, {}, &std::pair<Score, api::RomVariant>::first);
    std::vector<api::RomVariant> out;
    out.reserve(scored.size());
    for (auto& [score, v] : scored) {
        v.is_default = out.empty();
        out.push_back(std::move(v));
    }
    return out;
}

std::unexpected<ServiceError> db_error(const char* what) {
    return std::unexpected(ServiceError{api::ErrorCode::internal, std::string("baza: ") + what});
}

std::string choice_key(const api::EmulatorChoice& c) {
    return c.core ? "core:" + *c.core : "emu:" + c.emulator;
}
std::string choice_package(const api::EmulatorChoice& c) {
    return choice_key(c) + ":" + std::string(api::to_string(c.channel));
}

struct SystemOption {
    api::EmulatorOption option;
    api::EmulatorFamily family = api::EmulatorFamily::retroarch;
    bool available = false;
    bool downloadable = false;
    bool by_admin = false;  // wybrany w panelu inny niż pierwszy z katalogu
};

// Emulatory i rdzenie systemu od domyślnego (`system_defaults`), z informacją, czy serwer ma ich wersję.
std::expected<std::vector<SystemOption>, ServiceError> system_options(db::Database& db,
                                                                      std::string_view system_id) {
    auto st = db.prepare(
        "SELECT d.choice_key, COALESCE(e.id, 'retroarch'), COALESCE(e.display, c.display, d.choice_key), "
        "COALESCE(e.family, 'retroarch'), COALESCE(e.source_type = 'buildbot_nightly', 1), "
        "a.choice_key IS NOT NULL AND d.priority > (SELECT MIN(priority) FROM system_defaults "
        "WHERE system_id = ?1), l.active, l.experimental, "
        "(SELECT j.state FROM jobs j WHERE j.target='want:' || c.name AND "
        "j.kind IN ('emu_check','emu_ingest') ORDER BY j.id DESC LIMIT 1) "
        "FROM system_defaults d LEFT JOIN emulators e ON 'emu:' || e.id = d.choice_key "
        "LEFT JOIN cores c ON d.choice_key LIKE 'core:%' AND c.name = substr(d.choice_key,6) "
        "LEFT JOIN libretro_snapshot l ON l.name = c.name "
        "LEFT JOIN system_choice a ON a.system_id = d.system_id AND a.choice_key = d.choice_key "
        "WHERE d.system_id = ?1 ORDER BY a.choice_key IS NULL, d.priority, d.choice_key LIMIT 32");
    auto has = db.prepare("SELECT 1 FROM package_versions WHERE package_id = ?1 AND state = 'current'");
    if (!st || !has || !st->bind_text(1, system_id)) {
        return db_error("emulatory systemu");
    }
    const auto on_server = [&](const std::string& package) -> std::expected<bool, ServiceError> {
        if (!has->reset() || !has->bind_text(1, package)) {
            return db_error("wersja emulatora");
        }
        const auto row = has->step();
        return row ? std::expected<bool, ServiceError>(*row) : db_error("wersja emulatora");
    };
    const auto retroarch = on_server("emu:retroarch:nightly");
    if (!retroarch) {
        return std::unexpected(retroarch.error());
    }
    std::vector<SystemOption> out;
    while (true) {
        const auto row = st->step();
        if (!row) {
            return db_error("emulatory systemu");
        }
        if (!*row) {
            return out;
        }
        SystemOption o;
        const std::string key = st->column_text(0);
        const bool core = key.starts_with("core:");
        o.option.choice.emulator = st->column_text(1);
        if (core) {
            o.option.choice.core = key.substr(5);
        }
        o.option.choice.channel =
            st->column_int(4) != 0 ? api::ReleaseChannel::nightly : api::ReleaseChannel::stable;
        o.option.display = (core ? "RetroArch: " : "") + st->column_text(2);
        o.by_admin = st->column_int(5) != 0;
        o.option.is_default = out.empty();
        o.family = api::parse<api::EmulatorFamily>(st->column_text(3)).value_or(o.family);
        const auto ready = on_server(choice_package(o.option.choice));
        if (!ready) {
            return std::unexpected(ready.error());
        }
        o.available = *ready && (!core || *retroarch);
        o.downloadable = core && st->column_int(6) == 1;
        if (o.downloadable) {
            if (st->column_int(7) != 0) {
                o.option.display += " (eksperymentalny)";
            }
            if (!o.available) {
                const auto state = st->column_text(8);
                if (state == "queued" || state == "running") {
                    o.option.display += " (serwer przygotowuje)";
                } else if (state == "retry_wait") {
                    o.option.display += " (serwer ponowi próbę)";
                } else if (state == "paused") {
                    o.option.display += " (wstrzymano)";
                } else if (state == "failed") {
                    o.option.display += " (błąd, wybierz ponownie)";
                } else {
                    o.option.display += " (do pobrania)";
                }
            }
        }
        out.push_back(std::move(o));
    }
}

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// Plik podawany emulatorowi: ten, od którego skan wziął wersję (`scan_key`); gra-katalog → jej program.
std::string launch_entry(const std::vector<std::string>& files, std::string_view scan_key) {
    for (const std::string& f : files) {
        if (scan_key.ends_with("/" + lower_ascii(f))) {
            return f;
        }
    }
    for (const std::string_view tail :
         {".m3u", ".cue", ".gdi", "ps3_game/usrdir/eboot.bin", "eboot.bin", "default.xex", ".rpx"}) {
        for (const std::string& f : files) {
            if (lower_ascii(f).ends_with(tail)) {
                return f;
            }
        }
    }
    // Dodatki i aktualizacje leżą obok gry ze sklepu Xbox 360, często przed nią.
    const auto rank = [](const std::string& f) { return x360_file(f).value_or(X360File::other); };
    return *std::ranges::min_element(files, {}, rank);
}

// Zapisany wybór konta: `sql` z ?1 = konto, ?2 = gra albo system.
std::expected<std::string, ServiceError> saved_choice(db::Database& db, db::Sql sql, std::int64_t user_id,
                                                      const auto& bind) {
    auto st = db.prepare(sql);
    if (!st || !st->bind_int(1, user_id) || !bind(*st)) {
        return db_error("wybór emulatora");
    }
    const auto row = st->step();
    if (!row) {
        return db_error("wybór emulatora");
    }
    return *row ? st->column_text(0) : std::string{};
}

std::expected<void, ServiceError> check_choice(db::Database& db, std::string_view system_id,
                                               const std::optional<api::EmulatorChoice>& choice) {
    if (!choice) {
        return {};
    }
    const auto options = system_options(db, system_id);
    if (!options) {
        return std::unexpected(options.error());
    }
    if (!std::ranges::any_of(*options, [&](const SystemOption& o) {
            return (o.available || o.downloadable) && o.option.choice == *choice;
        })) {
        return std::unexpected(ServiceError{api::ErrorCode::validation_failed, "choice"});
    }
    return {};
}

}  // namespace

std::expected<api::RuntimeSet, std::string> list_runtime_packages(db::Database& db) {
    // Klucz wyboru (`emu:x`, `core:x`) → systemy; RetroArch obsługuje systemy wszystkich swoich rdzeni.
    std::map<std::string, std::set<std::string>, std::less<>> systems;
    std::map<std::string, std::int64_t, std::less<>> games;
    auto keys = db.prepare("SELECT choice_key, system_id FROM system_defaults");
    auto counts = db.prepare(
        "SELECT system_id, COUNT(*) FROM games WHERE source = 'emu' AND deleted = 0 AND main_id IS NULL "
        "GROUP BY system_id");
    auto st = db.prepare(
        "SELECT p.id, p.kind, v.index_sha256, "
        "COALESCE((SELECT SUM(m.size) FROM version_units vu JOIN manifests m ON m.sha256 = "
        "vu.manifest_sha256 WHERE vu.version_id = v.id), 0) "
        "FROM packages p JOIN package_versions v ON v.package_id = p.id AND v.state = 'current' "
        "WHERE p.kind IN ('bios_set', 'emulator', 'emu_core')");
    if (!keys || !counts || !st) {
        return std::unexpected("list_runtime_packages: prepare failed");
    }
    const auto each = [](db::Statement& s, const auto& fn) {
        while (true) {
            const auto row = s.step();
            if (!row || !*row) {
                return row.has_value();
            }
            fn(s);
        }
    };
    api::RuntimeSet out;
    const bool ok = each(*keys,
                         [&](db::Statement& s) {
                             const std::string key = s.column_text(0);
                             systems[key].insert(s.column_text(1));
                             if (key.starts_with("core:")) {
                                 systems["emu:retroarch"].insert(s.column_text(1));
                             }
                         }) &&
                    each(*counts, [&](db::Statement& s) { games[s.column_text(0)] = s.column_int(1); }) &&
                    each(*st, [&](db::Statement& s) {
                        const auto kind = api::parse<api::PackageKind>(s.column_text(1));
                        if (!kind) {
                            return;
                        }
                        api::RuntimePackage p;
                        p.package = s.column_text(0);
                        p.kind = *kind;
                        const auto blob = s.column_blob(2);
                        p.index_sha256 = crypto::to_hex(std::span<const std::uint8_t>(
                            reinterpret_cast<const std::uint8_t*>(blob.data()), blob.size()));
                        p.size = std::max<std::int64_t>(0, s.column_int(3));
                        const auto it = systems.find(p.package.substr(0, p.package.rfind(':')));
                        if (it != systems.end()) {
                            p.systems.assign(it->second.begin(), it->second.end());
                            for (const std::string& id : it->second) {
                                const auto n = games.find(id);
                                p.games += n == games.end() ? 0 : n->second;
                            }
                        }
                        out.items.push_back(std::move(p));
                    });
    if (!ok) {
        return std::unexpected("list_runtime_packages: step failed");
    }
    std::ranges::sort(out.items, {}, [](const api::RuntimePackage& p) {
        return std::tuple(p.kind != api::PackageKind::bios_set, -p.games,
                          p.kind != api::PackageKind::emulator, p.package);
    });
    return out;
}

std::expected<UserEmuPrefs, std::string> get_user_emu_prefs(db::Database& db, std::int64_t user_id) {
    UserEmuPrefs prefs;
    auto st = db.prepare(
        "SELECT rom_regions_json, rom_languages_json, prefer_translation, show_hidden_variants "
        "FROM user_prefs WHERE user_id = ?1");
    if (!st || !st->bind_int(1, user_id)) {
        return std::unexpected("get_user_emu_prefs: prepare/bind failed");
    }
    const auto row = st->step();
    if (!row) {
        return std::unexpected("get_user_emu_prefs: step failed");
    }
    if (*row) {
        prefs.rom_regions = parse_str_array(st->column_text(0), prefs.rom_regions);
        prefs.rom_languages = parse_str_array(st->column_text(1), prefs.rom_languages);
        prefs.prefer_translation = st->column_int(2) != 0;
        prefs.show_hidden_variants = st->column_int(3) != 0;
        prefs.saved = true;
    }
    return prefs;
}

std::expected<void, std::string> put_user_emu_prefs(db::Database& db, std::int64_t user_id,
                                                    const UserEmuPrefs& prefs) {
    auto st = db.prepare(
        "INSERT INTO user_prefs(user_id, rom_regions_json, rom_languages_json, prefer_translation, "
        "show_hidden_variants) VALUES(?1, ?2, ?3, ?4, ?5) "
        "ON CONFLICT(user_id) DO UPDATE SET rom_regions_json=excluded.rom_regions_json, "
        "rom_languages_json=excluded.rom_languages_json, prefer_translation=excluded.prefer_translation, "
        "show_hidden_variants=excluded.show_hidden_variants");
    if (!st || !st->bind_int(1, user_id) || !st->bind_text(2, serialize_str_array(prefs.rom_regions)) ||
        !st->bind_text(3, serialize_str_array(prefs.rom_languages)) ||
        !st->bind_int(4, prefs.prefer_translation ? 1 : 0) ||
        !st->bind_int(5, prefs.show_hidden_variants ? 1 : 0) || !st->step()) {
        return std::unexpected("put_user_emu_prefs: upsert failed");
    }
    return {};
}

std::expected<void, std::string> set_game_variant_choice(db::Database& db, std::int64_t user_id,
                                                         std::int64_t game_id,
                                                         std::optional<std::int64_t> variant_id) {
    {
        auto gchk = db.prepare("SELECT 1 FROM games WHERE id = ?1");
        if (!gchk || !gchk->bind_int(1, game_id)) {
            return std::unexpected("set_game_variant_choice: game check failed");
        }
        const auto grow = gchk->step();
        if (!grow || !*grow) {
            return std::unexpected("set_game_variant_choice: gra nie istnieje");
        }
    }
    if (!variant_id) {
        auto del = db.prepare("DELETE FROM user_variant_choice WHERE user_id = ?1 AND game_id = ?2");
        if (!del || !del->bind_int(1, user_id) || !del->bind_int(2, game_id) || !del->step()) {
            return std::unexpected("set_game_variant_choice: delete failed");
        }
        return {};
    }
    // Sprawdzenie, że wariant należy do wskazanej gry.
    {
        auto chk = db.prepare(
            "SELECT 1 FROM rom_variants WHERE id = ?1 AND game_id IN "
            "(SELECT id FROM games WHERE id = ?2 OR main_id = ?2)");
        if (!chk || !chk->bind_int(1, *variant_id) || !chk->bind_int(2, game_id)) {
            return std::unexpected("set_game_variant_choice: check prepare/bind failed");
        }
        const auto row = chk->step();
        if (!row || !*row) {
            return std::unexpected("set_game_variant_choice: wariant nie należy do gry");
        }
    }
    auto st = db.prepare(
        "INSERT INTO user_variant_choice(user_id, game_id, variant_id) VALUES(?1, ?2, ?3) "
        "ON CONFLICT(user_id, game_id) DO UPDATE SET variant_id=excluded.variant_id");
    if (!st || !st->bind_int(1, user_id) || !st->bind_int(2, game_id) || !st->bind_int(3, *variant_id) ||
        !st->step()) {
        return std::unexpected("set_game_variant_choice: upsert failed");
    }
    return {};
}

std::expected<GameVariants, std::string> list_game_variants(db::Database& db, std::int64_t user_id,
                                                            std::int64_t game_id) {
    auto ranked = ranked_variants(db, user_id, game_id);
    if (!ranked) {
        return std::unexpected(ranked.error());
    }
    GameVariants out{std::move(*ranked), account_choice(db, user_id, game_id)};
    if (!get_user_emu_prefs(db, user_id).value_or(UserEmuPrefs{}).show_hidden_variants) {
        std::erase_if(out.items, [&](const api::RomVariant& v) {
            return v.hidden && !v.is_default && out.chosen != v.id;
        });
    }
    if (out.items.size() > api::kMaxGameVariants) {
        out.items.resize(api::kMaxGameVariants);
    }
    return out;
}

std::expected<api::RuntimeResolution, ServiceError> resolve_game_runtime(
    db::Database& db, std::int64_t user_id, std::int64_t game_id,
    std::optional<std::int64_t> requested_variant_id) {
    std::optional<std::int64_t> chosen = requested_variant_id;
    api::RuntimeResolution out;
    out.variant_source = api::VariantChoiceSource::request;
    if (!chosen) {
        chosen = account_choice(db, user_id, game_id);
        out.variant_source = api::VariantChoiceSource::account;
    }
    if (!chosen) {
        const auto ranked = ranked_variants(db, user_id, game_id);
        if (!ranked) {
            return std::unexpected(ServiceError{api::ErrorCode::internal, ranked.error()});
        }
        if (ranked->empty()) {
            return std::unexpected(ServiceError{api::ErrorCode::not_found, "gra nie ma plików ROM"});
        }
        chosen = ranked->front().id;
        out.variant_source = api::VariantChoiceSource::default_;
    }

    auto vq = db.prepare(
        "SELECT v.system_id, COALESCE(v.scan_key, ''), COALESCE(v.discs, 1), s.family = 'arcade', "
        "COALESCE(s.exts, ''), s.family = 'computer', "
        "CASE WHEN v.system_id = (SELECT system_id FROM games WHERE id = ?2) THEN ?2 ELSE v.game_id END "
        "FROM rom_variants v JOIN systems s ON s.id = v.system_id WHERE v.id = ?1 AND v.game_id IN "
        "(SELECT id FROM games WHERE id = ?2 OR main_id = ?2)");
    if (!vq || !vq->bind_int(1, *chosen) || !vq->bind_int(2, game_id)) {
        return db_error("wersja gry");
    }
    const auto vr = vq->step();
    if (!vr) {
        return db_error("wersja gry");
    }
    if (!*vr) {
        return std::unexpected(ServiceError{api::ErrorCode::validation_failed, "variant"});
    }
    out.variant_id = *chosen;
    out.system_id = vq->column_text(0);
    out.rom = "rom:" + std::to_string(*chosen);
    out.launch_profile.disc_count = static_cast<int>(std::clamp<std::int64_t>(vq->column_int(2), 1, 16));

    std::vector<std::string> files;
    auto fq = db.prepare("SELECT pkg_path FROM rom_files WHERE variant_id = ?1 ORDER BY pkg_path");
    if (!fq || !fq->bind_int(1, *chosen)) {
        return db_error("pliki gry");
    }
    while (true) {
        const auto row = fq->step();
        if (!row) {
            return db_error("pliki gry");
        }
        if (!*row) {
            break;
        }
        files.push_back(fq->column_text(0));
    }
    if (files.empty()) {
        return std::unexpected(ServiceError{api::ErrorCode::not_found, "gra nie ma plików ROM"});
    }
    out.launch_profile.entry = launch_entry(files, vq->column_text(1));
    // Id wersji zmienia się, gdy plik zniknie ze skanu i wróci; miejsce w kolekcji nie.
    out.launch_profile.save_key = rom_game_ext_id(out.system_id, vq->column_text(1));
    std::ranges::replace(out.launch_profile.save_key, ':', '_');
    out.launch_profile.keyboard = vq->column_int(5) != 0;
    const std::string exts = lower_ascii(vq->column_text(4));
    for (const auto part : std::views::split(exts, ',')) {
        const std::string_view ext(part);
        if (!ext.empty() && ext != "zip" && ext != "7z" && ext != "folder" &&
            out.launch_profile.exts.size() < 32) {
            out.launch_profile.exts.emplace_back(ext);
        }
    }
    if (vq->column_int(3) != 0) {
        std::string set = lower_ascii(out.launch_profile.entry);
        set = set.substr(set.rfind('/') + 1);
        set = set.substr(0, set.rfind('.'));
        if (!set.empty() && set.size() <= 32 &&
            set.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos) {
            out.launch_profile.set = std::move(set);
        }
    }

    auto key =
        saved_choice(db, "SELECT choice_key FROM user_game_choice WHERE user_id = ?1 AND game_id = ?2",
                     user_id, [&](db::Statement& s) { return s.bind_int(2, vq->column_int(6)).has_value(); });
    out.choice_source = api::RuntimeChoiceSource::game;
    if (key && key->empty()) {
        key = saved_choice(
            db, "SELECT choice_key FROM user_system_choice WHERE user_id = ?1 AND system_id = ?2", user_id,
            [&](db::Statement& s) { return s.bind_text(2, out.system_id).has_value(); });
        out.choice_source = api::RuntimeChoiceSource::system;
    }
    auto options = system_options(db, out.system_id);
    if (!key || !options) {
        return std::unexpected(!key ? key.error() : options.error());
    }
    if (key->empty()) {
        out.choice_source = api::RuntimeChoiceSource::default_;
    }
    if (options->empty()) {
        return std::unexpected(
            ServiceError{api::ErrorCode::conflict, "serwer nie zna emulatora dla tego systemu"});
    }
    // Wybrany w panelu, ale jeszcze niepobrany: na razie domyślny z katalogu.
    const bool waiting = options->front().by_admin && !options->front().available && options->size() > 1;
    auto pick = key->empty() ? options->begin() + (waiting ? 1 : 0)
                             : std::ranges::find_if(*options, [&](const SystemOption& o) {
                                   return choice_key(o.option.choice) == *key;
                               });
    if (pick == options->end() && key->starts_with("core:")) {
        auto retired = db.prepare("SELECT 1 FROM cores WHERE name = ?1");
        if (retired && retired->bind_text(1, key->substr(5)) && retired->step().value_or(false)) {
            pick = std::ranges::find_if(*options, &SystemOption::available);
            out.choice_source = api::RuntimeChoiceSource::default_;
            if (pick != options->end()) {
                pick->option.display += " (zastępczy, wybrany rdzeń niedostępny)";
            }
        }
    } else if (key->empty() && !pick->available) {
        pick = std::ranges::find_if(*options, &SystemOption::available);
    }
    if (pick == options->end() || !pick->available) {
        return std::unexpected(ServiceError{
            api::ErrorCode::conflict,
            "serwer nie ma jeszcze emulatora: " + (pick == options->end() ? *key : pick->option.display)});
    }
    for (const SystemOption& o : *options) {
        if (o.available || o.downloadable) {
            out.options.push_back(o.option);
        }
    }
    const api::EmulatorChoice& emulator = pick->option.choice;
    out.launch_profile.family = pick->family;
    out.emulator = emulator.core ? "emu:retroarch:nightly" : choice_package(emulator);
    if (emulator.core) {
        out.core = choice_package(emulator);
    }

    auto bios = db.prepare(
        "SELECT p.id FROM packages p JOIN package_versions v ON v.package_id = p.id AND v.state = 'current' "
        "WHERE p.kind = 'bios_set' AND (p.id = 'bios:' || ?1 OR p.id NOT IN (SELECT 'bios:' || id FROM "
        "emulators)) ORDER BY p.id LIMIT 8");
    auto policy = db.prepare(
        "SELECT section, key, COALESCE(value, '') FROM emulator_policy WHERE emulator_id = ?1 "
        "ORDER BY section, key LIMIT 64");
    if (!bios || !bios->bind_text(1, emulator.emulator) || !policy ||
        !policy->bind_text(1, emulator.emulator)) {
        return db_error("ustawienia emulatora");
    }
    while (true) {
        const auto row = bios->step();
        if (!row) {
            return db_error("BIOS-y");
        }
        if (!*row) {
            break;
        }
        out.bios.push_back(bios->column_text(0));
    }
    while (true) {
        const auto row = policy->step();
        if (!row) {
            return db_error("ustawienia emulatora");
        }
        if (!*row) {
            return out;
        }
        out.launch_profile.settings.push_back(
            {policy->column_text(0), policy->column_text(1), policy->column_text(2)});
    }
}

std::expected<void, ServiceError> set_game_emulator_choice(db::Database& db, std::int64_t user_id,
                                                           std::int64_t game_id,
                                                           const std::optional<api::EmulatorChoice>& choice) {
    // Wersja z drugiej kolekcji automatów ma własne emulatory, więc i własny wybór (8-76).
    auto variant = account_choice(db, user_id, game_id);
    if (!variant) {
        const auto ranked = ranked_variants(db, user_id, game_id);
        if (!ranked) {
            return db_error("wersje gry");
        }
        if (!ranked->empty()) {
            variant = ranked->front().id;
        }
    }
    auto game = db.prepare(
        "SELECT COALESCE(v.system_id, g.system_id), CASE WHEN COALESCE(v.system_id, g.system_id) = "
        "g.system_id "
        "THEN g.id ELSE v.game_id END FROM games g LEFT JOIN rom_variants v ON v.id = ?2 "
        "WHERE g.id = ?1 AND g.source = 'emu' AND g.deleted = 0");
    if (!game || !game->bind_int(1, game_id) || !game->bind_int(2, variant.value_or(0))) {
        return db_error("gra");
    }
    const auto row = game->step();
    if (!row) {
        return db_error("gra");
    }
    if (!*row) {
        return std::unexpected(ServiceError{api::ErrorCode::not_found, "gra spoza emulacji"});
    }
    if (auto ok = check_choice(db, game->column_text(0), choice); !ok) {
        return ok;
    }
    auto st = choice ? db.prepare(
                           "INSERT INTO user_game_choice(user_id, game_id, choice_key) VALUES(?1, ?2, ?3) "
                           "ON CONFLICT(user_id, game_id) DO UPDATE SET choice_key = excluded.choice_key")
                     : db.prepare("DELETE FROM user_game_choice WHERE user_id = ?1 AND game_id = ?2");
    if (!st || !st->bind_int(1, user_id) || !st->bind_int(2, game->column_int(1)) ||
        (choice && !st->bind_text(3, choice_key(*choice))) || !st->step()) {
        return db_error("zapis wyboru emulatora");
    }
    return {};
}

std::expected<void, ServiceError> set_system_emulator_choice(
    db::Database& db, std::int64_t user_id, std::string_view system_id,
    const std::optional<api::EmulatorChoice>& choice) {
    auto system = db.prepare("SELECT 1 FROM systems WHERE id = ?1");
    if (!system || !system->bind_text(1, system_id)) {
        return db_error("system");
    }
    const auto row = system->step();
    if (!row) {
        return db_error("system");
    }
    if (!*row) {
        return std::unexpected(ServiceError{api::ErrorCode::not_found, "nieznany system"});
    }
    if (auto ok = check_choice(db, system_id, choice); !ok) {
        return ok;
    }
    auto st = choice
                  ? db.prepare(
                        "INSERT INTO user_system_choice(user_id, system_id, choice_key) VALUES(?1, ?2, ?3) "
                        "ON CONFLICT(user_id, system_id) DO UPDATE SET choice_key = excluded.choice_key")
                  : db.prepare("DELETE FROM user_system_choice WHERE user_id = ?1 AND system_id = ?2");
    if (!st || !st->bind_int(1, user_id) || !st->bind_text(2, system_id) ||
        (choice && !st->bind_text(3, choice_key(*choice))) || !st->step()) {
        return db_error("zapis wyboru emulatora");
    }
    return {};
}

std::expected<api::SystemEmulatorList, ServiceError> list_system_emulators(
    db::Database& db, std::optional<std::int64_t> user_id) {
    auto st = db.prepare(
        "SELECT s.id, COALESCE(s.name, s.id), COALESCE(CASE WHEN ?1 IS NULL THEN "
        "(SELECT choice_key FROM system_choice WHERE system_id = s.id) ELSE "
        "(SELECT choice_key FROM user_system_choice WHERE user_id = ?1 AND system_id = s.id) END, '') "
        "FROM systems s WHERE EXISTS (SELECT 1 FROM games g WHERE g.system_id = s.id AND g.source = 'emu' "
        "AND g.deleted = 0) ORDER BY s.name, s.id");
    if (!st || (user_id && !st->bind_int(1, *user_id))) {
        return db_error("emulatory systemów");
    }
    api::SystemEmulatorList out;
    while (true) {
        const auto row = st->step();
        if (!row) {
            return db_error("emulatory systemów");
        }
        if (!*row) {
            return out;
        }
        api::SystemEmulators x{st->column_text(0), st->column_text(1), {}, {}};
        const std::string chosen = st->column_text(2);
        auto options = system_options(db, x.system_id);
        if (!options) {
            return std::unexpected(options.error());
        }
        for (SystemOption& o : *options) {
            const bool picked = choice_key(o.option.choice) == chosen;
            if (user_id && !o.available && !o.downloadable && !picked) {
                continue;  // wybrany zostaje na liście także bez wersji na serwerze: gracz widzi, co zmienić
            }
            if (picked) {
                x.choice = o.option.choice;
            }
            x.options.push_back(std::move(o.option));
        }
        if (!x.options.empty()) {
            out.items.push_back(std::move(x));
        }
    }
}

std::expected<void, ServiceError> set_default_emulator(db::Database& db, std::string_view system_id,
                                                       const std::optional<api::EmulatorChoice>& choice) {
    const auto options = system_options(db, system_id);
    if (!options) {
        return std::unexpected(options.error());
    }
    if (options->empty()) {
        return std::unexpected(ServiceError{api::ErrorCode::not_found, "nieznany system"});
    }
    if (choice &&
        !std::ranges::any_of(*options, [&](const SystemOption& o) { return o.option.choice == *choice; })) {
        return std::unexpected(ServiceError{api::ErrorCode::validation_failed, "choice"});
    }
    auto st = choice ? db.prepare(
                           "INSERT INTO system_choice(system_id, choice_key) VALUES(?1, ?2) "
                           "ON CONFLICT(system_id) DO UPDATE SET choice_key = excluded.choice_key")
                     : db.prepare("DELETE FROM system_choice WHERE system_id = ?1");
    if (!st || !st->bind_text(1, system_id) || (choice && !st->bind_text(2, choice_key(*choice))) ||
        !st->step()) {
        return db_error("zapis domyślnego emulatora");
    }
    return {};
}

}  // namespace es::srv::emu
