#pragma once

// Logo platform (7-0): pliki SVG z jednej ustalonej wersji publicznego zestawu, pobierane przez klienta do
// lokalnej kopii grafik. Nie leżą w repozytorium: LICENSE zestawu mówi CC0, a README CC BY-NC-SA. SHA-256
// każdego pliku jest w programie, więc Qt rysuje tylko znaną treść.

#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace es::cli::app {

struct SystemLogo {
    std::string_view key;     // klucz pozycji biblioteki: `sys:<id>` albo `src:<źródło>`
    std::string_view file;    // nazwa w zestawie bez `.svg`; bez własnego logo: platforma nadrzędna
    std::string_view sha256;  // też nazwa pliku w lokalnej kopii
};

inline constexpr std::string_view kSystemLogoHost = "raw.githubusercontent.com";

[[nodiscard]] std::span<const SystemLogo> system_logos();
// nullptr = platforma bez logo (widać nazwę).
[[nodiscard]] const SystemLogo* find_system_logo(std::string_view key);

// Treść spod adresu; nullopt = brak odpowiedzi 200.
using LogoGet = std::function<std::optional<std::string>(const std::string& url)>;
// Plik w `dir` jest gotowy (był albo właśnie pobrany i zgodny z SHA-256).
[[nodiscard]] bool fetch_system_logo(const SystemLogo& logo, const std::filesystem::path& dir,
                                     const LogoGet& get);

}  // namespace es::cli::app
