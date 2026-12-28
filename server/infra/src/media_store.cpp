#include "es/srv/infra/media_store.hpp"

#include "store_util.hpp"

#include "es/crypto/hex.hpp"
#include "es/srv/domain/library.hpp"
#include "es/storage/atomic_file.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <span>

namespace es::srv::infra {

namespace {

using detail::first_row;
using detail::run;
using domain::Id;

constexpr std::int64_t kMaxStoredSeries = 20'000;  // na właściciela: wspólne albo jedno konto
constexpr std::uintmax_t kMaxVariantBytes = std::uintmax_t{64} << 20U;

std::unexpected<MediaError> fail(MediaErrc code, std::string message) {
    return std::unexpected(MediaError{code, std::move(message)});
}

std::unexpected<MediaError> db_fail(const DbError& e) {
    return fail(MediaErrc::db_error, e.message);
}

std::span<const std::byte> bytes_of(const crypto::Sha256Digest& d) noexcept {
    return std::as_bytes(std::span(d));
}

crypto::Sha256Digest digest_of(const std::vector<std::byte>& blob) {
    crypto::Sha256Digest d{};
    if (blob.size() == d.size()) {
        std::memcpy(d.data(), blob.data(), d.size());
    }
    return d;
}

std::string_view extension(std::string_view mime) {
    if (mime == "image/png") {
        return "png";
    }
    if (mime == "image/jpeg") {
        return "jpg";
    }
    return "webp";
}

// Ścieżka względna wyłącznie z hasha i stałego rozszerzenia.
std::string rel_path_of(const crypto::Sha256Digest& sha, std::string_view mime) {
    const std::string hex = crypto::to_hex(sha);
    return hex.substr(0, 2) + "/" + hex.substr(2, 2) + "/" + hex + "." + std::string(extension(mime));
}

}  // namespace

MediaResult<Id> MediaStore::add(const ReencodedImage& image) {
    if (!api::is_media_mime(image.mime) || image.w < 1 || image.w > 16384 || image.h < 1 || image.h > 16384) {
        return fail(MediaErrc::invalid, "niepoprawny typ albo wymiary grafiki");
    }
    const auto orig = std::ranges::find_if(
        image.variants, [](const ReencodedVariant& v) { return v.variant == api::MediaVariant::orig; });
    if (orig == image.variants.end() || image.variants.size() > api::kMaxMediaVariants) {
        return fail(MediaErrc::invalid, "brak wariantu orig albo za dużo wariantów");
    }
    {
        auto existing = db_->prepare("SELECT id FROM media WHERE sha256 = ?1");
        if (existing) {
            ES_TRY(existing->bind_blob(1, bytes_of(image.source_sha256)).transform_error([](DbError e) {
                return MediaError{MediaErrc::db_error, std::move(e.message)};
            }));
        }
        auto row = first_row(existing);
        if (!row) {
            return db_fail(row.error());
        }
        if (*row) {
            return existing->column_int(0);
        }
    }

    // Najpierw pliki (atomowo), potem wiersze: przerwanie zostawia najwyżej osierocone pliki, nigdy wiersz
    // bez pliku.
    struct Written {
        api::MediaVariant variant;
        crypto::Sha256Digest sha;
        std::string rel;
        std::size_t size;
    };
    std::vector<Written> written;
    for (const ReencodedVariant& v : image.variants) {
        if (v.bytes.empty() || v.bytes.size() > kMaxVariantBytes) {
            return fail(MediaErrc::invalid, "pusty albo za duży wariant");
        }
        const crypto::Sha256Digest sha = crypto::sha256(std::span(v.bytes));
        const std::string rel = rel_path_of(sha, image.mime);
        const std::filesystem::path path = dir_ / rel;
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            std::filesystem::create_directories(path.parent_path(), ec);
            if (storage::write_file_atomic(path, v.bytes) != storage::AtomicWrite::ok) {
                return fail(MediaErrc::io_error, "zapis pliku wariantu nie powiódł się");
            }
        }
        written.push_back(Written{v.variant, sha, rel, v.bytes.size()});
    }

