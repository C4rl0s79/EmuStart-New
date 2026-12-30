#pragma once

// Instalacja pakietu w kliencie (ARCHITECTURE §6.1 kroki 2–4, 7–8): indeks → wybór jednostek → manifesty
// sprawdzone hashem → manifest instalacji M → diff(∅, M) → chunki z serwera do `<plik>.es-part` → SHA-256
// pliku → zmiana nazwy. Stan „zainstalowane” tylko w bazie klienta. Weryfikacja i deinstalacja według
// zapisanego M.

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/cli/infra/device_file.hpp"
#include "es/cli/infra/package_store.hpp"
#include "es/manifest/plan.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace es::cli::app {

struct InstallOptions {
    // Sprawdzane przed każdym chunkiem, z wątków puli pobierania naraz (muszą być bezpieczne wątkowo).
    // `pause` zostawia stan do wznowienia (bitmapa chunków), `cancel` usuwa pliki z planu i wpis.
    // `progress` i `fetched` są wołane pod blokadą puli, po jednym naraz.
    std::function<bool()> pause;
    std::function<bool()> cancel;
    std::function<void(std::uint64_t done, std::uint64_t total)> progress;
    // Chunk pobrany z serwera (bajty w postaci przechowywanej): statystyka sieci w UI i testy wznowienia.
    std::function<void(std::uint64_t stored_bytes)> fetched;
    // Komunikat dla gracza po udanej operacji (np. brak zgody w oknie UAC), po polsku, bez szczegółów
    // technicznych.
    std::function<void(const std::string& text)> notice;
    // Etap po pobraniu plików (konfiguracja gry, biblioteka): nazwa dla paska zadania.
    std::function<void(const std::string& name)> stage;
    // Wątki pobierania chunków jednego pliku (ARCHITECTURE §5: domyślnie 6).
    unsigned workers = 6;
};

// Foldery docelowe nowych instalacji (6b-18): klucze `settings`, wartość = ścieżka bezwzględna, pusta =
// <root>.
inline constexpr const char* kGamesDirKey = "dir.games";
inline constexpr const char* kRomsDirKey = "dir.roms";
// Folder gier z konsol bez ustawienia: `roms` obok programu, na Androidzie wspólna pamięć (przed startem
// rdzenia).
[[nodiscard]] std::string& default_roms_dir();

// Dysk katalogu, który może jeszcze nie istnieć: wolne miejsce ma najbliższy istniejący katalog wyżej.
struct DiskPlace {
    std::string drive;  // np. "D:"; pusty na Androidzie
    std::optional<std::uint64_t> free;
};
[[nodiscard]] DiskPlace disk_place(std::filesystem::path dir);
// Folder z ustawień. Sama litera dysku („E:”) to jego główny folder, a nie bieżący folder tego dysku.
[[nodiscard]] std::filesystem::path under(const std::filesystem::path& root, const std::string& dir);
// Miejsce potrzebne na pliki o tym rozmiarze: z zapasem 5% (T-44).
[[nodiscard]] constexpr std::uint64_t with_reserve(std::uint64_t bytes) {
    return bytes + bytes / 20U;
}

inline constexpr std::string_view kStillRunning =
    "program z tego folderu jeszcze działa; zamknij go i spróbuj ponownie";

class PackageInstaller {
public:
    PackageInstaller(Session& session, db::Database& database, infra::ClientRoot root) noexcept
        : session_(&session), store_(database), settings_(database), root_(std::move(root)) {}

    // `rel_dir` względem <root>, bez `..` i bez ścieżki bezwzględnej; pusty = `games/<install_dir>` z
    // indeksu.
    [[nodiscard]] ClientResult<void> install(const std::string& package_id, const std::string& rel_dir,
                                             const manifest::Selection& selection,
                                             const InstallOptions& options = {});
    // Pliki zainstalowanego pakietu, których treść nie zgadza się z manifestem (bez plików `keep`).
    [[nodiscard]] ClientResult<std::vector<std::string>> verify(const std::string& package_id,
                                                                const InstallOptions& options = {});
    // Folder zaczętej, niedokończonej instalacji; nullopt = nie ma jej albo nie ma już tego dysku.
    [[nodiscard]] ClientResult<std::optional<std::string>> started_dir(const std::string& package_id);
    // Usuwa pliki manifestu (bez `keep`) i puste katalogi, potem wpis w bazie. Przerwana instalacja: tylko
    // to, co sama pobrała. Odmawia, gdy z folderu działa program.
    [[nodiscard]] ClientResult<void> uninstall(const std::string& package_id);
    // Przenosi pliki zainstalowanego pakietu do `<root>/<rel_dir>` (ten sam wolumin: zmiana nazwy) i zapisuje
    // nowy katalog. Ścieżki sprawdzone przed pierwszym ruchem; brakujący plik pominięty (pokaże `verify`).
    [[nodiscard]] ClientResult<void> relocate(const std::string& package_id, const std::string& rel_dir);

