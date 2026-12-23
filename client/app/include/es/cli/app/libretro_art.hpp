#pragma once

// Okładki ze zbioru Libretro Thumbnails na GitHubie (7-9): bez klucza, jedna lista plików na platformę.

#include "es/cli/app/art_provider.hpp"

#include <filesystem>
#include <string>
#include <string_view>

namespace es::cli::app {

// Repozytorium platformy („snes” → „Nintendo_-_Super_…”); puste = zbiór jej nie ma.
[[nodiscard]] std::string_view libretro_repo(std::string_view system);

// `lists`: katalog zapamiętanych list plików (ważne 30 dni).
[[nodiscard]] ArtProviderClient libretro_art(const ArtSend& send, std::filesystem::path lists);

// Adres pliku dla `ref` z tego dostawcy; pusty = to nie okładka ze zbioru.
[[nodiscard]] std::string libretro_url(std::string_view ref);

}  // namespace es::cli::app