    auto tx = db_->begin();
    if (!tx) {
        return db_fail(tx.error());
    }
    const auto& orig_written =
        *std::ranges::find_if(written, [](const Written& w) { return w.variant == api::MediaVariant::orig; });
    auto ins = db_->prepare(
        "INSERT INTO media(sha256, mime, w, h, animated, bytes, rel_path) VALUES(?1, ?2, ?3, ?4, ?5, ?6, "
        "?7)");
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    if (ins) {
        ES_TRY(ins->bind_blob(1, bytes_of(image.source_sha256)).transform_error(as_media));
        ES_TRY(ins->bind_text(2, image.mime).transform_error(as_media));
        ES_TRY(ins->bind_int(3, image.w).transform_error(as_media));
        ES_TRY(ins->bind_int(4, image.h).transform_error(as_media));
        ES_TRY(ins->bind_int(5, image.animated ? 1 : 0).transform_error(as_media));
        ES_TRY(ins->bind_int(6, static_cast<std::int64_t>(orig_written.size)).transform_error(as_media));
        ES_TRY(ins->bind_text(7, orig_written.rel).transform_error(as_media));
    }
    if (auto r = run(ins); !r) {
        return db_fail(r.error());
    }
    const Id media_id = db_->last_insert_rowid();
    for (const Written& w : written) {
        auto v = db_->prepare(
            "INSERT INTO media_variants(media_id, variant, sha256, rel_path) VALUES(?1, ?2, ?3, ?4)");
        if (v) {
            ES_TRY(v->bind_int(1, media_id).transform_error(as_media));
            ES_TRY(v->bind_text(2, api::to_string(w.variant)).transform_error(as_media));
            ES_TRY(v->bind_blob(3, bytes_of(w.sha)).transform_error(as_media));
            ES_TRY(v->bind_text(4, w.rel).transform_error(as_media));
        }
        if (auto r = run(v); !r) {
            return db_fail(r.error());  // także powtórzony wariant (PK)
        }
    }
    if (auto c = tx->commit(); !c) {
        return db_fail(c.error());
    }
    return media_id;
}

MediaResult<void> MediaStore::link(Id game_id, api::MediaKind kind, Id media_id, api::MediaSource source,
                                   bool is_default) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto tx = db_->begin();
    if (!tx) {
        return db_fail(tx.error());
    }
    if (is_default) {
        auto clear = db_->prepare("UPDATE game_media SET is_default = 0 WHERE game_id = ?1 AND kind = ?2");
        if (clear) {
            ES_TRY(clear->bind_int(1, game_id).transform_error(as_media));
            ES_TRY(clear->bind_text(2, api::to_string(kind)).transform_error(as_media));
        }
        if (auto r = run(clear); !r) {
            return db_fail(r.error());
        }
    }
    auto s = db_->prepare(
        "INSERT INTO game_media(game_id, kind, media_id, source, fetched_by, is_default) "
        "VALUES(?1, ?2, ?3, ?4, NULL, ?5) ON CONFLICT(game_id, kind, media_id) DO UPDATE SET "
        "source = excluded.source, is_default = excluded.is_default");
    if (s) {
        ES_TRY(s->bind_int(1, game_id).transform_error(as_media));
        ES_TRY(s->bind_text(2, api::to_string(kind)).transform_error(as_media));
        ES_TRY(s->bind_int(3, media_id).transform_error(as_media));
        ES_TRY(s->bind_text(4, api::to_string(source)).transform_error(as_media));
        ES_TRY(s->bind_int(5, is_default ? 1 : 0).transform_error(as_media));
    }
    if (auto r = run(s); !r) {
        return db_fail(r.error());
    }
    if (auto c = tx->commit(); !c) {
        return db_fail(c.error());
    }
    return {};
}

MediaResult<api::MediaPlanPage> MediaStore::plan(Id user_id, Id device_id, std::size_t limit) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    // shortcut: zawsze wariant `orig` (okładki GOG są małe, tła ≤ 2000 px); w1920/w3840 dla teł, gdy serwer
    // zacznie je tworzyć.
    auto s = db_->prepare(
        "WITH chosen AS ("
        " SELECT gm.game_id, gm.kind, COALESCE(c.media_id, gm.media_id) AS media_id FROM game_media gm"
        " LEFT JOIN user_media_choice c ON c.user_id = ?1 AND c.game_id = gm.game_id AND c.kind = gm.kind"
        " WHERE gm.is_default = 1"
        " UNION SELECT c.game_id, c.kind, c.media_id FROM user_media_choice c WHERE c.user_id = ?1 AND NOT "
        "EXISTS("
        "  SELECT 1 FROM game_media g2 WHERE g2.game_id = c.game_id AND g2.kind = c.kind AND g2.is_default = "
        "1))"
        " SELECT ch.game_id, ch.kind, m.sha256, g.source || ':' || e.ext_id FROM chosen ch"
        " JOIN media m ON m.id = ch.media_id"
        " JOIN games g ON g.id = ch.game_id AND g.deleted = 0"
        // Klucz gry (5c-29); gra bez numeru platformy nie istnieje dla klientów.
        " JOIN game_ext_ids e ON e.game_id = g.id AND e.source = g.source"
        " LEFT JOIN device_media dm ON dm.device_id = ?2 AND dm.game_id = ch.game_id AND dm.kind = ch.kind"
        " WHERE ch.kind IN ('cover', 'background', 'logo', 'icon')"
        " AND (dm.sha256 IS NULL OR dm.sha256 <> m.sha256)"
        " ORDER BY ch.game_id, ch.kind LIMIT ?3");
    if (s) {
        ES_TRY(s->bind_int(1, user_id).transform_error(as_media));
        ES_TRY(s->bind_int(2, device_id).transform_error(as_media));
        ES_TRY(s->bind_int(3, static_cast<std::int64_t>(limit)).transform_error(as_media));
    }
    api::MediaPlanPage page;
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return db_fail(row.error());
        }
        if (!*row) {
            break;
        }
        const auto kind = api::parse<api::MediaKind>(s->column_text(1));
        if (!kind) {
            continue;
        }
        api::MediaPlanItem item;
        item.game_id = s->column_text(3);
        item.kind = *kind;
        item.sha256 = crypto::to_hex(digest_of(s->column_blob(2)));
        item.sources = {api::MediaPlanSource{}};
        page.items.push_back(std::move(item));
    }
    return page;
}

