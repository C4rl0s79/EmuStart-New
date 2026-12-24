#pragma once

// Nagłe wyłączenie serwera (7-23): znacznik pracy, sprawdzenie bazy i przywrócenie kopii zapasowej.

#include <expected>
#include <filesystem>
#include <optional>
#include <string>

namespace es::srv::infra {

// Plik w katalogu danych, otwarty na wyłączność przez cały czas pracy. Zostaje po nagłym wyłączeniu.
class RunMarker {
public:
    // Błąd także wtedy, gdy na tych samych danych działa już inny serwer.
    [[nodiscard]] static std::expected<RunMarker, std::string> acquire(const std::filesystem::path& data_dir);
    RunMarker(RunMarker&& other) noexcept;
    RunMarker& operator=(RunMarker&&) = delete;
    RunMarker(const RunMarker&) = delete;
    RunMarker& operator=(const RunMarker&) = delete;
    ~RunMarker();  // usuwa plik, gdy stan danych jest dobry

    [[nodiscard]] bool unclean() const noexcept { return unclean_; }
    // Baza sprawdzona albo sprawdzać nie trzeba: zwykłe zamknięcie ma usunąć plik.
    void data_ok() noexcept { data_ok_ = true; }

private:
    RunMarker(void* handle, bool unclean) noexcept : handle_(handle), unclean_(unclean), data_ok_(!unclean) {}
    void* handle_;
    bool unclean_;
    bool data_ok_;
};

// Zawartość pliku z pamięci systemu na nośnik; plik może być w tym czasie zapisywany.
[[nodiscard]] bool flush_file(const std::filesystem::path& file) noexcept;

// Opis uszkodzenia; nullopt = baza sprawna. Błąd = nie dało się sprawdzić (np. brak dostępu).
// `full`: przegląd całego pliku; inaczej tylko nagłówek i spis tabel.
[[nodiscard]] std::expected<std::optional<std::string>, std::string> database_damage(
    const std::filesystem::path& db_file, bool full);

// Bazę zmieniła już nowsza wersja serwera (8-3): ten program jej nie otworzy.
[[nodiscard]] bool newer_than_program(const std::filesystem::path& db_file);

// Rozpakowuje obok bazy najnowszą kopię, która przechodzi sprawdzenie i którą ten program otworzy. Wynik: jej
// nazwa; nullopt = brak.
[[nodiscard]] std::optional<std::string> stage_backup(const std::filesystem::path& backup_dir,
                                                      const std::filesystem::path& db_file);
void drop_staged_backup(const std::filesystem::path& db_file) noexcept;
// Rozpakowana kopia zajmuje miejsce bazy, a dotychczasowe pliki dostają nazwę `….uszkodzona-<czas>`.
[[nodiscard]] std::expected<void, std::string> restore_staged_backup(const std::filesystem::path& db_file);
// Kończy przywracanie przerwane zanikiem prądu; nic nie robi, gdy żadne nie trwało.
[[nodiscard]] std::expected<void, std::string> finish_restore(const std::filesystem::path& db_file);

}  // namespace es::srv::infra
