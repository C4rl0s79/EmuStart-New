// es-elevate: sesja podniesienia na czas instalacji gry GOG (5c-23, ADR 0010). Uruchamia go klient z UAC.
#include "es/cli/app/gog_elevated.hpp"

int wmain(int argc, wchar_t** argv) {
    return es::cli::app::elevated_main(argc, argv);
}
