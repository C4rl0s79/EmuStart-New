#pragma once

// Kopie zapasowe bazy serwera (6b-17): ZIP z `server.sqlite` i `es-server.json`, raz na dobę i na żądanie.
// Najpierw powstaje lokalnie (`<server_data>\backup`), potem trafia do folderu użytkownika. Folder bywa
// niedostępny (dysk chmury bez zalogowania): kopia czeka lokalnie i jest dostarczana przy następnej próbie.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace es::srv::infra {

inline constexpr std::size_t kBackupsKept = 7;
inline constexpr std::string_view kBackupFolderKey = "backup.folder";  // tabela `settings`

struct BackupSource {
    std::filesystem::path db_file;
    std::filesystem::path config_file;  // pusta albo brak pliku = kopia bez konfiguracji
    std::filesystem::path local_dir;
    std::filesystem::path saves_dir = {};  // pliki zapisów graczy; pusta = bez nich
    std::string saves_name = {};           // podfolder na nie w folderze użytkownika, osobny dla serwera
};

// Czas UTC w ms z nazwy `emustart-RRRRMMDD-GGMMSSZ.zip`; nullopt = to nie jest nasza kopia (pliki użytkownika
// w tym samym folderze nigdy nie są ruszane).
[[nodiscard]] std::optional<std::int64_t> backup_time(std::string_view file_name) noexcept;
// Nazwy kopii w katalogu, od najnowszej. Brak katalogu = pusta lista.
[[nodiscard]] std::vector<std::string> list_backups(const std::filesystem::path& dir);

// Plik bazy i dziennik po kolei do pamięci systemu; `done` rośnie o odczytane bajty.
void read_through(const std::filesystem::path& file, std::atomic<std::uint64_t>& done,
                  const std::stop_token& stop = {});

// Spójna, sprawdzona kopia działającej bazy w `local_dir`; wynik: ścieżka ZIP. Po błędzie nie zostają pliki
// tymczasowe.
[[nodiscard]] std::expected<std::filesystem::path, std::string> make_backup(const BackupSource& source,
                                                                            std::int64_t now_ms,
                                                                            const std::stop_token& stop = {});
// Baza z archiwum kopii do pliku `out`; suma kontrolna archiwum musi się zgadzać.
[[nodiscard]] std::expected<void, std::string> extract_database(const std::filesystem::path& zip_file,
                                                                const std::filesystem::path& out);
// Kopiuje do `folder` brakujące kopie lokalne (sprawdzone po zapisie), potem zostawia w obu miejscach po
// `kBackupsKept` najnowszych.
[[nodiscard]] std::expected<void, std::string> deliver_backups(
    const std::filesystem::path& local_dir, const std::optional<std::filesystem::path>& folder,
    const std::stop_token& stop = {});

// Pliki zapisów graczy znane bazie → `to`: dochodzą nowe, a te, których baza nie zna,
// znikają po 30 dniach.
[[nodiscard]] std::expected<void, std::string> mirror_saves(const BackupSource& source,
                                                            const std::filesystem::path& to,
                                                            const std::stop_token& stop = {});

class DbBackup {
public:
    struct Options {
        std::chrono::milliseconds first{std::chrono::minutes(5)};  // po starcie, żeby nie zajmować dysku
        std::chrono::milliseconds every{std::chrono::minutes(10)};
        std::chrono::milliseconds retry{std::chrono::hours(1)};  // po nieudanej kopii
        std::chrono::milliseconds max_age{std::chrono::hours(24)};
    };
    struct Copy {
        std::string name;
        std::int64_t at = 0;
        std::int64_t size = 0;
        bool delivered = false;  // jest w folderze użytkownika
    };
    struct Status {
        bool running = false;
        std::optional<std::string> error;  // ostatnia próba nieudana
        std::vector<Copy> copies;          // od najnowszej
    };

    DbBackup(BackupSource source, std::optional<std::filesystem::path> folder,
             std::function<std::int64_t()> now, Options options);
    DbBackup(const DbBackup&) = delete;
    DbBackup& operator=(const DbBackup&) = delete;
    ~DbBackup() = default;  // jthread: przerwanie kopii i dołączenie

    void request();  // kopia teraz
    void set_folder(std::optional<std::filesystem::path> folder);
    [[nodiscard]] Status status() const;  // stan w pamięci, bez dostępu do dysku

private:
    void run(const std::stop_token& stop);
    bool pass(const std::stop_token& stop, bool forced, bool deliver_only);
    void refresh(std::optional<std::string> error);

    BackupSource source_;
    std::function<std::int64_t()> now_;
    Options options_;
    mutable std::mutex mu_;
    std::condition_variable_any wake_;
    std::optional<std::filesystem::path> folder_;
    bool requested_ = false;
    bool deliver_ = false;
    bool saves_due_ = true;  // tylko wątek kopii
    Status status_;
    std::jthread thread_;  // ostatni: kończy się przed resztą pól
};

}  // namespace es::srv::infra
