#include "es/srv/infra/save_store.hpp"

#include "store_util.hpp"

#include "es/storage/atomic_file.hpp"

#include <windows.h>

#include <algorithm>
#include <set>
#include <span>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace es::srv::infra {

namespace {

constexpr std::int64_t kDay = 24LL * 3600 * 1000;
constexpr std::int64_t kMaxUserBundles = 20'000;
constexpr std::uintmax_t kDiskReserve = std::uintmax_t{2} << 30U;  // na tym dysku bywa też baza serwera

using Arg = std::variant<std::int64_t, std::string_view>;

DbResult<Statement> prepared(Database& db, Sql sql, std::initializer_list<Arg> args) {
    auto s = db.prepare(sql);
    if (!s) {
        return s;
    }
    int i = 0;
    for (const Arg& a : args) {
        ++i;
        const auto r = std::holds_alternative<std::int64_t>(a)
                           ? s->bind_int(i, std::get<std::int64_t>(a))
                           : s->bind_text(i, std::get<std::string_view>(a));
        if (!r) {
            return std::unexpected(r.error());
        }
    }
    return s;
}

SaveErrc internal(const DbError& /*e*/) {
    return SaveErrc::internal;
}

// Te same pliki z tą samą treścią; sam czas zapisu się nie liczy, bo emulatory przepisują niezmienione pliki.
bool same_content(std::vector<api::SaveFile> a, std::vector<api::SaveFile> b) {
    for (auto* files : {&a, &b}) {
        for (api::SaveFile& f : *files) {
            f.mtime = 0;
        }
    }
    return a == b;
}

DbResult<void> exec(Database& db, Sql sql, std::initializer_list<Arg> args) {
    auto s = prepared(db, sql, args);
    return detail::run(s);
}

}  // namespace

std::filesystem::path SaveStore::path_of(std::int64_t user, const std::string& sha) const {
    return dir_ / std::to_string(user) / sha.substr(0, 2) / sha;
}

SaveResult<api::SaveChanges> SaveStore::changes(std::int64_t user, std::int64_t since) {
    // `+user_id`: po numerze wersji, więc pytanie bez zmian czyta zero wierszy.
    auto s = prepared(*db_,
                      "SELECT game, family, core, slot, kind, MAX(id) FROM save_versions WHERE +user_id = ?1 "
                      "AND id > ?2 GROUP BY game, family, core, slot, kind ORDER BY 6 LIMIT ?3",
                      {user, since, static_cast<std::int64_t>(api::kMaxSaveChanges)});
    api::SaveChanges out;
    for (;;) {
        const auto row = detail::first_row(s);
        if (!row) {
            return std::unexpected(SaveErrc::internal);
        }
        if (!*row) {
            return out;
        }
        const auto kind = api::parse<api::SaveKind>(s->column_text(4));
        if (!kind) {
            return std::unexpected(SaveErrc::internal);
        }
        out.items.push_back(
            {s->column_text(0),
             {s->column_text(1), s->column_text(2), static_cast<int>(s->column_int(3)), *kind},
             s->column_int(5)});
    }
}

SaveResult<api::SaveList> SaveStore::list(std::int64_t user, std::string_view game) {
    auto s =
        prepared(*db_,
                 "SELECT v.family, v.core, v.slot, v.kind, v.id, v.saved_at, ifnull(d.name, ''), "
                 "v.file_count, v.size FROM save_versions v LEFT JOIN devices d ON d.id = v.device_id "
                 "WHERE v.user_id = ?1 AND v.game = ?2 ORDER BY v.family, v.core, v.slot, v.kind, v.id DESC",
                 {user, game});
    api::SaveList out;
    if (const auto active = slot(user, game)) {
        out.active = *active;
    } else {
        return std::unexpected(active.error());
    }
    for (;;) {
        const auto row = detail::first_row(s);
        if (!row) {
            return std::unexpected(SaveErrc::internal);
        }
        if (!*row) {
            return out;
        }
        const auto kind = api::parse<api::SaveKind>(s->column_text(3));
        if (!kind) {
            return std::unexpected(SaveErrc::internal);
        }
        const api::SaveBundleKey key{s->column_text(0), s->column_text(1), static_cast<int>(s->column_int(2)),
                                     *kind};
        if (out.bundles.empty() || out.bundles.back().key != key) {
            out.bundles.push_back({key, {}});
        }
        out.bundles.back().versions.push_back(
            {s->column_int(4), s->column_int(5), s->column_text(6), s->column_int(7), s->column_int(8)});
    }
}

