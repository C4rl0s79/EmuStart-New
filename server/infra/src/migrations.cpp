#include "es/srv/infra/migrations.hpp"

#include <array>

namespace es::srv::infra {

namespace {

constexpr std::array<Migration, 42> kMigrations{{
    {1, "schema_serwera", &schema_0001_script},
    {2, "indeks_chunk_md5c_sha256", &schema_0002_script},
    {3, "kontener_sfc", &schema_0003_script},

    {4, "pliki_extras_gog", &schema_0004_script},
    {5, "weryfikacja_gog", &schema_0005_script},
    {6, "mikrochunki_sfc", &schema_0006_script},
    {7, "faza_zadania", &schema_0007_script},
    {8, "folder_extras_gog", &schema_0008_script},
    {9, "grafiki_gog", &schema_0009_script},
    {10, "wybor_gry_gog", &schema_0010_script},
    {11, "extras_czeka_na_decyzje", &schema_0011_script},
    {12, "extras_niedostepne", &schema_0012_script},
    {13, "opisy_ponownie", &schema_0013_script},
    {14, "manifesty_ponownie", &schema_0014_script},
    {15, "plan_aktualizacji_gog", &schema_0015_script},
    {16, "szybki_skan_romow", &schema_0016_script},
    {17, "bez_przejecia_goggui", &schema_0017_script},
    {18, "plan_po_pobraniu", &schema_0018_script},
    {19, "emulatory_nxt", &schema_0019_script},
    {20, "gry_z_automatow", &schema_0020_script},
    {21, "strona_serwera", &schema_0021_script},
    {22, "wybor_grafik", &schema_0022_script},
    {23, "serie_gier", &schema_0023_script},
    {24, "opisy_launchbox", &schema_0024_script},
    {25, "liczba_graczy", &schema_0025_script},
    {26, "serie_na_poziomach", &schema_0026_script},
    {27, "kolekcje", &schema_0027_script},
    {28, "zapisy_gier", &schema_0028_script},
    {29, "slot_zapisow", &schema_0029_script},
    {30, "wydania_jednej_gry", &schema_0030_script},
    {31, "ustawienia_gracza", &schema_0031_script},
    {32, "domyslny_emulator_systemu", &schema_0032_script},
    {33, "dane_filtrow_biblioteki", &schema_0033_script},
    {34, "katalog_libretro", &schema_0034_script},
    {35, "kolejka_igdb", &schema_0035_script},
    {36, "tytuly_steam", &schema_0036_script},
    {37, "klucze_serwisow", &schema_0037_script},
    {38, "dopasowanie_opisow", &schema_0038_script},
    {39, "poprawki_wydan", &schema_0039_script},
    {40, "tla_z_igdb", &schema_0040_script},
    {41, "zgoda_na_usuwanie", &schema_0041_script},
    {42, "przekazanie_sejfu_w_kodzie", &schema_0042_script},
}};

}  // namespace

std::span<const Migration> server_migrations() noexcept {
    return kMigrations;
}

}  // namespace es::srv::infra
