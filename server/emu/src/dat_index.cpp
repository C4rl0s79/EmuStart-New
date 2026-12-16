#include "es/srv/emu/dat_index.hpp"

#include "es/crypto/hex.hpp"
#include "es/srv/emu/rom_rules.hpp"

#include <cctype>
#include <charconv>
#include <cstring>
#include <span>

namespace es::srv::emu {

namespace {

std::string unescape_xml(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            if (s.substr(i).starts_with("&amp;")) {
                out.push_back('&');
                i += 4;
                continue;
            }
            if (s.substr(i).starts_with("&lt;")) {
                out.push_back('<');
                i += 3;
                continue;
            }
            if (s.substr(i).starts_with("&gt;")) {
                out.push_back('>');
                i += 3;
                continue;
            }
            if (s.substr(i).starts_with("&quot;")) {
                out.push_back('"');
                i += 5;
                continue;
            }
            if (s.substr(i).starts_with("&apos;")) {
                out.push_back('\'');
                i += 5;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string xml_attr(std::string_view tag, std::string_view key) {
    const std::string pat = std::string(key) + "=\"";
    std::size_t search_from = 0;
    while (search_from < tag.size()) {
        const auto pos = tag.find(pat, search_from);
        if (pos == std::string_view::npos) {
            return {};
        }
        if (pos > 0 && std::isspace(static_cast<unsigned char>(tag[pos - 1])) != 0) {
            const std::size_t start = pos + pat.size();
            const auto end = tag.find('"', start);
            if (end == std::string_view::npos) {
                return {};
            }
            return unescape_xml(tag.substr(start, end - start));
        }
        search_from = pos + 1;
    }
    return {};
}

std::optional<std::uint64_t> parse_dec(std::string_view s) {
    if (s.empty()) {
        return std::nullopt;
    }
    std::uint64_t v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        return std::nullopt;
    }
    return v;
}

std::optional<std::uint32_t> parse_hex32(std::string_view s) {
    if (s.empty() || s.size() > 8) {
        return std::nullopt;
    }
    std::uint32_t v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v, 16);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        return std::nullopt;
    }
    return v;
}

std::optional<crypto::Sha1Digest> parse_sha1_hex(std::string_view hex) {
    if (hex.size() != 40) {
        return std::nullopt;
    }
    crypto::Sha1Digest out{};
    for (std::size_t i = 0; i < 20; ++i) {
        std::uint8_t byte = 0;
        const auto [ptr, ec] = std::from_chars(hex.data() + i * 2, hex.data() + i * 2 + 2, byte, 16);
        if (ec != std::errc{} || ptr != hex.data() + i * 2 + 2) {
            return std::nullopt;
        }
        out[i] = byte;
    }
    return out;
}

}  // namespace

std::vector<DatEntry> parse_logiqx_dat(std::string_view xml_text) {
    std::vector<DatEntry> out;
    std::string cur_game;
    std::string cur_set;
    std::string cur_serial;
    bool in_game = false;

    std::size_t pos = 0;
    while (pos < xml_text.size()) {
        const auto lt = xml_text.find('<', pos);
        if (lt == std::string_view::npos) {
            break;
        }
        const auto gt = xml_text.find('>', lt + 1);
        if (gt == std::string_view::npos) {
            break;
        }
        const std::string_view tag = xml_text.substr(lt + 1, gt - lt - 1);
        pos = gt + 1;

        if (tag.starts_with("game ") || tag.starts_with("machine ")) {
            cur_game = xml_attr(tag, "name");
            const std::string cloneof = xml_attr(tag, "cloneof");
            cur_set = cloneof.empty() ? cur_game : cloneof;
            cur_serial.clear();
            in_game = !cur_game.empty();
        } else if (tag == "/game" || tag == "/machine") {
            in_game = false;
            cur_game.clear();
            cur_set.clear();
            cur_serial.clear();
        } else if (in_game && tag == "serial") {
            const auto close = xml_text.find("</serial>", pos);
            if (close != std::string_view::npos) {
                cur_serial = unescape_xml(xml_text.substr(pos, close - pos));
                pos = close + 9;
            }
        } else if (in_game && tag.starts_with("rom ")) {
            DatEntry e;
            e.name = cur_game;
            e.set_name = cur_set;
            e.serial = cur_serial;
            if (const auto sz = parse_dec(xml_attr(tag, "size"))) {
                e.size = *sz;
            }
            if (const auto crc = parse_hex32(xml_attr(tag, "crc"))) {
                e.crc32 = *crc;
            }
            e.sha1 = parse_sha1_hex(xml_attr(tag, "sha1"));
            if (e.sha1 || e.crc32 != 0 || !e.set_name.empty()) {
                out.push_back(std::move(e));
            }
        }
    }
    return out;
}