SaveResult<api::SaveSlot> SaveStore::slot(std::int64_t user, std::string_view game) {
    auto s = prepared(*db_, "SELECT slot, at FROM save_slots WHERE user_id = ?1 AND game = ?2", {user, game});
    const auto row = detail::first_row(s);
    if (!row) {
        return std::unexpected(SaveErrc::internal);
    }
    return *row ? api::SaveSlot{static_cast<int>(s->column_int(0)), s->column_int(1)} : api::SaveSlot{};
}

SaveResult<api::SaveSlot> SaveStore::set_slot(std::int64_t user, std::string_view game,
                                              const api::SaveSlot& s, std::int64_t now) {
    // Zegar urządzenia w przyszłości nie może zablokować późniejszych wyborów.
    // shortcut: ten sam limit gier konta co dla paczek; więcej nie zmieści się też zapisów.
    if (const auto r = exec(*db_,
                            "INSERT INTO save_slots(user_id, game, slot, at) SELECT ?1, ?2, ?3, min(?4, ?5) "
                            "WHERE (SELECT count(*) FROM save_slots WHERE user_id = ?1) < ?6 OR EXISTS("
                            "SELECT 1 FROM save_slots WHERE user_id = ?1 AND game = ?2) "
                            "ON CONFLICT(user_id, game) DO UPDATE SET slot = excluded.slot, at = excluded.at "
                            "WHERE excluded.at >= at",
                            {user, game, std::int64_t{s.slot}, s.at, now, kMaxUserBundles});
        !r) {
        return std::unexpected(SaveErrc::internal);
    }
    return slot(user, game);
}

SaveResult<std::optional<std::string>> SaveStore::files(std::int64_t user, std::string_view game,
                                                        std::int64_t version) {
    auto s =
        prepared(*db_, "SELECT files_json FROM save_versions WHERE id = ?1 AND user_id = ?2 AND game = ?3",
                 {version, user, game});
    const auto row = detail::first_row(s);
    if (!row) {
        return std::unexpected(SaveErrc::internal);
    }
    return *row ? std::optional(s->column_text(0)) : std::nullopt;
}

