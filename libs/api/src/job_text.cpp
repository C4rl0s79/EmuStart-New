#include "es/api/job_text.hpp"

#include <array>
#include <utility>

namespace es::api {

std::string_view job_kind_text(ServerJobKind kind) noexcept {
    using K = ServerJobKind;
    switch (kind) {
        case K::gc:
            return "Usuwanie nieużywanych plików";
        case K::gog_library_refresh:
            return "Odświeżanie listy gier GOG";
        case K::gog_check:
            return "Szukanie nowych wersji gier GOG";
        case K::gog_ingest:
            return "Pobieranie gry GOG";
        case K::gog_verify:
            return "Sprawdzanie pobranych plików GOG";
        case K::rom_index:
            return "Szukanie gier w folderach";
        case K::dat_load:
            return "Nazwy gier z automatów";
        case K::emu_check:
            return "Sprawdzanie emulatorów";
        case K::emu_ingest:
            return "Przygotowanie emulatorów";
        case K::launchbox_sync:
            return "Aktualizacja bazy LaunchBox";
        case K::media_fetch:
            return "Pobieranie grafik";
        case K::description_resolve:
            return "Dane gier z IGDB";
        case K::client_release_check:
            return "Sprawdzanie nowych wersji programu";
    }
    return to_string(kind);
}

std::string_view job_phase_text(std::string_view phase) noexcept {
    static constexpr std::array<std::pair<std::string_view, std::string_view>, 19> kPhases{{
        {"check", "szukam nowej wersji"},
        {"scan", "katalogi"},
        {"content", "zawartość plików"},
        {"checksums", "sumy kontrolne"},
        {"freeze", "przygotowanie listy"},
        {"delete", "usuwanie"},
        {"owned", "lista gier"},
        {"meta", "dane gier"},
        {"start", "przygotowanie"},
        {"v1", "stary format"},
        {"chunks", "dane"},
        {"finish", "publikacja"},
        {"extras", "dodatki"},
        {"indexing", "kolejka gier"},
        {"media", "grafiki"},
        {"plan", "wersje gier i plan pobierania"},
        {"download", "pobieranie"},
        {"unpack", "rozpakowywanie i dopasowanie"},
        {"save", "zapisywanie"},
    }};
    for (const auto& [key, text] : kPhases) {
        if (key == phase) {
            return text;
        }
    }
    return phase;
}

}  // namespace es::api