MediaResult<void> MediaStore::report(Id device_id, const api::DeviceMediaReport& report,
                                     std::int64_t now_ms) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto tx = db_->begin();
    if (!tx) {
        return db_fail(tx.error());
    }
    for (const api::DeviceMediaItem& i : report.items) {
        const auto sha = crypto::sha256_from_hex(i.sha256);
        if (!sha) {
            return std::unexpected(MediaError{MediaErrc::invalid, "sha256"});
        }
        const auto key = domain::split_game_key(i.game_id);
        if (!key) {
            return std::unexpected(MediaError{MediaErrc::invalid, "game_id"});
        }
        // Klucz gry → numer wewnętrzny; nieznana gra (np. usunięta w międzyczasie) jest pomijana.
        auto s = db_->prepare(
            "INSERT INTO device_media(device_id, game_id, kind, sha256, source, fetched_at) "
            "SELECT ?1, e.game_id, ?3, ?4, ?5, ?6 FROM game_ext_ids e JOIN games g ON g.id = e.game_id "
            "AND g.source = e.source WHERE e.source = ?2 AND e.ext_id = ?7 "
            "ON CONFLICT(device_id, game_id, kind) DO UPDATE SET "
            "sha256 = excluded.sha256, source = excluded.source, fetched_at = excluded.fetched_at");
        if (s) {
            ES_TRY(s->bind_int(1, device_id).transform_error(as_media));
            ES_TRY(s->bind_text(2, api::to_string(key->source)).transform_error(as_media));
            ES_TRY(s->bind_text(7, key->ext_id).transform_error(as_media));
            ES_TRY(s->bind_text(3, api::to_string(i.kind)).transform_error(as_media));
            ES_TRY(s->bind_blob(4, std::as_bytes(std::span(*sha))).transform_error(as_media));
            ES_TRY(s->bind_text(5, api::to_string(i.source)).transform_error(as_media));
            ES_TRY(s->bind_int(6, now_ms).transform_error(as_media));
        }
        if (auto r = run(s); !r) {
            return db_fail(r.error());
        }
    }
    if (auto c = tx->commit(); !c) {
        return db_fail(c.error());
    }
    return {};
}

MediaResult<void> MediaStore::forget(Id device_id) {
    auto s = db_->prepare("DELETE FROM device_media WHERE device_id = ?1");
    if (!s) {
        return db_fail(s.error());
    }
    if (auto b = s->bind_int(1, device_id); !b) {
        return db_fail(b.error());
    }
    if (auto r = run(s); !r) {
        return db_fail(r.error());
    }
    return {};
}

MediaResult<api::ArtChoicePage> MediaStore::art_choices(Id user_id, std::int64_t since) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto s = db_->prepare(
        "SELECT rev, target, kind, animated, provider, ref, user_id FROM art_choice "
        "WHERE rev > ?1 AND user_id IN (0, ?2) ORDER BY rev LIMIT ?3");
    if (s) {
        ES_TRY(s->bind_int(1, since).transform_error(as_media));
        ES_TRY(s->bind_int(2, user_id).transform_error(as_media));
        ES_TRY(s->bind_int(3, static_cast<std::int64_t>(api::kMaxArtChoices) + 1).transform_error(as_media));
    }
    api::ArtChoicePage page;
    page.rev = since;
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return db_fail(row.error());
        }
        if (!*row) {
            return page;
        }
        if (page.items.size() == api::kMaxArtChoices) {
            page.more = true;
            return page;
        }
        const auto kind = api::parse<api::MediaKind>(s->column_text(2));
        if (!kind) {
            return fail(MediaErrc::db_error, "art_choice.kind");
        }
        page.rev = s->column_int(0);
        page.items.push_back(api::ArtChoice{s->column_text(1), *kind, s->column_int(3) != 0,
                                            api::parse<api::ArtProvider>(s->column_text(4)),
                                            s->column_text(5), s->column_int(6) != 0});
    }
}