SaveResult<api::SaveCommitResult> SaveStore::commit(std::int64_t user, std::int64_t device,
                                                    std::string_view game, const api::SaveCommit& c,
                                                    std::int64_t now) {
    const std::string_view kind = api::to_string(c.key.kind);
    api::SaveFiles list{c.files};
    std::ranges::sort(list.files, {}, &api::SaveFile::name);
    const std::string body = api::to_json(list);

    auto tx = db_->begin();
    if (!tx) {
        return std::unexpected(SaveErrc::internal);
    }
    std::int64_t current = 0;
    bool same = false;
    {
        auto s = prepared(*db_,
                          "SELECT id, files_json FROM save_versions WHERE user_id = ?1 AND game = ?2 AND "
                          "family = ?3 AND core = ?4 AND slot = ?5 AND kind = ?6 ORDER BY id DESC LIMIT 1",
                          {user, game, c.key.family, c.key.core, std::int64_t{c.key.slot}, kind});
        const auto row = detail::first_row(s);
        if (!row) {
            return std::unexpected(SaveErrc::internal);
        }
        if (*row) {
            current = s->column_int(0);
            const auto stored = api::parse_save_files(s->column_text(1));
            same = stored && same_content(stored->files, list.files);
        }
    }
    if (c.base != current && !same) {  // `same` ze starym `base`: powtórzone żądanie po zgubionej odpowiedzi
        return std::unexpected(SaveErrc::conflict);
    }
    if (current == 0) {
        auto s =
            prepared(*db_,
                     "SELECT (SELECT count(*) FROM (SELECT DISTINCT game, family, core, slot, kind FROM "
                     "save_versions WHERE user_id = ?1)) >= ?3 OR (SELECT count(*) FROM (SELECT DISTINCT "
                     "family, core, slot, kind FROM save_versions WHERE user_id = ?1 AND game = ?2)) >= ?4",
                     {user, game, kMaxUserBundles, static_cast<std::int64_t>(api::kMaxSaveBundles)});
        const auto row = detail::first_row(s);
        if (!row) {
            return std::unexpected(SaveErrc::internal);
        }
        if (!*row || s->column_int(0) != 0) {
            return std::unexpected(SaveErrc::limit);
        }
    }

    api::SaveCommitResult out;
    std::set<std::string> wanted;
    std::int64_t size = 0;
    for (const api::SaveFile& f : list.files) {
        size += f.size;
        for (std::size_t i = 0; i < f.chunks.size(); ++i) {
            const std::string& sha = f.chunks[i];
            const auto file = chunk(user, sha);
            if (!file) {
                return std::unexpected(file.error());
            }
            const std::int64_t expected =
                std::min(api::kSaveChunk, f.size - static_cast<std::int64_t>(i) * api::kSaveChunk);
            if (*file && std::cmp_not_equal((*file)->size, expected)) {
                return std::unexpected(SaveErrc::invalid);
            }
            if (wanted.insert(sha).second && !*file) {
                out.missing.push_back(sha);
            }
        }
    }
    if (!out.missing.empty()) {
        return out;
    }
    if (same) {
        out.version = current;
        return out;
    }

    // Numer z zegara: po zaniku prądu albo przywróceniu bazy z kopii nie wraca numer, który klient już zna.
    auto insert = prepared(
        *db_,
        "INSERT INTO save_versions(id, user_id, game, family, core, slot, kind, device_id, "
        "saved_at, file_count, size, files_json) VALUES(max(?8, ifnull((SELECT seq FROM sqlite_sequence "
        "WHERE name = 'save_versions'), 0) + 1), ?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9, "
        "?10, ?11) RETURNING id",
        {user, game, c.key.family, c.key.core, std::int64_t{c.key.slot}, kind, device, now,
         static_cast<std::int64_t>(list.files.size()), size, body});
    if (const auto row = detail::first_row(insert); !row || !*row) {
        return std::unexpected(SaveErrc::internal);
    }
    out.version = insert->column_int(0);
    if (!detail::run(insert)) {
        return std::unexpected(SaveErrc::internal);
    }
    for (const std::string& sha : wanted) {
        ES_TRY(exec(*db_, "INSERT INTO save_refs(version_id, user_id, sha256) VALUES(?1, ?2, ?3)",
                    {out.version, user, sha})
                   .transform_error(internal));
    }
    ES_TRY(
        exec(*db_,
             "DELETE FROM save_versions WHERE id IN (SELECT id FROM save_versions WHERE user_id = ?1 AND "
             "game = ?2 AND family = ?3 AND core = ?4 AND slot = ?5 AND kind = ?6 ORDER BY id DESC LIMIT -1 "
             "OFFSET ?7)",
             {user, game, c.key.family, c.key.core, std::int64_t{c.key.slot}, kind,
              static_cast<std::int64_t>(api::kMaxSaveVersions)})
            .transform_error(internal));
    // Dopiero teraz: kawałki nowej wersji mają już odwołania.
    std::vector<std::string> gone;
    ES_TRY(make_room(user, 0, now, gone));
    ES_TRY(tx->commit().transform_error(internal));
    remove_files(user, gone);
    return out;
}

// Najpierw wiersz, potem plik: przerwanie zostawia najwyżej plik bez wpisu, który nadpisze ponowne wysłanie.
void SaveStore::remove_files(std::int64_t user, const std::vector<std::string>& gone) const {
    for (const std::string& sha : gone) {
        std::error_code ec;
        std::filesystem::remove(path_of(user, sha), ec);
    }
}

// Usuwa stare kawałki bez wersji, a gdy to za mało, najstarsze poprzednie wersje konta. Bieżących nie rusza.
SaveResult<void> SaveStore::make_room(std::int64_t user, std::int64_t need, std::int64_t now,
                                      std::vector<std::string>& gone) {
    const auto drop_chunks = [&](DbResult<Statement> s) -> SaveResult<std::int64_t> {
        std::int64_t freed = 0;
        for (;;) {
            const auto row = detail::first_row(s);
            if (!row) {
                return std::unexpected(SaveErrc::internal);
            }
            if (!*row) {
                return freed;
            }
            gone.push_back(s->column_text(0));
            freed += s->column_int(1);
        }
    };
    ES_TRY(drop_chunks(
        prepared(*db_,
                 "DELETE FROM save_chunks WHERE user_id = ?1 AND used_at < ?2 AND NOT EXISTS(SELECT 1 FROM "
                 "save_refs r "
                 "WHERE r.user_id = ?1 AND r.sha256 = save_chunks.sha256) RETURNING sha256, max(size, 4096)",
                 {user, now - kDay})));
    std::int64_t used = need;
    {
        auto s = prepared(
            *db_,
            "SELECT (SELECT ifnull(sum(max(size, 4096)), 0) FROM save_chunks WHERE user_id = ?1) + "
            "(SELECT ifnull(sum(octet_length(files_json)), 0) FROM save_versions WHERE user_id = ?1)",
            {user});
        const auto row = detail::first_row(s);
        if (!row || !*row) {
            return std::unexpected(SaveErrc::internal);
        }
        used += s->column_int(0);
    }
    while (used > max_user_bytes_) {
        std::int64_t oldest = 0;
        {
            auto s = prepared(
                *db_,
                "SELECT id, octet_length(files_json) FROM save_versions WHERE user_id = ?1 AND id NOT "
                "IN (SELECT max(id) FROM save_versions WHERE user_id = ?1 GROUP BY game, family, core, "
                "slot, kind) ORDER BY id LIMIT 1",
                {user});
            const auto row = detail::first_row(s);
            if (!row) {
                return std::unexpected(SaveErrc::internal);
            }
            if (!*row) {
                return std::unexpected(SaveErrc::limit);
            }
            oldest = s->column_int(0);
            used -= s->column_int(1);
        }
        const auto freed = drop_chunks(prepared(*db_,
                                                "DELETE FROM save_chunks WHERE user_id = ?1 AND sha256 IN "
                                                "(SELECT sha256 FROM save_refs WHERE version_id "
                                                "= ?2) AND NOT EXISTS(SELECT 1 FROM save_refs r WHERE "
                                                "r.user_id = ?1 AND r.sha256 = save_chunks.sha256 "
                                                "AND r.version_id <> ?2) RETURNING sha256, max(size, 4096)",
                                                {user, oldest}));
        if (!freed) {
            return std::unexpected(freed.error());
        }
        used -= *freed;
        ES_TRY(exec(*db_, "DELETE FROM save_versions WHERE id = ?1", {oldest}).transform_error(internal));
    }
    return {};
}