    // `POST /updates/check` dla zainstalowanych pakietów (paczki po 1000, ARCHITECTURE §6.3 pkt 2).
    [[nodiscard]] ClientResult<api::UpdateCheckResponse> check(const std::string& only = {});
    // Nakłada bieżącą wersję pakietu (§6.3 pkt 3–6): pliki budowane obok (`.es-new`), potem dziennik i
    // podmiany. Pakiet już na bieżącej wersji: nic. 410 w trakcie: nowy indeks i plan (do 2 razy).
    [[nodiscard]] ClientResult<void> update(const std::string& package_id,
                                            const InstallOptions& options = {});
    // Zmiana wyboru zainstalowanego pakietu (np. pominięte pliki extras) ścieżką aktualizacji: brakujące
    // pliki dociągnięte, pominięte usunięte przez dziennik; wybór zapisany w bazie.
    [[nodiscard]] ClientResult<void> reselect(const std::string& package_id,
                                              const manifest::Selection& selection,
                                              const InstallOptions& options = {});
    // Wszystkie pliki bieżącej wersji pakietu z serwera (bez pomijania; lista do wyboru w UI).
    [[nodiscard]] ClientResult<std::vector<manifest::File>> available_files(const std::string& package_id);
    // Indeks bieżącej wersji pakietu z serwera (zależności `requires`, jednostki i ich języki).
    [[nodiscard]] ClientResult<manifest::EsIndex> index_of(const std::string& package_id);
    // Zainstalowany pakiet (stan `installed`) i jego manifest instalacji.
    [[nodiscard]] ClientResult<std::pair<infra::InstalledPackage, manifest::EsManifest>> installed(
        const std::string& package_id);
    // Pliki gry z ROM-u bez instalowania (8-71): spis z serwera i pobranie do `<staging>/<wersja>`. Przerwane
    // pobieranie rusza dalej od tego samego miejsca.
    [[nodiscard]] ClientResult<std::vector<manifest::File>> rom_files(const std::string& package_id,
                                                                      const InstallOptions& options);
    [[nodiscard]] ClientResult<std::filesystem::path> fetch_rom(const std::string& package_id,
                                                                const std::filesystem::path& staging,
                                                                const InstallOptions& options);
    // Zapisany wybór pakietu (języki, DLC, pominięte pliki); nullopt = brak wpisu.
    [[nodiscard]] ClientResult<std::optional<manifest::Selection>> selection(const std::string& package_id);
    // Stan wpisu pakietu (`installing`, `installed`); nullopt = brak wpisu.
    [[nodiscard]] ClientResult<std::optional<std::string>> state_of(const std::string& package_id);
    // Folder z ustawień albo `fallback` względem <root>.
    [[nodiscard]] std::string base_dir(const std::string& key, const std::string& fallback);
    // Katalog pakietu na dysku (`<root>/<rel_dir>` albo ścieżka bezwzględna).
    [[nodiscard]] std::filesystem::path dir_of(const infra::InstalledPackage& package) const;
    // Katalog klienta `<root>`.
    [[nodiscard]] std::filesystem::path root_dir() const;

    // Po awarii: kończy aktualizacje z zapisanym dziennikiem; zadania bez dziennika porzuca (pliki bez
    // zmian). Najpierw sprawdza sumy przygotowanych plików (`options.progress`, `options.pause`).
    [[nodiscard]] ClientResult<void> recover(const InstallOptions& options = {});

    // Tuż przed podmianą plików gry przy aktualizacji i zmianie składników; błąd przerywa, stare pliki
    // zostają.
    using BeforeUpdate =
        std::function<ClientResult<void>(const std::string& package_id, const InstallOptions& options)>;
    void set_before_update(BeforeUpdate f) { before_update_ = std::move(f); }
    // Po udanej podmianie. Po awarii w trakcie nie jest wołane: resztę robi uruchomienie gry.
    void set_after_update(std::function<void(const std::string& package_id)> f) {
        after_update_ = std::move(f);
    }

private:
    ClientResult<void> discard(const infra::InstalledPackage& package);
    BeforeUpdate before_update_;
    std::function<void(const std::string& package_id)> after_update_;
    // `chosen`: nowy wybór (zmiana także przy tej samej wersji); nullptr = zapisany wybór, tylko nowa wersja.
    [[nodiscard]] ClientResult<void> install_once(const std::string& package_id, const std::string& rel_dir,
                                                  const manifest::Selection& selection,
                                                  const InstallOptions& options);
    [[nodiscard]] ClientResult<void> update_once(const std::string& package_id, const InstallOptions& options,
                                                 const manifest::Selection* chosen);
    // Dziennik poprzedniej podmiany: dokończony, a gdy jego pliki są niepełne, porzucony.
    [[nodiscard]] ClientResult<void> finish_journal(const std::string& package_id, std::int64_t job_id,
                                                    const InstallOptions& options);
    [[nodiscard]] ClientResult<void> replay(const std::string& package_id, std::int64_t job_id);

    Session* session_;
    infra::PackageStore store_;
    infra::UpdateStore settings_;
    infra::ClientRoot root_;
};

}  // namespace es::cli::app
