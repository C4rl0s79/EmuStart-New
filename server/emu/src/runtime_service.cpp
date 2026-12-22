#include "es/srv/emu/runtime_service.hpp"

#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <cctype>
#include <limits>
#include <tuple>

namespace es::srv::emu {

namespace {

namespace json = boost::json;

int kind_order(api::PackageKind k) noexcept {
    if (k == api::PackageKind::bios_set) {
        return 0;
    }
    if (k == api::PackageKind::emulator) {
        return 1;
    }
    if (k == api::PackageKind::emu_core) {
        return 2;
    }
    return 3;
}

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
    auto st = db.prepare("SELECT variant_id FROM user_variant_choice WHERE user_id=?1 AND game_id=?2");
    if (st && st->bind_int(1, user_id) && st->bind_int(2, game_id)) {
        if (auto r = st->step(); r && *r && !st->column_is_null(0)) {
            return st->column_int(0);
        }
    }
    return std::nullopt;
}

// Wszystkie wersje gry od najlepszej dla konta (ADR 0021); pierwsza = domyślna.
std::expected<std::vector<api::RomVariant>, std::string> ranked_variants(db::Database& db,
                                                                         std::int64_t user_id,
                                                                         std::int64_t game_id) {
    const UserEmuPrefs prefs = get_user_emu_prefs(db, user_id).value_or(UserEmuPrefs{});
    auto st = db.prepare(
        "SELECT id, COALESCE(regions_json, '[]'), COALESCE(languages_json, '[]'), COALESCE(tags, 0), "
        "COALESCE(trans_lang, ''), COALESCE(name, ''), COALESCE(discs, 1), COALESCE(size, 0), "
        "COALESCE(verified, 0) FROM rom_variants WHERE game_id=?1 ORDER BY id ASC");
    if (!st || !st->bind_int(1, game_id)) {
        return std::unexpected("wersje gry: baza");
    }
    constexpr std::uint32_t kHiddenMask =
        api::mask_bit(api::RomVariantTag::beta) | api::mask_bit(api::RomVariantTag::demo) |
        api::mask_bit(api::RomVariantTag::pirate) | api::mask_bit(api::RomVariantTag::unlicensed) |
        api::mask_bit(api::RomVariantTag::program) | api::mask_bit(api::RomVariantTag::bad_dump);
    constexpr std::size_t kNone = (std::numeric_limits<std::size_t>::max)();
    using Score = std::tuple<int, int, int, std::size_t, std::size_t, std::int64_t>;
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
        const int hidden_pen = !prefs.show_hidden_variants && v.hidden ? 1 : 0;
        // Klon z automatu dopiero za zestawem głównym (NXT: domyślny jest rodzic).
        const int alt_pen = (tags & api::mask_bit(api::RomVariantTag::alternate)) != 0U ? 1 : 0;
        const Score score{hidden_pen, trans_pen, alt_pen, region, language, v.id};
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

}  // namespace

std::expected<std::vector<RuntimePackageInfo>, std::string> list_runtime_packages(db::Database& db) {
    auto st = db.prepare(
        "SELECT p.id, p.kind, v.index_sha256, "
        "COALESCE((SELECT SUM(m.size) FROM version_units vu JOIN manifests m ON m.sha256 = "
        "vu.manifest_sha256 "
        "WHERE vu.version_id = v.id), 0) "
        "FROM packages p "
        "JOIN package_versions v ON v.package_id = p.id AND v.state = 'current' "
        "WHERE p.kind IN ('bios_set', 'emulator', 'emu_core')");
    if (!st) {
        return std::unexpected("list_runtime_packages: prepare failed");
    }
    auto sys_st =
        db.prepare("SELECT system_id FROM system_defaults WHERE choice_key = ?1 ORDER BY system_id");
    std::vector<RuntimePackageInfo> out;
    while (true) {
        const auto row = st->step();
        if (!row) {
            return std::unexpected("list_runtime_packages: step failed");
        }
        if (!*row) {
            break;
        }
        const auto kind = api::parse<api::PackageKind>(st->column_text(1));
        if (!kind) {
            continue;
        }
        RuntimePackageInfo info;
        info.package_id = st->column_text(0);
        info.kind = *kind;
        const auto blob = st->column_blob(2);
        info.index_sha256_hex = crypto::to_hex(
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(blob.data()), blob.size()));
        info.total_size = static_cast<std::uint64_t>(std::max<std::int64_t>(0, st->column_int(3)));
        if (sys_st && sys_st->reset() && sys_st->bind_text(1, info.package_id)) {
            while (const auto srow = sys_st->step()) {
                if (!*srow) {
                    break;
                }
                info.systems.push_back(sys_st->column_text(0));
            }
        }
        out.push_back(std::move(info));
    }
    std::ranges::sort(out, [](const RuntimePackageInfo& a, const RuntimePackageInfo& b) {
        if (kind_order(a.kind) != kind_order(b.kind)) {
            return kind_order(a.kind) < kind_order(b.kind);
        }
        return a.package_id < b.package_id;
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
        auto chk = db.prepare("SELECT 1 FROM rom_variants WHERE id = ?1 AND game_id = ?2");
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

std::expected<GameRuntimeInfo, std::string> resolve_game_runtime(
    db::Database& db, std::int64_t user_id, std::int64_t game_id,
    std::optional<std::int64_t> requested_variant_id) {
    std::optional<std::int64_t> chosen = requested_variant_id;
    api::VariantChoiceSource source = api::VariantChoiceSource::request;

    if (!chosen) {
        chosen = account_choice(db, user_id, game_id);
        source = api::VariantChoiceSource::account;
    }
    if (!chosen) {
        const auto ranked = ranked_variants(db, user_id, game_id);
        if (!ranked) {
            return std::unexpected(ranked.error());
        }
        if (ranked->empty()) {
            return std::unexpected("resolve_game_runtime: gra nie ma wariantów ROM");
        }
        chosen = ranked->front().id;
        source = api::VariantChoiceSource::default_;
    }

    auto vq = db.prepare("SELECT system_id FROM rom_variants WHERE id=?1 AND game_id=?2");
    if (!vq || !vq->bind_int(1, *chosen) || !vq->bind_int(2, game_id)) {
        return std::unexpected("resolve_game_runtime: variant lookup failed");
    }
    const auto vr = vq->step();
    if (!vr || !*vr) {
        return std::unexpected("resolve_game_runtime: wybrany wariant nie istnieje");
    }

    GameRuntimeInfo info;
    info.game_id = game_id;
    info.variant_id = *chosen;
    info.system_id = vq->column_text(0);
    info.rom_package_id = "rom:" + std::to_string(*chosen);
    info.choice_source = source;

    // Domyślny wybór emulatora/rdzenia z `system_defaults`.
    auto dq =
        db.prepare("SELECT choice_key FROM system_defaults WHERE system_id=?1 ORDER BY priority ASC LIMIT 1");
    if (dq && dq->bind_text(1, info.system_id)) {
        if (auto dr = dq->step(); dr && *dr) {
            info.emulator_choice = dq->column_text(0);
        }
    }
    return info;
}

}  // namespace es::srv::emu
