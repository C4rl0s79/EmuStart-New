#pragma once

// Instalatory zależności GOG (`gogr:<id>`) uruchamiane z UAC (ADR 0010): czysta logika bez Windows API.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace es::cli::app {

// Ciche argumenty instalatora z tablicy klienta (nie z pakietu); nullopt = redist nieznany, nie uruchamiany.
[[nodiscard]] std::optional<std::wstring> redist_arguments(std::string_view id);

// Instalator w katalogu zależności: dokładnie jeden plik `.exe` albo `.msi` (bez zagłębiania w dowiązania).
// nullopt = brak albo więcej niż jeden.
[[nodiscard]] std::optional<std::filesystem::path> redist_installer(const std::filesystem::path& dir);

// Kod wyjścia oznaczający sukces: 0, 3010 (wymagany restart), 1638 (nowsza wersja już zainstalowana).
[[nodiscard]] bool redist_exit_ok(std::uint32_t code);

// Podmiot podpisu Authenticode z wbudowanej allowlisty wydawców (dokładna nazwa).
[[nodiscard]] bool trusted_signer(std::string_view subject);

// SHA-256 (hex, małe litery) z wbudowanej tablicy znanych instalatorów dla `id`.
[[nodiscard]] bool known_sha256(std::string_view id, std::string_view sha256_hex);

// Wynik sprawdzenia i uruchomienia instalatora.
struct RedistOutcome {
    enum class Kind { done, declined, rejected, failed };
    Kind kind = Kind::failed;
    std::uint32_t exit_code = 0;
    std::string note;  // podpisujący, SHA-256, powód odrzucenia
};
using RunRedist = std::function<RedistOutcome(const std::filesystem::path& exe, const std::wstring& arguments,
                                              std::string_view id)>;

}  // namespace es::cli::app
