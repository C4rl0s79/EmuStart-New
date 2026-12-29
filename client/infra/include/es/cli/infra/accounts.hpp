#pragma once

// Gracze na jednym komputerze (6d-1). Gry, emulatory i pliki grafik są wspólne. Dane gracza (`kAccountTables`
// i ustawienia spoza listy urządzenia) leżą w głównej bazie tylko dla wybranego gracza; pozostali mają je
// odłożone w `<folder gracza>/konto.sqlite`, w tym samym schemacie, więc zapytania programu znają jedną bazę.
// Pierwszy gracz używa plików wprost z `<root>/data`, następni z `<root>/data/konta/<id>`.

#include "es/db/sqlite.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::infra {

// Kopia wyłącznie powiązań grafik. Przywracanie wymaga potwierdzonego serwera i id konta.
[[nodiscard]] db::DbResult<void> backup_art(db::Database& db, const std::filesystem::path& folder,
                                            const std::string& server, const std::string& user);
[[nodiscard]] db::DbResult<void> restore_art(db::Database& db, const std::filesystem::path& folder,
                                             const std::string& server, const std::string& user);

// Kopia wyborów gracza (kolekcje, poprawki serii i grafik, wspólne ustawienia) w nowym pliku w `folder`,
// przed zastąpieniem ich danymi serwera (8-119). Wynik: plik; nullopt = nic jeszcze nie przyszło z serwera.
[[nodiscard]] db::DbResult<std::optional<std::filesystem::path>> copy_choices(
    db::Database& db, const std::filesystem::path& folder);

struct Account {
    std::int64_t id = 0;
    std::string name;  // login; pusty do pierwszego połączenia
    friend bool operator==(const Account&, const Account&) = default;
};

class AccountStore {
public:
    AccountStore(db::Database& db, std::filesystem::path data) : db_(&db), data_(std::move(data)) {}

    [[nodiscard]] db::DbResult<std::vector<Account>> list();
    [[nodiscard]] db::DbResult<std::int64_t> active();
    // Folder na `device.bin` i `keys.bin` gracza.
    [[nodiscard]] std::filesystem::path folder(std::int64_t id) const;

    // Odkłada dane bieżącego gracza i wczytuje wskazanego. Podmiana w głównej bazie to jedna transakcja.
    [[nodiscard]] db::DbResult<void> activate(std::int64_t id);
    // Nowy, od razu wybrany gracz: grafiki i wygląd skopiowane od pierwszego, reszta pusta. Skopiowane wybory
    // grafik (`pending = 2`) czekają na pierwszą wymianę: ustępują, gdy konto ma na serwerze własne.
    [[nodiscard]] db::DbResult<std::int64_t> create();
    [[nodiscard]] db::DbResult<void> rename(const std::string& name);  // bieżącego
    // Usuwa gracza z komputera (nie ostatniego); bieżącego zastępuje pierwszy z pozostałych. Zapisy gier w
    // `saves/` zostają.
    [[nodiscard]] db::DbResult<void> remove(std::int64_t id);
    // Usuwa graczy, którzy nie dokończyli rejestracji.
    // Usunięcie przy następnym `prune`: działająca sesja nigdy nie widzi danych innego gracza.
    [[nodiscard]] db::DbResult<void> remove_later(std::int64_t id);
    [[nodiscard]] db::DbResult<void> prune();

private:
    [[nodiscard]] db::DbResult<void> attach(std::int64_t id);
    [[nodiscard]] db::DbResult<void> park(std::int64_t id);
    [[nodiscard]] db::DbResult<void> set_active(std::int64_t id);

    db::Database* db_;
    std::filesystem::path data_;
};

}  // namespace es::cli::infra