SaveResult<bool> SaveStore::needs_chunk(std::int64_t user, const std::string& sha, std::int64_t size,
                                        std::int64_t now) {
    auto touched =
        prepared(*db_, "UPDATE save_chunks SET used_at = ?3 WHERE user_id = ?1 AND sha256 = ?2 RETURNING 1",
                 {user, sha, now});
    const auto counted = detail::first_row(touched);  // zgubiony plik jest już w sumie konta
    if (!counted || (*counted && !detail::run(touched))) {
        return std::unexpected(SaveErrc::internal);
    }
    const auto known = chunk(user, sha);
    if (!known) {
        return std::unexpected(known.error());
    }
    if (*known) {
        return false;
    }
    auto tx = db_->begin();  // brak miejsca mimo sprzątania: poprzednie wersje zostają
    if (!tx) {
        return std::unexpected(SaveErrc::internal);
    }
    std::vector<std::string> gone;
    ES_TRY(make_room(user, *counted ? 0 : std::max<std::int64_t>(size, 4096), now, gone));
    ES_TRY(tx->commit().transform_error(internal));
    remove_files(user, gone);
    return true;
}

bool SaveStore::write(std::int64_t user, const std::string& sha, std::string_view bytes) const {
    const auto file = path_of(user, sha);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const auto* data =
        reinterpret_cast<const std::uint8_t*>(bytes.data());  // NOLINT(*-reinterpret-cast): bajty
    const auto space = std::filesystem::space(file.parent_path(), ec);
    return !ec && space.available > kDiskReserve &&
           storage::write_file_atomic(file, std::span(data, bytes.size())) == storage::AtomicWrite::ok;
}

SaveResult<void> SaveStore::add_chunk(std::int64_t user, const std::string& sha, std::int64_t size,
                                      std::int64_t now) {
    return exec(*db_,
                "INSERT OR REPLACE INTO save_chunks(user_id, sha256, size, used_at) VALUES(?1, ?2, ?3, ?4)",
                {user, sha, size, now})
        .transform_error(internal);
}

SaveResult<std::optional<SaveChunkFile>> SaveStore::chunk(std::int64_t user, const std::string& sha) {
    auto s = prepared(*db_, "SELECT size FROM save_chunks WHERE user_id = ?1 AND sha256 = ?2", {user, sha});
    const auto row = detail::first_row(s);
    if (!row) {
        return std::unexpected(SaveErrc::internal);
    }
    // Baza przywrócona z kopii może znać kawałek, którego nie ma na dysku: klient wyśle go jeszcze raz.
    // Tak samo z plikiem uciętym.
    if (!*row) {
        return std::optional<SaveChunkFile>{};
    }
    SaveChunkFile out{path_of(user, sha), static_cast<std::uint64_t>(s->column_int(0))};
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (GetFileAttributesExW(out.path.c_str(), GetFileExInfoStandard, &d) == 0 ||
        ((std::uint64_t{d.nFileSizeHigh} << 32U) | d.nFileSizeLow) != out.size) {
        return std::optional<SaveChunkFile>{};
    }
    return std::optional(std::move(out));
}

}  // namespace es::srv::infra
