#include "es/srv/emu/runtime_service.hpp"

#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <algorithm>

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
    return out.empty() ? fallback : out;
}

std::string serialize_str_array(const std::vector<std::string>& items) {
    json::array a;
    for (const std::string& s : items) {
        a.emplace_back(s);
    }
    return json::serialize(a);
}

}  // namespace

std::expected<std::vector<RuntimePackageInfo>, std::string> list_runtime_packages(db::Database& db) {
    auto st = db.prepare(
        "SELECT p.id, p.kind, v.index_sha256 "
        "FROM packages p "
        "JOIN package_versions v ON v.package_id = p.id AND v.state = 'current' "
        "WHERE p.kind IN ('bios_set', 'emulator', 'emu_core')");
    if (!st) {
        return std::unexpected("list_runtime_packages: prepare failed");
    }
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
                                                         std::int64_t game_id, std::int64_t variant_id) {
    // Sprawdzenie, że wariant należy do wskazanej gry.
    {
        auto chk = db.prepare("SELECT 1 FROM rom_variants WHERE id = ?1 AND game_id = ?2");
        if (!chk || !chk->bind_int(1, variant_id) || !chk->bind_int(2, game_id)) {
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
    if (!st || !st->bind_int(1, user_id) || !st->bind_int(2, game_id) || !st->bind_int(3, variant_id) ||
        !st->step()) {
        return std::unexpected("set_game_variant_choice: upsert failed");
    }
    return {};
}

std::expected<GameRuntimeInfo, std::string> resolve_game_runtime(
    db::Database& db, std::int64_t user_id, std::int64_t game_id,
    std::optional<std::int64_t> requested_variant_id) {
    std::optional<std::int64_t> chosen = requested_variant_id;
    api::VariantChoiceSource source = api::VariantChoiceSource::request;

    if (!chosen) {
        auto st = db.prepare("SELECT variant_id FROM user_variant_choice WHERE user_id=?1 AND game_id=?2");
        if (st && st->bind_int(1, user_id) && st->bind_int(2, game_id)) {
            if (auto r = st->step(); r && *r) {
                chosen = st->column_int(0);
                source = api::VariantChoiceSource::account;
            }
        }
    }
    if (!chosen) {
        // Domyślny pierwszy nieukryty wariant (albo pierwszy wariant gry).
        auto st = db.prepare("SELECT id FROM rom_variants WHERE game_id=?1 ORDER BY id ASC LIMIT 1");
        if (!st || !st->bind_int(1, game_id)) {
            return std::unexpected("resolve_game_runtime: variant query failed");
        }
        const auto r = st->step();
        if (!r || !*r) {
            return std::unexpected("resolve_game_runtime: gra nie ma wariantów ROM");
        }
        chosen = st->column_int(0);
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
