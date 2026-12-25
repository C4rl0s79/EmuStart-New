#pragma once
// Zapisy gier GOG (6c-5): gra trzyma je we własnym folderze albo w folderach użytkownika Windows. Miejsca zna
// spis dołączony do klienta, nigdy serwer. Pliki gry i paczka gracza (`<saves>/<zbiór>/<ścieżka>`) są
// wyrównywane przed grą i po niej; dziennik `<root>/data/zapisy-gog/<produkt>.json` pamięta, czyje pliki leżą
// teraz u gry.

#include "es/cli/app/gog_script.hpp"
#include "es/manifest/manifest.hpp"

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

// Ustawienie z folderem zapisów wskazanym przez gracza: `gogsaves.<produkt>`, tylko na tym komputerze.
inline constexpr std::string_view kGogSavesKey = "gogsaves.";

struct GogSaveSet {
    std::string id;  // skrót reguły, ten sam na każdym komputerze
    std::filesystem::path folder;
    std::vector<std::string> pattern;  // części ścieżki pod `folder`; `**` = dowolna głębokość
};
struct GogSaveRules {
    std::vector<GogSaveSet> sets;
    bool registry = false;  // gra zapisuje też (albo tylko) w rejestrze Windows
};

// `catalog` = treść `gog_saves.json`. `own` = folder gracza: zastępuje spis.
[[nodiscard]] GogSaveRules gog_save_rules(std::string_view catalog, const std::string& product,
                                          const std::string& title, const ScriptFolders& folders,
                                          const std::filesystem::path& own = {});
// Czy folder wolno wymieniać w całości: nie dysk, nie folder systemowy ani folder gry.
[[nodiscard]] bool gog_own_folder_ok(const std::filesystem::path& folder, const ScriptFolders& folders);

struct GogSaves {
    std::filesystem::path root;  // folder klienta
    std::string product;
    std::filesystem::path game;                   // folder gry
    const manifest::EsManifest* files = nullptr;  // pliki instalatora: niezmienione nie są postępem gracza
    std::vector<GogSaveSet> sets;
};

// Zmiany od ostatniego razu do paczki gracza, którego pliki leżą u gry; bez dziennika należą do `account`.
[[nodiscard]] std::expected<void, std::string> collect_gog_saves(const GogSaves& game,
                                                                 const std::string& account);
// Paczka gracza `account` na miejsce plików gry. To, co znika, zostaje w `data/zapisy-gog/<produkt>/kopie`.
[[nodiscard]] std::expected<void, std::string> place_gog_saves(const GogSaves& game,
                                                               const std::string& account);

// Czyje pliki leżą teraz u gry; brak = gra bez dziennika albo dziennik nieczytelny.
[[nodiscard]] std::optional<std::string> gog_saves_owner(const GogSaves& game);
// Zmienione pliki instalatora, które są zapisami, do `kopie`: gdy `collect_gog_saves` zawiódł, a pliki zaraz
// znikną.
[[nodiscard]] std::expected<void, std::string> set_aside_gog_saves(const GogSaves& game);

}  // namespace es::cli::app
