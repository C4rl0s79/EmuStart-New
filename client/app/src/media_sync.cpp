#include "es/cli/app/media_sync.hpp"

#include "es/api/dto.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <fstream>
#include <span>
#include <system_error>
#include <utility>
#include <vector>

namespace es::cli::app {

namespace {

namespace http = boost::beast::http;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

std::unexpected<ClientError> from_db(const db::DbError& e) {
    return fail(ClientErrc::storage, "grafiki: baza klienta: " + e.message);
}

// Plan zawiera tylko to, czego urządzenie nie zgłosiło; runda bez postępu albo tyle rund = koniec.
constexpr int kMaxRounds = 1000;

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string report_owner(const Session& session) {
    const auto& id = session.identity();
    return id.server_id + ":" + std::to_string(id.device_id) + ":";
}

}  // namespace

bool write_atomic(const std::filesystem::path& file, std::string_view body) {
    static std::atomic<unsigned> serial{0};
    auto tmp = file;
    tmp += "." + std::to_string(++serial) + ".tmp";  // ten sam plik bywa zapisywany z dwóch wątków
    std::error_code ec;
    bool ok = false;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
        ok = static_cast<bool>(out.flush());
    }
    if (ok) {
        std::filesystem::rename(tmp, file, ec);
        ok = !ec;
    }
    if (!ok) {
        std::filesystem::remove(tmp, ec);  // pełny dysk: niedokończony plik nie zostaje
    }
    return ok;
}

