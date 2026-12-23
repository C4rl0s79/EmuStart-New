#pragma once

// Sejf sekretów: serwer `<server_data>/secrets.bin` (ADR 0001, THREAT-MODEL R3-20, T-45, T-82), klient
// `<root>/data/keys.bin` (klucze API gracza, ADR 0020). Zawartość
// szyfrowana DPAPI w zakresie konta, na którym działa program: plik skopiowany na inny komputer albo czytany
// przez inne konto jest bezużyteczny. Zmieniony bajt → odrzucenie (DPAPI uwierzytelnia dane). Zapis atomowy:
// plik tymczasowy w tym samym katalogu, opróżnienie buforów, podmiana jedną operacją; przerwany zapis
// zostawia poprzedni plik. Wartości nie trafiają do logów ani komunikatów błędów; nie ma metody wypisującej
// wszystkie wartości.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::storage {

enum class SecretErrc {
    invalid_name,  // nazwa spoza [a-z0-9._:-]{1,128}
    corrupt,   // plik nie jest sejfem tej wersji albo DPAPI odrzuca dane (zmiana, inne konto, inny komputer)
    io_error,  // odczyt albo zapis pliku
    crypto_error,  // DPAPI odmówiło szyfrowania
};

struct SecretError {
    SecretErrc code = SecretErrc::io_error;
    std::string message;  // bez wartości sekretów
};

template <class T>
using SecretResult = std::expected<T, SecretError>;

// Wartość sekretu: zerowana w destruktorze i przy przeniesieniu.
class SecretValue {
public:
    SecretValue() = default;
    explicit SecretValue(std::string value) : value_(std::move(value)) {}
    SecretValue(const SecretValue& other) = default;
    SecretValue& operator=(const SecretValue& other);
    SecretValue(SecretValue&& other) noexcept;
    SecretValue& operator=(SecretValue&& other) noexcept;
    ~SecretValue();

    [[nodiscard]] std::string_view reveal() const noexcept { return value_; }
    [[nodiscard]] bool empty() const noexcept { return value_.empty(); }

private:
    void wipe() noexcept;
    std::string value_;
};

class SecretStore {
public:
    // Otwiera sejf; brak pliku = pusty sejf (plik powstaje przy pierwszym zapisie).
    [[nodiscard]] static SecretResult<SecretStore> open(std::filesystem::path file);

    [[nodiscard]] bool contains(std::string_view name) const;
    [[nodiscard]] std::optional<SecretValue> get(std::string_view name) const;
    [[nodiscard]] std::vector<std::string> names() const;  // tylko nazwy (panel: flaga „ustawiony”)

    // Zmiana w pamięci i od razu zapis atomowy całego sejfu.
    [[nodiscard]] SecretResult<void> set(std::string_view name, SecretValue value);
    [[nodiscard]] SecretResult<void> erase(std::string_view name);

    [[nodiscard]] static bool valid_name(std::string_view name) noexcept;

    // Test R3-20: wywoływane po zapisaniu pliku tymczasowego, przed podmianą. Wyjątek w nim symuluje
    // przerwanie zapisu (np. awarię zasilania) — poprzedni plik zostaje, plik tymczasowy jest usuwany.
    std::function<void()> before_replace_for_tests;

private:
    explicit SecretStore(std::filesystem::path file) : file_(std::move(file)) {}
    [[nodiscard]] SecretResult<void> save(
        const std::map<std::string, SecretValue, std::less<>>& entries) const;

    std::filesystem::path file_;
    std::map<std::string, SecretValue, std::less<>> entries_;
};

}  // namespace es::storage
