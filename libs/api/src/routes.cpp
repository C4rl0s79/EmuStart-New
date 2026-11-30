#include "es/api/routes.hpp"

#include <cstddef>
#include <cstdlib>

namespace es::api {

namespace {

// Indeks w tabeli musi równać się wartości enumeratora: `route(id)` indeksuje tablicę bez wyszukiwania.
constexpr bool table_matches_ids() noexcept {
    for (std::size_t i = 0; i < kRouteCount; ++i) {
        if (static_cast<std::size_t>(kRoutes[i].id) != i) {
            return false;
        }
    }
    return true;
}
static_assert(table_matches_ids(), "kRoutes: kolejność wierszy różni się od RouteId");

}  // namespace

const RouteSpec& route(RouteId id) noexcept {
    const auto index = static_cast<std::size_t>(id);
    if (index >= kRouteCount) {
        std::abort();  // RouteId spoza enumu (rzutowanie liczby): błąd programisty, nie wejście z sieci
    }
    return kRoutes[index];
}

std::optional<RouteId> find_route(std::string_view operation_id) noexcept {
    for (const RouteSpec& spec : kRoutes) {
        if (spec.operation_id == operation_id) {
            return spec.id;
        }
    }
    return std::nullopt;
}

std::string_view to_string(HttpMethod method) noexcept {
    switch (method) {
        case HttpMethod::get:
            return "GET";
        case HttpMethod::post:
            return "POST";
        case HttpMethod::put:
            return "PUT";
        case HttpMethod::delete_:
            return "DELETE";
    }
    return {};
}

}  // namespace es::api