MediaResult<void> MediaStore::save_art_choices(Id user_id, const api::ArtChoiceReport& report) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto tx = db_->begin();
    if (!tx) {
        return db_fail(tx.error());
    }
    for (const api::ArtChoice& i : report.items) {
        const auto key = domain::split_game_key(i.target);  // nullopt = `sys:<id>`
        auto s = db_->prepare(
            "INSERT OR REPLACE INTO art_choice(user_id, target, kind, animated, provider, ref) "
            "SELECT ?1, ?2, ?3, ?4, ?5, ?6 WHERE ((?7 IS NULL AND EXISTS(SELECT 1 FROM systems "
            "WHERE 'sys:' || id = ?2)) OR EXISTS(SELECT 1 FROM game_ext_ids e "
            "JOIN games g ON g.id = e.game_id AND g.source = e.source WHERE e.source = ?7 AND e.ext_id = "
            "?8)) "
            "AND NOT EXISTS(SELECT 1 FROM art_choice WHERE user_id = ?1 AND target = ?2 AND kind = ?3 "
            "AND animated = ?4 AND provider IS ?5 AND ref = ?6)");
        if (s) {
            ES_TRY(s->bind_int(1, i.manual ? user_id : 0).transform_error(as_media));
            ES_TRY(s->bind_text(2, i.target).transform_error(as_media));
            ES_TRY(s->bind_text(3, api::to_string(i.kind)).transform_error(as_media));
            ES_TRY(s->bind_int(4, i.animated ? 1 : 0).transform_error(as_media));
            if (i.provider) {
                ES_TRY(s->bind_text(5, api::to_string(*i.provider)).transform_error(as_media));
            }
            ES_TRY(s->bind_text(6, i.ref).transform_error(as_media));
            if (key) {
                ES_TRY(s->bind_text(7, api::to_string(key->source)).transform_error(as_media));
                ES_TRY(s->bind_text(8, key->ext_id).transform_error(as_media));
            }
        }
        if (auto r = run(s); !r) {
            return db_fail(r.error());
        }
    }
    if (auto c = tx->commit(); !c) {
        return db_fail(c.error());
    }
    return {};
}

MediaResult<api::GameSeriesPage> MediaStore::series(Id user_id, std::int64_t since) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto s = db_->prepare(
        "SELECT rev, target, series, grps, released, user_id FROM game_series "
        "WHERE rev > ?1 AND user_id IN (0, ?2) AND NOT (user_id = 0 AND target >= 'steam:' AND target < "
        "'steam;') ORDER BY rev LIMIT ?3");
    if (s) {
        ES_TRY(s->bind_int(1, since).transform_error(as_media));
        ES_TRY(s->bind_int(2, user_id).transform_error(as_media));
        ES_TRY(s->bind_int(3, static_cast<std::int64_t>(api::kMaxSeriesPage) + 1).transform_error(as_media));
    }
    api::GameSeriesPage page;
    page.rev = since;
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return db_fail(row.error());
        }
        if (!*row) {
            return page;
        }
        if (page.items.size() == api::kMaxSeriesPage) {
            page.more = true;
            return page;
        }
        page.rev = s->column_int(0);
        page.items.push_back({s->column_text(1),
                              s->column_is_null(2) ? std::nullopt : detail::parse_genres(s->column_text(2)),
                              detail::parse_genres(s->column_text(3)).value_or(std::vector<std::string>{}),
                              s->column_int(4), s->column_int(5) != 0});
    }
}

