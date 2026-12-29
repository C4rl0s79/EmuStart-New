#pragma once

// Zapis jednego wiersza do bazy klienta; parametry wiązane po kolei.

#include "es/db/sqlite.hpp"

#include <cstdint>
#include <string_view>
#include <utility>

namespace es::cli::app::detail {

struct Bind {
    db::Statement* s;
    int at = 0;
    db::DbResult<void> r{};
    Bind& text(std::string_view v) {
        ++at;
        r = r ? s->bind_text(at, v) : std::move(r);
        return *this;
    }
    Bind& num(std::int64_t v) {
        ++at;
        r = r ? s->bind_int(at, v) : std::move(r);
        return *this;
    }
};

template <class Fill>
db::DbResult<void> write_row(db::Database& db, db::Sql sql, Fill&& fill) {
    auto s = db.prepare(sql);
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    Bind b{&*s};
    fill(b);
    if (!b.r) {
        return std::move(b.r);
    }
    if (auto r = s->step(); !r) {
        return std::unexpected(std::move(r.error()));
    }
    return {};
}

// Serwer zaczął numerację od nowa (`LibraryCache::clear`): pierwsza strona strumienia zastępuje to, co
// lokalnie. Znacznik znika razem z transakcją wołającego. Sam brak numeru nic nie znaczy: tak wygląda też
// odtworzona baza.
inline db::DbResult<bool> take_full(db::Database& db, std::string_view stream) {
    auto s = db.prepare("DELETE FROM meta WHERE key = ?1 || '_full' RETURNING 1");
    if (!s) {
        return std::unexpected(std::move(s.error()));
    }
    if (auto b = s->bind_text(1, stream); !b) {
        return std::unexpected(std::move(b.error()));
    }
    return s->step();
}

}  // namespace es::cli::app::detail
