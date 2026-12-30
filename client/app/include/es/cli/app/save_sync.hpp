#pragma once

// Synchronizacja zapisów gier z serwerem (6c-2, ADR 0022). Jedna reguła przed grą, po grze i dla zaległości:
// folder na dysku, ostatnia wspólna wersja z bazy klienta i bieżąca wersja serwera. Wątek roboczy klienta.

#include "es/api/dto.hpp"
#include "es/cli/app/enrollment.hpp"
#include "es/cli/app/save_states.hpp"
#include "es/db/sqlite.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace es::cli::app {

enum class SaveChoice { ask, local, remote };

// Zapisy zmienione tutaj i na innym urządzeniu; decyduje gracz.
struct SaveConflict {
    std::int64_t local_at = 0;  // UTC ms, najnowszy plik
    std::int64_t server_at = 0;
    std::string device;  // pusta = urządzenie usunięte
};

// Zaległości: gry wymienione i gry, których zapisy zostały tylko tutaj (błąd albo wybór przy starcie gry).
struct SaveCatchUp {
    std::size_t done = 0;
    std::size_t left = 0;
};

struct SaveGame {
    std::string account;  // folder gracza (`save_folder`)
    std::string family;
    std::string core;  // `_` = rodzina bez rdzeni
    std::string key;   // `LaunchProfile.save_key`
    int slot = 1;
};

// Skąd wziąć plik wyniku: `source` to nazwa po stronie gracza (`mine`) albo serwera.
struct SavePick {
    std::string name;
    bool mine = true;
    std::string source;

    friend bool operator==(const SavePick&, const SavePick&) = default;
};
// Suma stanów z dwóch miejsc; stan i jego miniatura `<stan>.png` idą razem. `base` = ostatnia wspólna wersja.
[[nodiscard]] std::vector<SavePick> merge_states(const std::vector<api::SaveFile>& base,
                                                 const std::vector<api::SaveFile>& mine,
                                                 const std::vector<api::SaveFile>& server);

// Treść pliku jest na dysku, a nie tylko w pamięci Windows.
[[nodiscard]] bool flush_file(const std::filesystem::path& file);
// Czas zmiany pliku `from` (co do milisekundy) na `to`.
[[nodiscard]] bool copy_mtime(const std::filesystem::path& from, const std::filesystem::path& to);

class SaveSync {
public:
    using Stage = std::function<void(const std::string&)>;

    SaveSync(Session& session, db::Database& database) noexcept : session_(&session), db_(&database) {}

    // Klucz paczki z ustawieniami emulatora (6d-3) w miejscu gry; dotyczy każdej rodziny.
    static constexpr const char* kSettings = "ustawienia";
    // Emulatory ze slotami i listą stanów na ekranie „Zapisy”.
    [[nodiscard]] static bool supported(const std::string& family) {
        return family == "retroarch" || family == "duckstation" || family == "pcsx2";
    }
    // Emulatory, których zapisy leżą w paczce gracza i gry, więc wędrują na serwer (6c-4).
    [[nodiscard]] static bool synced(const std::string& family);
    [[nodiscard]] static std::filesystem::path dir_of(const std::filesystem::path& root,
                                                      const SaveGame& game);

    // Zapisy i stany gry. Konflikt zapisów: przy `ask` nic się nie zmienia. `network` i `protocol` nie
    // przeszkadzają w grze, `disk` znaczy, że podmiana plików się nie udała (kopia jest w `.kopie`).
    [[nodiscard]] ClientResult<std::optional<SaveConflict>> sync(const std::filesystem::path& root,
                                                                 const SaveGame& game, SaveChoice choice,
                                                                 const Stage& stage);
    // Foldery konta zmienione od ostatniej wymiany.
    [[nodiscard]] ClientResult<SaveCatchUp> catch_up(const std::filesystem::path& root,
                                                     const std::string& account, const Stage& stage);

    // Slot, w którym gracz gra (6c-3): wspólny dla urządzeń konta, bez serwera ostatni znany. Slot 1 leży
    // tam, gdzie zapisy sprzed slotów, pozostałe w `.sloty/<n>` z tym samym układem.
    [[nodiscard]] ClientResult<int> active_slot(const std::string& account, const std::string& key);
    [[nodiscard]] ClientResult<void> choose_slot(const std::string& account, const std::string& key,
                                                 int slot);
    [[nodiscard]] static std::filesystem::path trash_of(const std::filesystem::path& root,
                                                        const SaveGame& game);

