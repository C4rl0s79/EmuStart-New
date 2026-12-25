#pragma once

// Wewnętrzne pomocniki repozytoriów `es_srv_infra` (nie są częścią API biblioteki).

#include "es/api/dto.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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

// `game_meta.genres_json`: nieczytelna wartość jest pomijana, a nie zgłaszana klientowi jako błąd.
inline std::optional<std::vector<std::string>> parse_genres(const std::string& text) {
    boost::system::error_code ec;
    const boost::json::value v = boost::json::parse(text, ec);
    const boost::json::array* arr = ec ? nullptr : v.if_array();
    if (arr == nullptr) {
        return std::nullopt;
    }
    std::vector<std::string> out;
    for (const boost::json::value& e : *arr) {
        if (!e.is_string()) {
            return std::nullopt;
        }
        out.emplace_back(e.get_string());
    }
    return out;
}

// Lista do pokazania u klienta (gatunki, regiony): najwyżej 16 różnych, niepustych nazw po 64 znaki.
inline std::vector<std::string> shown_list(const std::string& text) {
    std::vector<std::string> out;
    for (const std::string& raw : parse_genres(text).value_or(std::vector<std::string>{})) {
        std::string name = api::clean_text(raw, 64);
        if (!name.empty() && out.size() < 16 && std::ranges::find(out, name) == out.end()) {
            out.push_back(std::move(name));
        }
    }
    return out;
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
