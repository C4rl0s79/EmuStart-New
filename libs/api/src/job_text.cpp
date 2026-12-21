#include "es/api/job_text.hpp"

#include <array>
#include <utility>

namespace es::api {

std::string_view job_kind_text(ServerJobKind kind) noexcept {
    using K = ServerJobKind;
    switch (kind) {
        case K::gc:
            return "Sprzątanie magazynu";
        case K::gog_library_refresh:
            return "Odświeżanie listy gier GOG";
        case K::gog_check:
            return "Sprawdzanie buildów GOG";
        case K::gog_ingest:
            return "Pobieranie gry GOG";
        case K::gog_adopt:
            return "Przejęcie archiwum GogGui";
        case K::gog_verify:
            return "Sprawdzanie magazynu GOG";
        case K::rom_index:
            return "Indeksowanie ROM-ów";
        case K::dat_load:
            return "Wczytywanie bazy DAT";
        case K::emu_check:
            return "Sprawdzanie emulatorów";
        case K::emu_ingest:
            return "Pobieranie emulatora";
        case K::launchbox_sync:
            return "Aktualizacja bazy LaunchBox";
        case K::media_fetch:
            return "Pobieranie grafik";
        case K::description_resolve:
            return "Pobieranie opisów gier";
        case K::client_release_check:
            return "Sprawdzanie wersji klienta";
    }
    return to_string(kind);
}

std::string_view job_phase_text(std::string_view phase) noexcept {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 18> kPhases{{
        {"scan", "katalogi"},
        {"content", "treść chunków"},
        {"freeze", "przygotowanie listy"},
        {"delete", "usuwanie"},
        {"owned", "lista gier"},
        {"meta", "dane gier"},
        {"start", "przygotowanie"},
        {"v1", "stary format"},
        {"chunks", "dane"},
        {"finish", "publikacja"},
        {"extras", "dodatki"},
        {"checking", "sprawdzanie"},
        {"moving", "przenoszenie"},
        {"cleaning", "sprzątanie"},
        {"indexing", "kolejka gier"},
        {"media", "grafiki"},
        {"plan", "buildy i plan pobierania"},
        {"hash", "sumy kontrolne"},
    }};
    for (const auto& [key, text] : kPhases) {
        if (key == phase) {
            return text;
        }
    }
    return phase;
}

}  // namespace es::api
