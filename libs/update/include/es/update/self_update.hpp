#pragma once

// Podmiana działającego programu (8-1 klient, 8-3 serwer, ADR 0015). Program rozpakowuje sprawdzone wydanie
// do
// `<dir>/new` i uruchamia kopię `es-launcher` z `<dir>/run`. Launcher czeka na jego koniec, odkłada kopie
// zmienianych plików i danych do `<dir>/old`, podmienia pliki i uruchamia nową wersję. Bez jej potwierdzenia
// przywraca kopie. `<dir>/state` mówi, co zostało do cofnięcia po przerwaniu.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::update {

template <class T>
using Result = std::expected<T, std::string>;

// Folder jednego programu. Klient i serwer mogą leżeć w tym samym: mają osobne katalogi i blokady.
struct Installation {
    std::filesystem::path root;
    std::wstring exe;
    std::filesystem::path dir;           // robocze pliki aktualizacji
    std::filesystem::path running_lock;  // trzyma ją działający program
    std::filesystem::path update_lock;   // trzyma ją launcher; jedna na folder, bo część plików jest wspólna
    std::vector<std::filesystem::path> data;  // kopiowane przed podmianą i cofane razem z programem
};
[[nodiscard]] Installation client_at(const std::filesystem::path& root);
// Bez kopii bazy: bywa duża, a serwer sam robi kopię przed zmianą jej układu.
[[nodiscard]] Installation server_at(const std::filesystem::path& root);

inline constexpr std::wstring_view kPostUpdateArg = L"--post-update";  // start na próbę, blokadę ma launcher

// Zwykły start innego programu, bez czekania na jego koniec.
[[nodiscard]] Result<void> start_program(const std::filesystem::path& exe,
                                         const std::vector<std::wstring>& args,
                                         const std::filesystem::path& cwd);

// Plik blokady, trzymany do końca życia obiektu.
class FileLock {
public:
    // nullopt = ktoś ją trzyma albo nie da się utworzyć pliku (`busy` mówi, że to pierwsze).
    [[nodiscard]] static std::optional<FileLock> take(const std::filesystem::path& file,
                                                      bool* busy = nullptr);
    // Wspólna dla kilku programów; dopóki trwa, `take` się nie uda.
    [[nodiscard]] static std::optional<FileLock> share(const std::filesystem::path& file);
    FileLock(FileLock&& other) noexcept;
    FileLock& operator=(FileLock&&) = delete;
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    ~FileLock();

private:
    explicit FileLock(void* handle) noexcept : handle_(handle) {}
    void* handle_;
};

// Program: `<dir>/new` jest kompletne; uruchamia launchera. Potem program ma się zamknąć. Odmawia, dopóki
// poprzednia podmiana czeka na cofnięcie: jej kopie są jedyne.
[[nodiscard]] Result<void> begin_update(const Installation& in, std::string_view version,
                                        const std::vector<std::wstring>& program_args);

enum class UpdateOutcome {
    installed,
    restored,   // zostaje poprzednia wersja (w tym: nic nie zmieniono)
    incomplete  // nie udało się przywrócić wszystkich plików; ponowi `recover_update`
};

// Launcher, z blokadą i po zamknięciu programu. `trial` uruchamia nową wersję; true = potwierdziła start.
// Przy false nie może już działać.
[[nodiscard]] UpdateOutcome apply_update(const Installation& in, const std::function<bool()>& trial);
// Launcher: cofa podmianę przerwaną w połowie albo wersję, która nie potwierdziła startu.
[[nodiscard]] UpdateOutcome recover_update(const Installation& in);

// Program na początku, z blokadą `running_lock`: false = ma się zamknąć, bo trwa podmiana albo launcher cofa
// przerwaną.
[[nodiscard]] bool may_start(const Installation& in, const std::vector<std::wstring>& args);
// Zostały pliki do cofnięcia; uruchamia launchera z `<dir>/run`. false = nie ma czego cofać albo nie ruszył.
[[nodiscard]] bool start_recovery(const Installation& in, const std::vector<std::wstring>& args);
// Program po otwarciu bazy i okna: nowa wersja działa.
void confirm_update(const Installation& in);
[[nodiscard]] bool update_confirmed(const Installation& in);
// Działa nowa wersja, która jeszcze nie potwierdziła startu.
[[nodiscard]] bool in_trial(const Installation& in);
// Jest co podmieniać albo cofać.
[[nodiscard]] bool update_pending(const Installation& in);
// Launcher: niczego nie podmieniono i nie będzie; pliki aktualizacji znikają.
void abandon_update(const Installation& in);
struct FailedUpdate {
    std::string version;
    std::int64_t started_ms = 0;  // 0 = nieznany
};
void mark_failed(const Installation& in, std::string_view version);
// Wersja, której instalacja się nie udała, dopóki program jej nie zapomni.
[[nodiscard]] std::optional<FailedUpdate> failed_update(const Installation& in);
void forget_failed_update(const Installation& in);

}  // namespace es::update