MediaResult<MediaStore::SeriesAnswer> MediaStore::lookup_series(const api::SeriesLookup& ask,
                                                                domain::UnixMs now_ms) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto tx = db_->begin();
    if (!tx) {
        return db_fail(tx.error());
    }
    SeriesAnswer out;
    for (const api::SeriesLookup::Game& g : ask.games) {
        auto s = db_->prepare(
            "SELECT r.series, r.grps, r.released, t.game IS NOT NULL, q.game IS NOT NULL AND (q.retry_at IS "
            "NULL OR q.retry_at > ?2) FROM (SELECT ?1 AS game) a LEFT JOIN igdb_titles t ON t.game = a.game "
            "LEFT JOIN igdb_search q ON q.game = a.game LEFT JOIN game_series r ON r.target = a.game AND "
            "r.user_id = 0");
        if (s) {
            ES_TRY(s->bind_text(1, g.game).transform_error(as_media));
            ES_TRY(s->bind_int(2, now_ms).transform_error(as_media));
        }
        auto row = first_row(s);
        if (!row) {
            return db_fail(row.error());
        }
        if (!s->column_is_null(0)) {
            api::GameSeries e{g.game, detail::parse_genres(s->column_text(0)),
                              detail::parse_genres(s->column_text(1)).value_or(std::vector<std::string>{}),
                              s->column_int(2), false};
            if (e.series && (!e.series->empty() || !e.groups.empty() || e.order != 0)) {
                out.page.items.push_back(std::move(e));
            }
        }
        out.added = out.added || s->column_int(3) == 0;
        out.open = out.open || s->column_int(4) == 0;
        auto put = db_->prepare(
            "INSERT INTO igdb_titles(game, title, asked_at) VALUES(?1, ?2, ?3) ON CONFLICT(game) DO UPDATE "
            "SET asked_at = excluded.asked_at WHERE asked_at < excluded.asked_at - 86400000");
        if (put) {
            ES_TRY(put->bind_text(1, g.game).transform_error(as_media));
            ES_TRY(put->bind_text(2, g.title).transform_error(as_media));
            ES_TRY(put->bind_int(3, now_ms).transform_error(as_media));
        }
        if (auto r = run(put); !r) {
            return db_fail(r.error());
        }
    }
    if (out.added) {
        // Limit 20 000 tytułów: ustępują te, o które najdawniej pytano.
        if (auto r = db_->execute("DELETE FROM igdb_titles WHERE game IN (SELECT game FROM igdb_titles ORDER "
                                  "BY asked_at DESC, game LIMIT -1 OFFSET 20000)");
            !r) {
            return db_fail(r.error());
        }
    }
    if (auto c = tx->commit(); !c) {
        return db_fail(c.error());
    }
    return out;
}

MediaResult<void> MediaStore::save_series(Id user_id, const api::GameSeriesReport& report, bool server) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto tx = db_->begin();
    if (!tx) {
        return db_fail(tx.error());
    }
    // Serii, inaczej niż gier, nie ogranicza biblioteka. Liczone raz na paczkę: przekroczenie najwyżej o nią.
    std::map<Id, bool> room;
    for (const api::GameSeries& i : report.items) {
        const Id owner = i.manual ? user_id : 0;
        const bool is_series = i.target.starts_with(api::kSeriesTarget);
        const auto key = is_series ? std::nullopt : domain::split_game_key(i.target);
        if (!is_series && !key) {
            continue;
        }
        if (is_series && !room.contains(owner)) {
            auto n = db_->prepare(
                "SELECT count(*) FROM game_series WHERE user_id = ?1 AND target >= 'series:' AND target < "
                "'series;'");
            if (n) {
                ES_TRY(n->bind_int(1, owner).transform_error(as_media));
            }
            auto row = first_row(n);
            if (!row) {
                return db_fail(row.error());
            }
            room[owner] = *row && n->column_int(0) < kMaxStoredSeries;
            if (!room[owner] && owner == 0) {
                // Wspólne: najdawniejsze ustępują, żeby jedno konto nie zapełniło limitu na zawsze.
                if (auto r = db_->execute("DELETE FROM game_series WHERE rev IN (SELECT rev FROM game_series "
                                          "WHERE user_id = 0 AND target >= 'series:' AND target < 'series;' "
                                          "ORDER BY rev LIMIT 100)");
                    !r) {
                    return db_fail(r.error());
                }
                room[owner] = true;
            }
        }
        auto s = db_->prepare(
            "INSERT OR REPLACE INTO game_series(user_id, target, series, grps, released) "
            "SELECT ?1, ?2, ?3, ?4, ?5 WHERE (?8 OR EXISTS(SELECT 1 FROM game_series WHERE user_id = ?1 AND "
            "target = ?2 AND ?6 = '') OR EXISTS(SELECT 1 FROM game_ext_ids e "
            "JOIN games g ON g.id = e.game_id AND g.source = e.source WHERE e.source = ?6 AND e.ext_id = "
            "?7)) "
            "AND NOT EXISTS(SELECT 1 FROM game_series WHERE user_id = ?1 AND target = ?2 AND series IS ?3 "
            "AND grps = ?4 AND released = ?5)");
        if (s) {
            ES_TRY(s->bind_int(1, owner).transform_error(as_media));
            ES_TRY(s->bind_text(2, i.target).transform_error(as_media));
            if (i.series) {
                ES_TRY(s->bind_text(3, boost::json::serialize(boost::json::value_from(*i.series)))
                           .transform_error(as_media));
            }
            ES_TRY(s->bind_text(4, boost::json::serialize(boost::json::value_from(i.groups)))
                       .transform_error(as_media));
            ES_TRY(s->bind_int(5, i.order).transform_error(as_media));
            ES_TRY(s->bind_text(6, key ? api::to_string(key->source) : "").transform_error(as_media));
            ES_TRY(s->bind_text(7, key ? std::string_view(key->ext_id) : "").transform_error(as_media));
            ES_TRY(s->bind_int(8, (is_series ? room[owner] : server) ? 1 : 0).transform_error(as_media));
        }
        if (auto r = run(s); !r) {
            return db_fail(r.error());
        }
    }
    if (auto c = tx->commit(); !c) {
        return db_fail(c.error());
    }
    return {};
}

