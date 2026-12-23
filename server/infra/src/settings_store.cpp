#include "es/srv/infra/settings_store.hpp"

#include "store_util.hpp"

#include <charconv>
#include <string>

namespace es::srv::infra {

DbResult<api::Settings> SettingsStore::values() {
    api::Settings out;
    for (const api::SettingSpec& spec : api::kSettings) {
        out.emplace(std::string(spec.key), spec.def);
    }
    auto s = db_->prepare("SELECT key, value FROM settings");
    ES_TRY(s);
    for (;;) {
        auto row = detail::first_row(s);
        ES_TRY(row);
        if (!*row) {
            return out;
        }
        const std::string key = s->column_text(0);
        const api::SettingSpec* spec = api::setting_spec(key);
        if (spec == nullptr || s->column_is_null(1)) {
            continue;  // inne klucze tabeli (np. `server.id`) nie są ustawieniami panelu
        }
        const std::string text = s->column_text(1);
        int v = 0;
        const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), v);  // NOLINT
        if (ec == std::errc{} && ptr == text.data() + text.size() && v >= spec->min &&
            v <= spec->max) {  // NOLINT
            out[key] = v;      // wartość spoza zakresu (ręczna edycja bazy) → domyślna
        }
    }
}

DbResult<void> SettingsStore::set(std::string_view key, std::optional<int> value) {
    const api::SettingSpec* spec = api::setting_spec(key);
    if (spec == nullptr || (value && (*value < spec->min || *value > spec->max))) {
        return std::unexpected(DbError{DbErrc::misuse, 0, "ustawienie spoza listy albo zakresu"});
    }
    return set_text(key, value ? std::optional(std::to_string(*value)) : std::nullopt);
}

DbResult<std::optional<std::string>> SettingsStore::text(std::string_view key) {
    auto s = db_->prepare("SELECT value FROM settings WHERE key = ?1");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, key));
    auto row = detail::first_row(s);
    ES_TRY(row);
    return *row ? std::optional(s->column_text(0)) : std::nullopt;
}

DbResult<void> SettingsStore::set_text(std::string_view key, const std::optional<std::string>& value) {
    if (!value) {
        auto del = db_->prepare("DELETE FROM settings WHERE key = ?1");
        ES_TRY(del);
        ES_TRY(del->bind_text(1, key));
        return detail::run(del);
    }
    auto s = db_->prepare(
        "INSERT INTO settings(key, value) VALUES(?1, ?2) ON CONFLICT(key) DO UPDATE SET value = "
        "excluded.value");
    ES_TRY(s);
    ES_TRY(s->bind_text(1, key));
    ES_TRY(s->bind_text(2, *value));
    return detail::run(s);
}

}  // namespace es::srv::infra
