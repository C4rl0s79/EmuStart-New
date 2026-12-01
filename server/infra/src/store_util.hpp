#pragma once

// Wewnętrzne pomocniki repozytoriów `es_srv_infra` (nie są częścią API biblioteki).

#include "es/srv/infra/sqlite.hpp"

#include <cstdint>
#include <optional>
#include <utility>

namespace es::srv::infra::detail {

inline std::optional<std::int64_t> opt_int(const Statement& s, int col) {
    return s.column_is_null(col) ? std::nullopt : std::optional<std::int64_t>(s.column_int(col));
}

// Wykonuje przygotowane zapytanie do końca (INSERT/UPDATE/DELETE).
inline DbResult<void> run(DbResult<Statement>& stmt) {
    if (!stmt) {
        return std::unexpected(stmt.error());
    }
    for (;;) {
        auto row = stmt->step();
        if (!row) {
            return std::unexpected(std::move(row.error()));
        }
        if (!*row) {
            return {};
        }
    }
}

// Pierwszy wiersz (true) albo brak (false).
inline DbResult<bool> first_row(DbResult<Statement>& stmt) {
    if (!stmt) {
        return std::unexpected(stmt.error());
    }
    return stmt->step();
}

}  // namespace es::srv::infra::detail

// NOLINTBEGIN(cppcoreguidelines-macro-usage)
#define ES_TRY(expr)                                  \
    do {                                              \
        if (auto&& es_try_r = (expr); !es_try_r) {    \
            return std::unexpected(es_try_r.error()); \
        }                                             \
    } while (false)
// NOLINTEND(cppcoreguidelines-macro-usage)