MediaResult<api::CollectionPage> MediaStore::collections(Id user_id, std::int64_t since) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto s = db_->prepare(
        "SELECT rev, name, game, member FROM user_collections WHERE rev > ?1 AND user_id = ?2 "
        "ORDER BY rev LIMIT ?3");
    if (s) {
        ES_TRY(s->bind_int(1, since).transform_error(as_media));
        ES_TRY(s->bind_int(2, user_id).transform_error(as_media));
        ES_TRY(
            s->bind_int(3, static_cast<std::int64_t>(api::kMaxCollectionPage) + 1).transform_error(as_media));
    }
    api::CollectionPage page;
    page.rev = since;
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return db_fail(row.error());
        }
        if (!*row) {
            return page;
        }
        if (page.items.size() == api::kMaxCollectionPage) {
            page.more = true;
            return page;
        }
        page.rev = s->column_int(0);
        page.items.push_back({s->column_text(1), s->column_text(2), s->column_int(3) != 0});
    }
}

MediaResult<void> MediaStore::save_collections(Id user_id, const api::CollectionReport& report) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto tx = db_->begin();
    if (!tx) {
        return db_fail(tx.error());
    }
    for (const api::CollectionEntry& i : report.items) {
        auto s = db_->prepare(
            "INSERT OR REPLACE INTO user_collections(user_id, name, game, member) SELECT ?1, ?2, ?3, ?4 "
            "WHERE NOT EXISTS(SELECT 1 FROM user_collections WHERE user_id = ?1 AND name = ?2 AND game = ?3 "
            "AND member = ?4) AND (EXISTS(SELECT 1 FROM user_collections WHERE user_id = ?1 AND name = ?2 "
            "AND "
            "game = ?3) OR (?4 = 1 AND (SELECT count(*) FROM user_collections WHERE user_id = ?1) < 100000)) "
            "AND (?4 = 0 OR EXISTS(SELECT 1 FROM user_collections WHERE user_id = ?1 AND name = ?2 AND "
            "member = 1) OR (SELECT count(DISTINCT name) FROM user_collections WHERE user_id = ?1 AND "
            "member = 1) < 500)");
        if (s) {
            ES_TRY(s->bind_int(1, user_id).transform_error(as_media));
            ES_TRY(s->bind_text(2, i.name).transform_error(as_media));
            ES_TRY(s->bind_text(3, i.game).transform_error(as_media));
            ES_TRY(s->bind_int(4, i.member ? 1 : 0).transform_error(as_media));
        }
        if (auto r = run(s); !r) {
            return db_fail(r.error());
        }
    }
    if (auto c = tx->commit(); !c) {
        return db_fail(c.error());
    }
    return {};
}

MediaResult<api::AccountSettings> MediaStore::settings(Id user_id) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto s = db_->prepare("SELECT key, value FROM user_settings WHERE user_id = ?1 ORDER BY key");
    if (s) {
        ES_TRY(s->bind_int(1, user_id).transform_error(as_media));
    }
    api::AccountSettings out;
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return db_fail(row.error());
        }
        if (!*row) {
            return out;
        }
        out.items.push_back({s->column_text(0), s->column_text(1)});
    }
}

MediaResult<bool> MediaStore::save_settings(Id user_id, const api::AccountSettings& changes) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto tx = db_->begin();
    if (!tx) {
        return db_fail(tx.error());
    }
    for (const api::AccountSetting& i : changes.items) {
        auto s = db_->prepare("INSERT OR REPLACE INTO user_settings(user_id, key, value) VALUES(?1, ?2, ?3)");
        if (s) {
            ES_TRY(s->bind_int(1, user_id).transform_error(as_media));
            ES_TRY(s->bind_text(2, i.key).transform_error(as_media));
            ES_TRY(s->bind_text(3, i.value).transform_error(as_media));
        }
        if (auto r = run(s); !r) {
            return db_fail(r.error());
        }
    }
    auto total = db_->prepare(
        "SELECT count(*) <= ?2 AND COALESCE(sum(length(CAST(value AS BLOB))), 0) <= ?3 FROM user_settings "
        "WHERE user_id = ?1");
    if (total) {
        ES_TRY(total->bind_int(1, user_id).transform_error(as_media));
        ES_TRY(total->bind_int(2, static_cast<std::int64_t>(api::kMaxAccountSettings))
                   .transform_error(as_media));
        ES_TRY(total->bind_int(3, static_cast<std::int64_t>(api::kMaxAccountSettingsBytes))
                   .transform_error(as_media));
    }
    auto row = first_row(total);
    if (!row) {
        return db_fail(row.error());
    }
    if (!*row || total->column_int(0) == 0) {
        return false;  // transakcja się wycofuje
    }
    if (auto c = tx->commit(); !c) {
        return db_fail(c.error());
    }
    return true;
}

