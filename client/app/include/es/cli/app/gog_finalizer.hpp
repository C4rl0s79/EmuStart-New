#pragma once

// Finalizacja gry GOG po instalacji plików (ADR 0010, ARCHITECTURE §6.1 krok 6): kroki `goggame-<pid>.script`
// z allowlisty, HKCU bez UAC, HKLM jednym UAC (`reg.exe import` pliku z allowlisty), kroki i ich cofnięcie w
// `finalize_steps`, dziennik w `<root>/data/logs/`. Rejestr i okno UAC za interfejsem (testy bez prawdziwego
// rejestru).

#include "es/cli/app/gog_redist.hpp"
#include "es/cli/app/gog_script.hpp"
#include "es/cli/infra/device_file.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::app {

// Rejestr bieżącego użytkownika do zapisu; HKLM tylko do odczytu (zapis wyłącznie przez `reg.exe import`).
class RegistryAccess {
public:
    RegistryAccess() = default;
    RegistryAccess(const RegistryAccess&) = delete;
    RegistryAccess& operator=(const RegistryAccess&) = delete;
    RegistryAccess(RegistryAccess&&) = delete;
    RegistryAccess& operator=(RegistryAccess&&) = delete;
    virtual ~RegistryAccess() = default;
    // Wartość pod `hive`/`subkey`/`name` (HKLM: widok WOW6432Node); nullopt = brak.
    [[nodiscard]] virtual std::optional<RegValue> read(const RegValue& where) = 0;
    [[nodiscard]] virtual bool write_user(const RegValue& v) = 0;
    [[nodiscard]] virtual bool remove_user(const RegValue& where) = 0;
    // Czy klucz `where.subkey` istnieje (HKLM: widok `WOW6432Node` gdy `wow64`, inaczej natywny).
    [[nodiscard]] virtual bool key_exists(const RegValue& where) = 0;
    // Kasuje klucz HKCU z podkluczami; brak klucza = sukces.
    [[nodiscard]] virtual bool remove_user_key(const std::string& subkey) = 0;
};

// Program z UAC (`ShellExecuteExW` „runas”), czeka na koniec. `launched = false`: użytkownik odmówił w oknie
// UAC.
// Kod Windows `ERROR_CANCELLED`: gracz odmówił w oknie UAC (inne kody = Windows nie uruchomił programu).
inline constexpr std::uint32_t kUacCancelled = 1223;
struct ElevatedRun {
    bool launched = false;
    std::uint32_t exit_code = 0;
    std::uint32_t error = kUacCancelled;  // gdy !launched: kod błędu Windows
};
using Elevate = std::function<ElevatedRun(const std::filesystem::path& exe, const std::wstring& arguments)>;
// Import HKLM przez sesję podniesienia (5c-23); nullopt = brak sesji, finalizator otwiera własne okno UAC.
using RegImporter = std::function<std::optional<ClientResult<ElevatedRun>>(
    const std::vector<RegValue>& values, bool remove, const std::vector<RegValue>& drop_keys)>;

// `sdbinst` przez sesję podniesienia (5c-35); nullopt = brak sesji, finalizator otwiera własne okno UAC.
using SdbRunner = std::function<std::optional<ClientResult<ElevatedRun>>(
    const std::filesystem::path& file, const std::string& guid, bool remove)>;
inline constexpr std::uint32_t kMaxSdbBytes = 1024U * 1024U;

struct AdminOp;
// Krok `Execute` (5c-35): z `admin` przez sesję podniesienia albo własne okno UAC, bez — zwykły proces.
// Wynik `launched == false` z `kUacCancelled` = odmowa (do ponowienia).
using OpRunner = std::function<ClientResult<ElevatedRun>(const AdminOp& op)>;

struct RedistResult {
    bool pending = false;  // odmowa UAC: do ponowienia przy kolejnej instalacji
    std::string failure;   // niepusty: redist się nie zainstalował (tekst dla gracza), ponowienie przy NAPRAW
    std::vector<std::string> log;
};

struct FinalizeResult {
    bool hklm_pending = false;  // odmowa UAC: gra działa bez wpisów HKLM / bazy zgodności, krok do ponowienia
    std::vector<std::string> log;
};

class GogFinalizer {
public:
    GogFinalizer(db::Database& database, infra::ClientRoot root, RegistryAccess& registry, Elevate elevate,
                 std::function<ScriptFolders(const std::filesystem::path& app)> folders) noexcept
        : db_(&database),
          root_(std::move(root)),
          registry_(&registry),
          elevate_(std::move(elevate)),
          folders_(std::move(folders)) {}

