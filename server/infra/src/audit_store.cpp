#include "es/srv/infra/audit_store.hpp"

#include "store_util.hpp"

namespace es::srv::infra {

DbResult<void> AuditStore::record(const AuditEntry& e) {
    auto s = db_->prepare(
        "INSERT INTO audit_log(at, actor, user_id, device_id, action, detail) VALUES(?1, ?2, ?3, ?4, ?5, "
        "?6)");
    ES_TRY(s);
    ES_TRY(s->bind_int(1, e.at));
    ES_TRY(s->bind_text(2, e.actor));
    ES_TRY(e.user_id ? s->bind_int(3, *e.user_id) : s->bind_null(3));
    ES_TRY(e.device_id ? s->bind_int(4, *e.device_id) : s->bind_null(4));
    ES_TRY(s->bind_text(5, e.action));
    ES_TRY(e.detail.empty() ? s->bind_null(6) : s->bind_text(6, e.detail));
    return detail::run(s);
}

}  // namespace es::srv::infra