MediaResult<std::optional<api::SecretVault>> MediaStore::secret_vault(Id user_id) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto s =
        db_->prepare("SELECT envelope FROM user_secret_vaults WHERE user_id = ?1 AND envelope IS NOT NULL");
    if (s) {
        ES_TRY(s->bind_int(1, user_id).transform_error(as_media));
    }
    auto row = first_row(s);
    if (!row) {
        return db_fail(row.error());
    }
    if (!*row) {
        return std::nullopt;
    }
    auto vault = api::parse_secret_vault(s->column_text(0));
    if (!vault) {
        return std::unexpected(MediaError{MediaErrc::db_error, "uszkodzona paczka kluczy"});
    }
    return std::move(*vault);
}

MediaResult<bool> MediaStore::save_secret_vault(Id user_id, const api::SecretVault& vault) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    // Jedno polecenie, więc dwa komputery nie zapiszą tej samej wersji.
    auto s = db_->prepare(
        "INSERT INTO user_secret_vaults(user_id, vault_id, revision, envelope) "
        "SELECT ?1, ?2, ?3, ?4 WHERE ?3 = 1 OR EXISTS(SELECT 1 FROM user_secret_vaults WHERE user_id = ?1) "
        "ON CONFLICT(user_id) DO UPDATE SET vault_id = excluded.vault_id, revision = excluded.revision, "
        "envelope = excluded.envelope WHERE envelope = excluded.envelope "
        "OR (envelope IS NOT NULL AND vault_id = excluded.vault_id AND revision + 1 = excluded.revision) "
        "OR (envelope IS NULL AND vault_id <> excluded.vault_id AND excluded.revision = 1) RETURNING 1");
    if (s) {
        ES_TRY(s->bind_int(1, user_id).transform_error(as_media));
        ES_TRY(s->bind_text(2, vault.vault_id).transform_error(as_media));
        ES_TRY(s->bind_int(3, vault.revision).transform_error(as_media));
        ES_TRY(s->bind_text(4, api::to_json(vault)).transform_error(as_media));
    }
    const auto row = first_row(s);
    if (!row) {
        return db_fail(row.error());
    }
    return *row;
}

MediaResult<bool> MediaStore::reset_secret_vault(Id user_id, const std::string& vault_id,
                                                 const std::optional<api::SecretVault>& next) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto tx = db_->begin();
    if (!tx) {
        return db_fail(tx.error());
    }
    {
        auto s = db_->prepare(
            "UPDATE user_secret_vaults SET envelope = NULL WHERE user_id = ?1 AND vault_id = ?2 RETURNING 1");
        if (s) {
            ES_TRY(s->bind_int(1, user_id).transform_error(as_media));
            ES_TRY(s->bind_text(2, vault_id).transform_error(as_media));
        }
        const auto row = first_row(s);
        if (!row) {
            return db_fail(row.error());
        }
        if (!*row) {
            return false;
        }
    }
    if (next) {
        if (auto saved = save_secret_vault(user_id, *next); !saved || !*saved) {
            return saved;
        }
    }
    if (auto c = tx->commit(); !c) {
        return db_fail(c.error());
    }
    return true;
}

MediaResult<std::optional<api::MediaSource>> MediaStore::default_source(Id game_id, api::MediaKind kind) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto s =
        db_->prepare("SELECT source FROM game_media WHERE game_id = ?1 AND kind = ?2 AND is_default = 1");
    if (!s) {
        return db_fail(s.error());
    }
    ES_TRY(s->bind_int(1, game_id).transform_error(as_media));
    ES_TRY(s->bind_text(2, api::to_string(kind)).transform_error(as_media));
    auto row = s->step();
    if (!row) {
        return db_fail(row.error());
    }
    if (!*row) {
        return std::optional<api::MediaSource>{};
    }
    return api::parse<api::MediaSource>(s->column_text(0));
}

