#pragma once

// Dziennik operacji panelu lokalnego (`audit_log`, admin-local.yaml „Rozszerzenia”): kto (`local:<SID>`), co
// i na czym. Nigdy wartości sekretów ani haseł.

#include "es/srv/domain/account.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <optional>
#include <string_view>

namespace es::srv::infra {

struct AuditEntry {
    domain::UnixMs at = 0;
    std::string_view actor;
    std::string_view action;  // np. "user.create", "secret.put"
    std::optional<domain::Id> user_id;
    std::optional<domain::Id> device_id;
    std::string_view detail;  // krótki opis bez danych wrażliwych
};

class AuditStore {
public:
    explicit AuditStore(Database& db) noexcept : db_(&db) {}
    [[nodiscard]] DbResult<void> record(const AuditEntry& e);

private:
    Database* db_;
};

}  // namespace es::srv::infra
