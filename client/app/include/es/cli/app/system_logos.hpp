#pragma once

// Logo platform (7-0): kolorowe SVG z zestawu Carbon, a czego w nim nie ma, jednobarwne z Canvas; oba w
// ustalonej wersji, pobierane przez klienta do lokalnej kopii grafik. Nie leżą w repozytorium: licencje
// zestawów zabraniają użytku komercyjnego. SHA-256 każdego pliku jest w programie, więc Qt rysuje tylko znaną
// treść.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace es::cli::app {

enum class LogoSet : std::uint8_t { carbon, canvas, simple };

struct SystemLogo {
    std::string_view key;     // klucz pozycji biblioteki: `sys:<id>` albo `src:<źródło>`
    std::string_view file;    // nazwa w zestawie bez `.svg`; bez własnego logo: platforma nadrzędna
    std::string_view sha256;  // też nazwa pliku w lokalnej kopii
    LogoSet set;
    // „” = bez zmian, „RRGGBB” = cały rysunek w tym kolorze, „light” = czarne i szare części rozjaśnione
    // (zestaw Carbon powstał na jasne tło).
    std::string_view tint;
};

inline constexpr std::string_view kSystemLogoHost = "raw.githubusercontent.com";

[[nodiscard]] std::span<const SystemLogo> system_logos();
// nullptr = platforma bez logo (widać nazwę).
[[nodiscard]] const SystemLogo* find_system_logo(std::string_view key);

// Treść spod adresu; nullopt = brak odpowiedzi 200.
using LogoGet = std::function<std::optional<std::string>(const std::string& url)>;
// Plik w `dir` jest gotowy (był albo właśnie pobrany i zgodny z SHA-256).
// Własne logo gracza: `<dir>/<id>.svg|png` („sys:snes” → `snes.png`, „src:gog” → `gog.png`).
[[nodiscard]] std::optional<std::filesystem::path> own_logo(std::string_view key,
                                                            const std::filesystem::path& dir);

[[nodiscard]] bool fetch_system_logo(const SystemLogo& logo, const std::filesystem::path& dir,
                                     const LogoGet& get);

}  // namespace es::cli::app