MediaResult<std::vector<api::MediaRef>> MediaStore::game_media(Id game_id) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto s = db_->prepare(
        "SELECT gm.kind, m.id, m.sha256, m.mime, m.w, m.h, m.animated FROM game_media gm "
        "JOIN media m ON m.id = gm.media_id WHERE gm.game_id = ?1 "
        "ORDER BY gm.is_default DESC, gm.kind, m.id LIMIT ?2");
    if (s) {
        ES_TRY(s->bind_int(1, game_id).transform_error(as_media));
        ES_TRY(s->bind_int(2, static_cast<std::int64_t>(api::kMaxGameMedia)).transform_error(as_media));
    }
    struct Row {
        api::MediaRef ref;
        Id media_id;
    };
    std::vector<Row> rows;
    for (;;) {
        auto row = first_row(s);
        if (!row) {
            return db_fail(row.error());
        }
        if (!*row) {
            break;
        }
        const auto kind = api::parse<api::MediaKind>(s->column_text(0));
        if (!kind) {
            continue;
        }
        api::MediaRef ref;
        ref.kind = *kind;
        ref.sha256 = crypto::to_hex(digest_of(s->column_blob(2)));
        ref.mime = s->column_text(3);
        ref.w = static_cast<int>(s->column_int(4));
        ref.h = static_cast<int>(s->column_int(5));
        ref.animated = s->column_int(6) != 0;
        rows.push_back(Row{std::move(ref), s->column_int(1)});
    }
    std::vector<api::MediaRef> out;
    out.reserve(rows.size());
    for (Row& r : rows) {
        auto v = db_->prepare("SELECT variant FROM media_variants WHERE media_id = ?1 ORDER BY variant");
        if (v) {
            ES_TRY(v->bind_int(1, r.media_id).transform_error(as_media));
        }
        for (;;) {
            auto row = first_row(v);
            if (!row) {
                return db_fail(row.error());
            }
            if (!*row) {
                break;
            }
            if (const auto variant = api::parse<api::MediaVariant>(v->column_text(0))) {
                r.ref.variants.push_back(*variant);
            }
        }
        std::ranges::sort(r.ref.variants);
        out.push_back(std::move(r.ref));
    }
    return out;
}

MediaResult<std::optional<MediaFile>> MediaStore::find(const crypto::Sha256Digest& source_sha256,
                                                       api::MediaVariant variant) {
    const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
    auto s = db_->prepare(
        "SELECT m.mime, v.sha256, v.rel_path FROM media m JOIN media_variants v ON v.media_id = m.id "
        "WHERE m.sha256 = ?1 AND v.variant = ?2");
    if (s) {
        ES_TRY(s->bind_blob(1, bytes_of(source_sha256)).transform_error(as_media));
        ES_TRY(s->bind_text(2, api::to_string(variant)).transform_error(as_media));
    }
    auto row = first_row(s);
    if (!row) {
        return db_fail(row.error());
    }
    if (!*row) {
        return std::nullopt;
    }
    const crypto::Sha256Digest sha = digest_of(s->column_blob(1));
    const std::string mime = s->column_text(0);
    // Ścieżka zawsze odtwarzana z hasha: wartość `rel_path` z bazy nie wskazuje pliku.
    return MediaFile{mime, sha, dir_ / rel_path_of(sha, mime)};
}

MediaResult<std::optional<MediaFile>> MediaStore::gog_logo(std::string_view product_id) {
    auto s = db_->prepare(
        "SELECT m.mime, v.sha256 FROM media m JOIN media_variants v ON v.media_id = m.id WHERE m.id = "
        "coalesce("
        "(SELECT gm.media_id FROM game_ext_ids e JOIN game_media gm ON gm.game_id = e.game_id AND gm.kind = "
        "'logo' "
        "WHERE e.source = 'gog' AND e.ext_id = ?1 ORDER BY gm.is_default DESC LIMIT 1), "
        "(SELECT media_id FROM gog_media WHERE product_id = ?1 AND kind = 'logo')) "
        "ORDER BY v.variant = 'w512' DESC, v.variant = 'w256' DESC, v.variant = 'orig', v.variant LIMIT 1");
    if (s) {
        const auto as_media = [](DbError e) { return MediaError{MediaErrc::db_error, std::move(e.message)}; };
        ES_TRY(s->bind_text(1, product_id).transform_error(as_media));
    }
    auto row = first_row(s);
    if (!row) {
        return db_fail(row.error());
    }
    if (!*row) {
        return std::nullopt;
    }
    const crypto::Sha256Digest sha = digest_of(s->column_blob(1));
    const std::string mime = s->column_text(0);
    return MediaFile{mime, sha, dir_ / rel_path_of(sha, mime)};
}

MediaResult<std::string> MediaStore::read(const MediaFile& file) const {
    std::ifstream in(file.path, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
    if (size < 0 || static_cast<std::uintmax_t>(size) > kMaxVariantBytes) {
        return fail(MediaErrc::io_error, "brak pliku wariantu");
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    in.seekg(0);
    if (!in.read(bytes.data(), size)) {
        return fail(MediaErrc::io_error, "odczyt pliku wariantu");
    }
    if (crypto::sha256(bytes) != file.sha256) {
        return fail(MediaErrc::io_error, "plik wariantu zmieniony na dysku");
    }
    return bytes;
}

}  // namespace es::srv::infra
