#include "es/srv/emu/bios_store.hpp"

#include <algorithm>
#include <cstring>
#include <regex>

namespace es::srv::emu {

CoreInfoMeta parse_core_info(std::string_view info_text) {
    static const std::regex kVer(R"(^\s*display_version\s*=\s*\"([^\"]+)\")");
    static const std::regex kFw(R"(^\s*firmware\d+_path\s*=\s*\"([^\"]+)\")");

    CoreInfoMeta out;
    std::size_t pos = 0;
    while (pos <= info_text.size()) {
        const auto eol = info_text.find('\n', pos);
        std::string line(eol == std::string_view::npos ? info_text.substr(pos)
                                                       : info_text.substr(pos, eol - pos));
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::smatch m;
        if (std::regex_search(line, m, kVer)) {
            out.display_version = m[1].str();
        } else if (std::regex_search(line, m, kFw)) {
            std::string rel = m[1].str();
            std::ranges::replace(rel, '\\', '/');
            while (!rel.empty() && rel.front() == '/') {
                rel.erase(rel.begin());
            }
            const bool bad =
                rel.empty() || rel.find("..") != std::string::npos || (rel.size() >= 2 && rel[1] == ':');
            if (!bad) {
                out.firmware_paths.push_back(std::move(rel));
            }
        }
        if (eol == std::string_view::npos) {
            break;
        }
        pos = eol + 1;
    }
    return out;
}

std::expected<std::int64_t, std::string> register_bios_file(db::Database& db, std::string_view system_id,
                                                            std::string_view filename,
                                                            std::span<const std::uint8_t> bytes,
                                                            std::int64_t /*now_ms*/) {
    const crypto::Sha256Digest sha = crypto::sha256(bytes);
    const crypto::Md5Digest md5 = crypto::md5(bytes);
    auto st = db.prepare(
        "INSERT INTO bios_files(sha256, rel_path, size, md5, crc32, known_name, system_id, verified) "
        "VALUES(?1, ?2, ?3, ?4, 0, ?5, ?6, 'unverified') "
        "ON CONFLICT(sha256) DO UPDATE SET rel_path=excluded.rel_path, size=excluded.size, "
        "system_id=excluded.system_id");
    if (!st || !st->bind_blob(1, std::as_bytes(std::span(sha))) || !st->bind_text(2, filename) ||
        !st->bind_int(3, static_cast<std::int64_t>(bytes.size())) ||
        !st->bind_blob(4, std::as_bytes(std::span(md5))) || !st->bind_text(5, filename) ||
        !st->bind_text(6, system_id) || !st->step()) {
        return std::unexpected("register_bios_file: upsert failed");
    }
    return 1;
}

std::expected<std::vector<BiosRecord>, std::string> list_bios_for_system(db::Database& db,
                                                                         std::string_view system_id) {
    auto st = db.prepare(
        "SELECT system_id, rel_path, sha256, size FROM bios_files WHERE system_id=?1 ORDER BY rel_path");
    if (!st || !st->bind_text(1, system_id)) {
        return std::unexpected("list_bios_for_system: prepare/bind failed");
    }
    std::vector<BiosRecord> out;
    while (true) {
        const auto row = st->step();
        if (!row) {
            return std::unexpected("list_bios_for_system: step failed");
        }
        if (!*row) {
            break;
        }
        BiosRecord r;
        r.system_id = st->column_text(0);
        r.filename = st->column_text(1);
        const auto blob = st->column_blob(2);
        if (blob.size() == r.sha256.size()) {
            std::memcpy(r.sha256.data(), blob.data(), r.sha256.size());
        }
        r.size = static_cast<std::uint64_t>(st->column_int(3));
        out.push_back(std::move(r));
    }
    return out;
}

}  // namespace es::srv::emu