std::expected<std::int64_t, std::string> load_dat_to_db(db::Database& db, api::DatKind kind,
                                                        std::string_view system_id, std::string_view version,
                                                        std::string_view xml_text, std::int64_t now_ms) {
    const auto entries = parse_logiqx_dat(xml_text);
    const crypto::Sha256Digest digest = crypto::sha256(xml_text);

    // Idempotentność: ten sam DAT dla tego samego systemu nie tworzy duplikatu.
    {
        auto existing = db.prepare("SELECT id FROM dat_sources WHERE system_id = ?1 AND sha256 = ?2 LIMIT 1");
        if (existing && existing->bind_text(1, system_id) &&
            existing->bind_blob(2, std::as_bytes(std::span(digest)))) {
            if (auto r = existing->step(); r && *r) {
                return existing->column_int(0);
            }
        }
    }

    auto tx = db.begin();
    if (!tx) {
        return std::unexpected("load_dat_to_db: begin failed");
    }
    auto ins_src = db.prepare(
        "INSERT INTO dat_sources(kind, system_id, version, sha256, loaded_at) VALUES(?1, ?2, ?3, ?4, ?5)");
    if (!ins_src || !ins_src->bind_text(1, api::to_string(kind)) || !ins_src->bind_text(2, system_id) ||
        !ins_src->bind_text(3, version) || !ins_src->bind_blob(4, std::as_bytes(std::span(digest))) ||
        !ins_src->bind_int(5, now_ms) || !ins_src->step()) {
        return std::unexpected("load_dat_to_db: insert dat_sources failed");
    }
    const std::int64_t dat_id = db.last_insert_rowid();

    auto ins_ent = db.prepare(
        "INSERT INTO dat_entries(dat_id, name, set_name, serial, size, crc32, sha1) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7)");
    if (!ins_ent) {
        return std::unexpected("load_dat_to_db: prepare dat_entries failed");
    }
    for (const DatEntry& e : entries) {
        if (!ins_ent->reset() || !ins_ent->bind_int(1, dat_id) || !ins_ent->bind_text(2, e.name) ||
            !ins_ent->bind_text(3, e.set_name) || !ins_ent->bind_text(4, e.serial) ||
            !ins_ent->bind_int(5, static_cast<std::int64_t>(e.size)) ||
            !ins_ent->bind_int(6, static_cast<std::int64_t>(e.crc32))) {
            return std::unexpected("load_dat_to_db: bind dat_entries failed");
        }
        if (e.sha1) {
            if (!ins_ent->bind_blob(7, std::as_bytes(std::span(*e.sha1)))) {
                return std::unexpected("load_dat_to_db: bind sha1 failed");
            }
        } else {
            if (!ins_ent->bind_null(7)) {
                return std::unexpected("load_dat_to_db: bind null sha1 failed");
            }
        }
        if (!ins_ent->step()) {
            return std::unexpected("load_dat_to_db: step dat_entries failed");
        }
    }
    if (!tx->commit()) {
        return std::unexpected("load_dat_to_db: commit failed");
    }
    return dat_id;
}

std::expected<RomIdentityMatch, std::string> resolve_rom_identity(
    db::Database& db, std::string_view system_id, const std::optional<crypto::Sha1Digest>& sha1,
    std::optional<std::uint32_t> crc32, std::optional<std::uint64_t> size, std::string_view arcade_set,
    std::string_view serial, const std::optional<crypto::Sha256Digest>& file_sha256,
    std::string_view fallback_name) {
    // 1. dat_sha1
    if (sha1) {
        auto st = db.prepare(
            "SELECT e.name FROM dat_entries e JOIN dat_sources s ON s.id = e.dat_id "
            "WHERE s.system_id = ?1 AND e.sha1 = ?2 LIMIT 1");
        if (st && st->bind_text(1, system_id) && st->bind_blob(2, std::as_bytes(std::span(*sha1)))) {
            if (auto r = st->step(); r && *r) {
                return RomIdentityMatch{api::RomIdentityMethod::dat_sha1, crypto::to_hex(*sha1),
                                        st->column_text(0)};
            }
        }
    }
    // 2. dat_crc32_size
    if (crc32 && size) {
        auto st = db.prepare(
            "SELECT e.name FROM dat_entries e JOIN dat_sources s ON s.id = e.dat_id "
            "WHERE s.system_id = ?1 AND e.crc32 = ?2 AND e.size = ?3 LIMIT 1");
        if (st && st->bind_text(1, system_id) && st->bind_int(2, static_cast<std::int64_t>(*crc32)) &&
            st->bind_int(3, static_cast<std::int64_t>(*size))) {
            if (auto r = st->step(); r && *r) {
                return RomIdentityMatch{api::RomIdentityMethod::dat_crc32_size,
                                        std::to_string(*crc32) + ":" + std::to_string(*size),
                                        st->column_text(0)};
            }
        }
    }
    // 3. arcade_set
    if (!arcade_set.empty()) {
        auto st = db.prepare(
            "SELECT e.name FROM dat_entries e JOIN dat_sources s ON s.id = e.dat_id "
            "WHERE s.system_id = ?1 AND e.set_name = ?2 LIMIT 1");
        if (st && st->bind_text(1, system_id) && st->bind_text(2, arcade_set)) {
            if (auto r = st->step(); r && *r) {
                return RomIdentityMatch{api::RomIdentityMethod::arcade_set,
                                        std::string(system_id) + ":" + std::string(arcade_set),
                                        st->column_text(0)};
            }
        }
    }
    // 4. disc_serial
    if (!serial.empty()) {
        auto st = db.prepare(
            "SELECT e.name FROM dat_entries e JOIN dat_sources s ON s.id = e.dat_id "
            "WHERE s.system_id = ?1 AND e.serial = ?2 LIMIT 1");
        if (st && st->bind_text(1, system_id) && st->bind_text(2, serial)) {
            if (auto r = st->step(); r && *r) {
                return RomIdentityMatch{api::RomIdentityMethod::disc_serial, std::string(serial),
                                        st->column_text(0)};
            }
        }
    }
    // 5. file_sha256
    if (file_sha256) {
        return RomIdentityMatch{api::RomIdentityMethod::file_sha256, crypto::to_hex(*file_sha256),
                                std::string(fallback_name)};
    }
    // 6. name (ostatnia deska ratunku)
    return RomIdentityMatch{api::RomIdentityMethod::name, base_title(fallback_name),
                            std::string(fallback_name)};
}

}  // namespace es::srv::emu