    // Wykonuje skrypt gry zainstalowanej w `info.app`. Przerwana wcześniej finalizacja jest najpierw cofana.
    // Już zakończona: tylko ponowienie oczekującego kroku HKLM.
    [[nodiscard]] ClientResult<FinalizeResult> finalize(const std::string& package_id,
                                                        const GogInstallInfo& info);
    // Aktualizacja i zmiana dodatków (8-109). Przed podmianą plików: zapamiętuje wykonane kroki. Po niej:
    // wykonuje nowe i cofnięte przez aktualizację, bez okna UAC; te za zgodą Windows czekają na `finalize`.
    [[nodiscard]] ClientResult<void> before_update(const std::string& package_id, const GogInstallInfo& info);
    [[nodiscard]] ClientResult<void> after_update(const std::string& package_id, const GogInstallInfo& info);
    // Cofa kroki w odwrotnej kolejności (pliki utworzone przez instalację, HKCU, HKLM jednym UAC); zapisy
    // gracza i foldery `savePath` zostają. Zwraca pakiety zależności zapisane przez `add_requires`.
    [[nodiscard]] ClientResult<std::vector<std::string>> undo(const std::string& package_id,
                                                              const std::filesystem::path& app);
    // Zależności (`gogr:*`) zainstalowane dla gry: licznik użyć przy odinstalowaniu.
    [[nodiscard]] ClientResult<void> add_requires(const std::string& package_id,
                                                  const std::vector<std::string>& requires_);
    // Po odinstalowaniu: wszystkie wiersze gry, także zależności.
    [[nodiscard]] ClientResult<void> forget(const std::string& package_id);
    // Ile innych gier niż `except` używa zależności `dependency`.
    [[nodiscard]] ClientResult<std::int64_t> users_of(const std::string& dependency,
                                                      const std::string& except);
    // Stan: nullopt = nie finalizowana, false = zakończona, true = czeka na krok HKLM (odmowa UAC).
    [[nodiscard]] ClientResult<std::optional<bool>> state(const std::string& package_id);
    // Czy gra albo jej biblioteka czeka na zgodę w oknie UAC (8-35).
    [[nodiscard]] bool unfinished(const std::string& package_id);
    // Instalator zależności `dependency` (`gogr:<id>`) z katalogu `dir`: raz na komputer (wiersz `redist`),
    // nieznany albo odrzucony = pominięty z wpisem w dzienniku `finalize-gogr-<id>.log`.
    [[nodiscard]] ClientResult<RedistResult> run_redist(const std::string& dependency,
                                                        const std::filesystem::path& dir);
    void set_redist_runner(RunRedist run) { run_redist_ = std::move(run); }
    void set_reg_importer(RegImporter import) { reg_importer_ = std::move(import); }
    void set_sdb_runner(SdbRunner run) { sdb_runner_ = std::move(run); }
    void set_op_runner(OpRunner run) { op_runner_ = std::move(run); }

private:
    struct Step {
        std::int64_t idx = 0;
        std::string kind;
        std::string args_json;
        std::string undo_json;
        bool needs_uac = false;
        std::string state;
    };
    [[nodiscard]] ClientResult<std::vector<Step>> steps(const std::string& package_id);
    [[nodiscard]] ClientResult<void> finalize_into(const std::string& package_id, const GogInstallInfo& info,
                                                   FinalizeResult& res);
    struct Before;
    // Kroki ze skryptu gry i `.info`; `admins` = kroki administratora.
    [[nodiscard]] ClientResult<std::vector<ScriptStep>> make_plan(const GogInstallInfo& info,
                                                                  std::vector<AdminOp>& admins,
                                                                  std::vector<std::string>& log);
    // Kroki bez UAC; HKLM i bazy zgodności tylko zbiera. `updated` = tylko to, czego brak po aktualizacji.
    [[nodiscard]] ClientResult<void> run_files(const std::string& package_id, const GogInstallInfo& info,
                                               const std::vector<ScriptStep>& plan, std::int64_t& idx,
                                               const Before* updated, std::vector<RegValue>& hklm,
                                               std::vector<RegValue>& hklm_del, std::vector<Step>& sdbs,
                                               FinalizeResult& res);
    [[nodiscard]] ClientResult<void> catch_up(const std::string& package_id, const GogInstallInfo& info,
                                              FinalizeResult& res);
    [[nodiscard]] Step hklm_row(std::int64_t idx, const std::vector<RegValue>& values) const;
    [[nodiscard]] Step hklm_del_row(std::int64_t idx, const std::vector<RegValue>& values) const;
    [[nodiscard]] static Step admin_row(std::int64_t idx, const AdminOp& op);
    [[nodiscard]] ClientResult<void> put(const std::string& package_id, const Step& step);
    // Krok `sdb` (`pending` → `done`/`failed`; odmowa UAC zostawia `pending` i `hklm_pending`).
    [[nodiscard]] ClientResult<void> sdb_step(const std::string& package_id, Step& st, FinalizeResult& res);
    // Krok administratora `Execute` (`admin`): jak `sdb_step`.
    [[nodiscard]] ClientResult<void> admin_step(const std::string& package_id, Step& st, FinalizeResult& res);
    // Wykonanie przez `op_runner_` z wpisem w dzienniku: true / false (błąd) / nullopt (odmowa UAC).
    [[nodiscard]] std::optional<bool> run_op(const AdminOp& op, std::vector<std::string>& log);
    [[nodiscard]] ClientResult<void> drop(const std::string& package_id);
    // `reg.exe import` z UAC: plik w nowym katalogu `<root>/data/tmp/<losowy>/`, zapisany i zamknięty, potem
    // uchwyt tylko do odczytu do końca `reg.exe`, treść porównana tuż przed startem. `drop_keys`: klucze do
    // skasowania (przy `remove`). false = odmowa UAC.
    [[nodiscard]] ClientResult<bool> import_hklm(const std::vector<RegValue>& values, bool remove,
                                                 const std::vector<RegValue>& drop_keys,
                                                 std::vector<std::string>& log);
    // Baza zgodności (`installSDB`): true = wykonane, false = błąd (wpis w dzienniku, bez ponawiania),
    // nullopt = odmowa w oknie UAC (do ponowienia).
    [[nodiscard]] ClientResult<std::optional<bool>> sdb(const std::filesystem::path& file,
                                                        const std::string& guid, bool remove,
                                                        std::vector<std::string>& log);
    // Klucze HKLM wartości `values` (w każdym widoku, do którego trafią), których jeszcze nie ma.
    [[nodiscard]] std::vector<RegValue> missing_keys(const std::vector<RegValue>& values) const;
    // Poprzednie wartości HKLM sprzed importu (do przywrócenia przy odinstalowaniu).
    [[nodiscard]] std::vector<RegValue> previous_hklm(const std::vector<RegValue>& values) const;
    void write_log(const std::string& package_id, const std::vector<std::string>& lines) const;

