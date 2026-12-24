#pragma once

// `GET /library` (openapi `getLibrary`, events.md §4.2–4.3): migawka stronicowana po `id` z `rev` z chwili
// pierwszej strony i delty z `change_log` po `rev`. Koszt strony O(limit).

#include "es/api/dto.hpp"
#include "es/srv/infra/library_store.hpp"

#include <expected>

namespace es::srv::app {

class LibraryService {
public:
    explicit LibraryService(infra::LibraryStore& store) noexcept : store_(&store) {}

    // Błąd: `validation_failed` dla kursora, którego serwer nie wydał; `internal` dla błędu bazy.
    [[nodiscard]] std::expected<api::LibraryPage, api::ApiError> page(const api::LibraryQuery& query);
    [[nodiscard]] std::expected<api::ReleasePage, api::ApiError> releases(std::int64_t since);

private:
    infra::LibraryStore* store_;
};

}  // namespace es::srv::app