ClientResult<std::vector<api::MediaPlanItem>> MediaSync::plan() {
    static_assert(api::kMaxMediaPlanItems == 5000, "limit w adresie planu");
    auto res =
        session_->send(net::Request{http::verb::get, "/api/v1/me/media-plan?limit=5000", {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return fail(ClientErrc::protocol,
                    "grafiki: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    auto page = api::parse_media_plan_page(res->body());
    if (!page) {
        return fail(ClientErrc::protocol, "grafiki: plan spoza kontraktu");
    }
    return std::move(page->items);
}

ClientResult<void> MediaSync::forget() {
    auto res =
        session_->send(net::Request{http::verb::delete_, "/api/v1/devices/me/media", {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 204) {
        return fail(ClientErrc::protocol,
                    "grafiki: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    return {};
}

ClientResult<void> MediaSync::remember_report() {
    auto save = db_->prepare(
        "INSERT OR REPLACE INTO meta(key,value) SELECT 'media_report', ?1 || count(*) "
        "FROM images WHERE source='server' AND reported=1 AND length(sha256)=32");
    if (!save || !save->bind_text(1, report_owner(*session_)) || !save->step()) {
        return fail(ClientErrc::storage, "grafiki: zapis stanu raportu urządzenia");
    }
    return {};
}

ClientResult<void> MediaSync::reconcile() {
    const auto report = db_->query_text("SELECT value FROM meta WHERE key='media_report'");
    if (!report) {
        return from_db(report.error());
    }
    std::vector<std::string> files;
    {
        auto list = db_->prepare("SELECT lower(hex(sha256)), reported FROM images WHERE source='server'");
        if (!list) {
            return from_db(list.error());
        }
        for (;;) {
            const auto row = list->step();
            if (!row) {
                return from_db(row.error());
            }
            if (!*row) {
                break;
            }
            // Niezgłoszone pominięte: serwer sam zaproponuje je w planie.
            auto sha = list->column_text(0);
            if (sha.size() == 64 && list->column_int(1) == 1) {
                files.push_back(std::move(sha));
            }
        }
    }
    // Sprawdzenie katalogu po zamknięciu kursora. Usunięty folder wraca pusty, a niedostępny wolumen nie
    // oznacza utraty plików.
    std::error_code made;
    std::filesystem::create_directory(dir_, made);
    bool repair = *report != report_owner(*session_) + std::to_string(files.size());
    for (const auto& sha : files) {
        std::error_code ec;
        const auto status = std::filesystem::status(dir_ / sha, ec);
        if (std::filesystem::is_regular_file(status)) {
            continue;
        }
        if (status.type() != std::filesystem::file_type::not_found ||
            !std::filesystem::is_directory(dir_, ec)) {
            return fail(ClientErrc::storage, "grafiki: brak dostępu do pliku lub katalogu");
        }
        repair = true;
        break;
    }
    if (!repair) {
        return {};
    }
    return forget();
}

ClientResult<MediaSync::Batch> MediaSync::fetch(std::span<const api::MediaPlanItem> items) {
    std::error_code ec;
    std::filesystem::create_directories(dir_, ec);
    if (ec) {
        return fail(ClientErrc::storage, "grafiki: nie da się utworzyć katalogu");
    }
    Batch batch;
    api::DeviceMediaReport report;
    for (const api::MediaPlanItem& item : items) {
        const auto file = dir_ / item.sha256;  // 64 znaki hex sprawdzone w parse_media_plan_page
        const bool present = std::filesystem::exists(file, ec);
        if (ec || (present && !std::filesystem::is_regular_file(file, ec)) ||
            (!present && !std::filesystem::is_directory(dir_, ec))) {
            return fail(ClientErrc::storage, "grafiki: brak dostępu do pliku lub katalogu");
        }
        if (!present) {
            auto img = session_->send(net::Request{http::verb::get,
                                                   "/api/v1/media/" + item.sha256 +
                                                       "?v=" + std::string(api::to_string(item.variant)),
                                                   {},
                                                   std::nullopt},
                                      Session::Busy::yield);
            if (!img) {
                return std::unexpected(std::move(img.error()));
            }
            if (img->result() == http::status::too_many_requests) {
                batch.limited = true;
                break;
            }
            ++batch.done;
            const std::string etag(img->base()[http::field::etag]);
            const bool ok =
                img->result_int() == 200 && etag == "\"" + crypto::to_hex(crypto::sha256(img->body())) + "\"";
            if (!ok) {
                continue;  // brak wariantu albo uszkodzone bajty: pominięte, plan zaproponuje ponownie
            }
            if (!write_atomic(file, img->body())) {
                return fail(ClientErrc::storage, "grafiki: zapis pliku nie powiódł się");
            }
            ++batch.downloaded;
        } else {
            ++batch.done;
        }
        const auto sha = crypto::sha256_from_hex(item.sha256);
        auto s = db_->prepare(
            "INSERT INTO images(game_id, kind, sha256, variant, rel_path, source, reported, fetched_at) "
            "VALUES(?1, ?2, ?3, ?4, ?5, 'server', 0, ?6) ON CONFLICT(game_id, kind) DO UPDATE SET "
            "sha256 = excluded.sha256, variant = excluded.variant, rel_path = excluded.rel_path, "
            "source = excluded.source, reported = 0, fetched_at = excluded.fetched_at "
            "WHERE images.sha256 IS NOT excluded.sha256 OR images.variant IS NOT excluded.variant "
            "OR images.rel_path IS NOT excluded.rel_path");
        if (!s || !sha || !s->bind_text(1, item.game_id) || !s->bind_text(2, api::to_string(item.kind)) ||
            !s->bind_blob(3, std::as_bytes(std::span(*sha))) ||
            !s->bind_text(4, api::to_string(item.variant)) || !s->bind_text(5, "images/" + item.sha256) ||
            !s->bind_int(6, now_ms())) {
            return fail(ClientErrc::storage, "grafiki: zapis wiersza");
        }
        if (auto r = s->step(); !r) {
            return from_db(r.error());
        }
        if (db_->changes() != 0) {
            ++batch.changed;
        }
        report.items.push_back({item.game_id, item.kind, item.sha256, api::MediaFetchSource::server});
    }
    batch.reported = report.items.size();
    for (std::size_t at = 0; at < report.items.size(); at += api::kMaxDeviceMediaItems) {
        api::DeviceMediaReport part;
        const auto end = std::min(report.items.size(), at + api::kMaxDeviceMediaItems);
        part.items.assign(report.items.begin() + static_cast<std::ptrdiff_t>(at),
                          report.items.begin() + static_cast<std::ptrdiff_t>(end));
        auto put = session_->send(
            net::Request{http::verb::put, "/api/v1/devices/me/media", api::to_json(part), std::nullopt},
            Session::Busy::yield);
        if (!put) {
            return std::unexpected(std::move(put.error()));
        }
        if (put->result() == http::status::too_many_requests) {
            // Ta sama porcja po przerwie: pliki już są, więc idzie sam raport.
            batch.limited = true;
            batch.done = batch.reported = 0;
            return batch;
        }
        if (put->result_int() != 204) {
            return fail(ClientErrc::protocol,
                        "grafiki: raport odrzucony (" + std::to_string(put->result_int()) + ")");
        }
        auto tx = db_->begin();
        if (!tx) {
            return from_db(tx.error());
        }
        for (const auto& item : part.items) {
            auto mark = db_->prepare(
                "UPDATE images SET reported = 1 WHERE game_id = ?1 AND kind = ?2 "
                "AND lower(hex(sha256)) = ?3 AND reported = 0");
            if (!mark || !mark->bind_text(1, item.game_id) ||
                !mark->bind_text(2, api::to_string(item.kind)) || !mark->bind_text(3, item.sha256) ||
                !mark->step()) {
                return fail(ClientErrc::storage, "grafiki: zapis potwierdzenia");
            }
        }
        if (auto c = tx->commit(); !c) {
            return from_db(c.error());
        }
    }
    // Także gdy część grafik jest niedostępna: bez tego każdy start zgłaszałby wszystko od nowa.
    if (auto saved = remember_report(); !saved) {
        return std::unexpected(std::move(saved.error()));
    }
    return batch;
}

ClientResult<std::size_t> MediaSync::sync(const Progress& progress) {
    std::size_t fetched = 0;
    std::size_t done = 0;
    for (int round = 0; round < kMaxRounds; ++round) {
        auto items = plan();
        if (!items) {
            return std::unexpected(std::move(items.error()));
        }
        if (items->empty()) {
            break;
        }
        const std::size_t total = done + items->size();
        auto batch = fetch(*items);
        if (!batch) {
            return std::unexpected(std::move(batch.error()));
        }
        if (batch->limited) {
            return fail(ClientErrc::rate_limited, "grafiki: serwer ogranicza liczbę zapytań");
        }
        fetched += batch->downloaded;
        done += items->size();
        if (progress) {
            progress(done, total);
        }
        if (batch->reported == 0) {
            break;  // nic nowego w tej rundzie: pozostałe pozycje są niedostępne
        }
    }
    return fetched;
}

ClientResult<std::map<std::string, std::string>> MediaSync::images(db::Database& db,
                                                                   const std::filesystem::path& dir,
                                                                   std::string_view kind) {
    auto s = db.prepare("SELECT game_id, sha256 FROM images WHERE kind = ?1 AND length(sha256) = 32");
    if (!s) {
        return from_db(s.error());
    }
    if (auto b = s->bind_text(1, kind); !b) {
        return from_db(b.error());
    }
    std::map<std::string, std::string> out;
    for (;;) {
        auto row = s->step();
        if (!row) {
            return from_db(row.error());
        }
        if (!*row) {
            break;
        }
        const auto blob = s->column_blob(1);
        crypto::Sha256Digest d{};
        std::memcpy(d.data(), blob.data(), d.size());
        const std::string hex = crypto::to_hex(d);
        out.emplace(s->column_text(0), hex);
    }
    std::erase_if(out, [&](const auto& entry) {
        std::error_code ec;
        return !std::filesystem::is_regular_file(dir / entry.second, ec);
    });
    return out;
}

}  // namespace es::cli::app