    db::Database* db_;
    infra::ClientRoot root_;
    RegistryAccess* registry_;
    Elevate elevate_;
    std::function<ScriptFolders(const std::filesystem::path& app)> folders_;
    RunRedist run_redist_;
    RegImporter reg_importer_;
    SdbRunner sdb_runner_;
    OpRunner op_runner_;
};

// Plik `.reg` z `values` w nowym katalogu `tmp/<losowy>/` (zapis `CREATE_NEW`, potem uchwyt tylko do odczytu
// do końca `reg.exe`, treść porównana tuż przed startem) i `reg.exe import` przez `elevate`. Wspólne dla
// klienta i `es-elevate` (ADR 0010).
[[nodiscard]] ClientResult<ElevatedRun> import_reg_file(const std::filesystem::path& tmp,
                                                        const std::vector<RegValue>& values, bool remove,
                                                        const std::vector<RegValue>& drop_keys,
                                                        const Elevate& elevate);

// `%SystemRoot%\System32\sdbinst.exe -q <plik>` (albo `-q -u -g <GUID>` przy `remove`) przez `elevate`; plik
// `.sdb` (zwykły, do 1 MiB) trzymany uchwytem bez współdzielenia zapisu do końca `sdbinst`. Wspólne dla
// klienta i `es-elevate`.
[[nodiscard]] ClientResult<ElevatedRun> run_sdbinst(const std::filesystem::path& sdb, const std::string& guid,
                                                    bool remove, const Elevate& elevate);

// Prawdziwy rejestr Windows (`RegGetValueW`, `RegSetKeyValueW`).
class WindowsRegistry final : public RegistryAccess {
public:
    [[nodiscard]] std::optional<RegValue> read(const RegValue& where) override;
    [[nodiscard]] bool write_user(const RegValue& v) override;
    [[nodiscard]] bool remove_user(const RegValue& where) override;
    [[nodiscard]] bool key_exists(const RegValue& where) override;
    [[nodiscard]] bool remove_user_key(const std::string& subkey) override;
};

// `ShellExecuteExW` z czasownikiem `runas`, bez okna, czeka na koniec procesu.
[[nodiscard]] ElevatedRun run_elevated(const std::filesystem::path& exe, const std::wstring& arguments);

// Instalator redist (ADR 0010): uchwyt bez współdzielenia zapisu i usunięcia od sprawdzenia do końca procesu,
// SHA-256 i Authenticode z tego uchwytu; uruchamiany z UAC tylko z zaufanym podpisem albo znanym SHA-256.
[[nodiscard]] RedistOutcome run_redist_checked(const std::filesystem::path& exe,
                                               const std::wstring& arguments, std::string_view id);

// Foldery użytkownika tego komputera (`SHGetKnownFolderPath`) dla symboli skryptów.
[[nodiscard]] ScriptFolders system_folders(const std::filesystem::path& app);

}  // namespace es::cli::app