    // Gracz sam usunął albo przeniósł ostatni stan z `states`. Bez tego znaku pusty folder znaczy nową
    // instalację i stany wracają z serwera (ADR 0022).
    // Zapisy gry z serwera do wszystkich miejsc, dla listy. Różne na obu stronach zostają bez zmian.
    void refresh(const std::filesystem::path& root, SaveGame game);
    // Nowsze zapisy z innych urządzeń, dla gier z tego urządzenia. `idle` pytane przed każdą grą: w trakcie
    // gry nic się nie zmienia, a reszta czeka na następne wywołanie. Wynik: ile paczek było do wymiany.
    // `held`: gra, której pliki może trzymać otwarty emulator, więc nie w tle.
    [[nodiscard]] ClientResult<int> pull(const std::filesystem::path& root, const std::string& account,
                                         const std::function<bool()>& idle, const std::string& held = {});
    // Nikt inny nie zmienia zapisów, dopóki blokada żyje.
    [[nodiscard]] static std::unique_lock<std::recursive_mutex> exclusive();
    static void mark_emptied(const std::filesystem::path& states);

    struct Version {
        api::SaveKind kind = api::SaveKind::saves;
        api::SaveVersion version;
    };
    // Poprzednie wersje z serwera, od najnowszej, bez bieżącej.
    [[nodiscard]] ClientResult<std::vector<Version>> versions(const SaveGame& game);
    // Zapisy: cała poprzednia wersja zamiast obecnej. Stany: brakujące wracają, obecne zostają.
    [[nodiscard]] ClientResult<void> restore_version(const std::filesystem::path& root, const SaveGame& game,
                                                     api::SaveKind kind, std::int64_t id, const Stage& stage);

private:
    struct Bundle;
    struct Base {
        std::int64_t version = 0;
        std::vector<api::SaveFile> files;
    };
    [[nodiscard]] static std::filesystem::path account_dir(const std::filesystem::path& root,
                                                           const std::string& account, int slot);
    [[nodiscard]] ClientResult<api::SaveSlot> known_slot(const std::string& account, const std::string& key,
                                                         bool* pending = nullptr);
    [[nodiscard]] ClientResult<void> store_slot(const std::string& account, const std::string& key,
                                                const api::SaveSlot& slot, bool pending,
                                                std::int64_t replaces);
    [[nodiscard]] ClientResult<void> send_slot(const std::string& account, const std::string& key,
                                               const api::SaveSlot& slot);
    [[nodiscard]] ClientResult<void> send_slots(const std::string& account);
    [[nodiscard]] ClientResult<std::optional<Base>> base_of(const Bundle& b);
    [[nodiscard]] ClientResult<void> remember(const Bundle& b, std::int64_t version,
                                              const std::vector<api::SaveFile>& files);
    [[nodiscard]] static ClientResult<std::vector<api::SaveFile>> scan(
        const Bundle& b, const std::vector<api::SaveFile>& known);
    [[nodiscard]] bool here(const std::filesystem::path& dir, const std::string& key);
    [[nodiscard]] ClientResult<std::string> get(const std::string& target);
    // Bieżąca wersja na serwerze; `id` 0 = żadna.
    [[nodiscard]] ClientResult<api::SaveVersion> current_of(const Bundle& b);
    [[nodiscard]] ClientResult<std::optional<SaveConflict>> sync_bundle(const Bundle& b, SaveChoice choice,
                                                                        const Stage& stage);
    // `nullopt` = serwer ma już nowszą wersję.
    [[nodiscard]] ClientResult<std::optional<std::int64_t>> push(const Bundle& b, std::int64_t base,
                                                                 const std::vector<api::SaveFile>& files,
                                                                 const Stage& stage);
    [[nodiscard]] ClientResult<void> apply(const Bundle& b, const std::vector<SavePick>& picks,
                                           const std::vector<api::SaveFile>& known,
                                           const std::vector<api::SaveFile>& mine,
                                           const std::vector<api::SaveFile>& server, const Stage& stage);

    Session* session_;
    db::Database* db_;
    struct Pulled {
        std::int64_t since = 0;              // numer ostatniej obejrzanej zmiany na serwerze
        std::optional<std::int64_t> failed;  // stąd jeszcze raz po `retry`
        std::chrono::steady_clock::time_point retry{};
    };
    std::map<std::string, Pulled> pulled_;  // według konta
    std::set<std::string> verified_;        // konta, których zapisy sprawdzono już na serwerze
};

}  // namespace es::cli::app
