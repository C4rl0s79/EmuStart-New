#pragma once

// Ustawienia serwera (C-17) w tabeli `settings`: tylko klucze z `api::kSettings`, wartości w zakresie. Brak
// wiersza = wartość domyślna. Ustawienia bezpieczeństwa (nasłuchy, strefa publiczna, TLS) są wyłącznie w
// pliku konfiguracyjnym (T-62), nie tutaj.

#include "es/api/dto.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace es::srv::infra {

class SettingsStore {
public:
    explicit SettingsStore(Database& db) noexcept : db_(&db) {}

    // Wszystkie klucze z `api::kSettings`, z wartością zapisaną albo domyślną.
    [[nodiscard]] DbResult<api::Settings> values();
    // `nullopt` = powrót do domyślnej. Klucz spoza listy albo wartość poza zakresem → `misuse`.
    [[nodiscard]] DbResult<void> set(std::string_view key, std::optional<int> value);

    // Wartość tekstowa spoza `api::kSettings` (np. folder); klucz jest stałą w kodzie, nie danymi żądania.
    [[nodiscard]] DbResult<std::optional<std::string>> text(std::string_view key);
    [[nodiscard]] DbResult<void> set_text(std::string_view key, const std::optional<std::string>& value);

private:
    Database* db_;
};

}  // namespace es::srv::infra
