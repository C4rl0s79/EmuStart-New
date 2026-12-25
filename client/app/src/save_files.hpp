#pragma once
// Pliki zapisów wspólne dla emulatorów (6c-4) i gier GOG (6c-5).

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace es::cli::app::detail {

// `*` = dowolny ciąg znaków, `?` = jeden znak; bez wielkości liter ASCII.
[[nodiscard]] bool matches(std::string_view name, std::string_view pattern);
[[nodiscard]] bool linked(const std::filesystem::path& path);
// Rozmiar i czas zmiany pliku albo wszystkich plików folderu.
[[nodiscard]] std::expected<std::string, std::string> print_of(const std::filesystem::path& unit);
// Kopia obok i podmiana nazwą: pod `to` nigdy nie ma połowy zapisu.
[[nodiscard]] std::expected<void, std::string> copy_unit(const std::filesystem::path& from,
                                                         const std::filesystem::path& to);
[[nodiscard]] std::expected<void, std::string> remove_unit(const std::filesystem::path& unit);

}  // namespace es::cli::app::detail
