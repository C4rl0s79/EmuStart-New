#pragma once

#include "es/cli/app/enrollment.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace es::cli::app {

// Potwierdzone konto (ADR 0022).
struct SaveOwner {
    std::string server_id;
    std::int64_t user_id = 0;
    std::string login;
};

// `gracz_<początek id serwera>_<id konta>`: login może się powtórzyć na innym serwerze.
[[nodiscard]] std::string save_folder(const SaveOwner& owner);

// Folder w `saves/` ostatnio znany dla bieżącego gracza; pusty = jeszcze nieznany.
[[nodiscard]] ClientResult<std::string> known_save_folder(db::Database& db,
                                                          const std::filesystem::path& root);

// Folder potwierdzonego konta. Zapisy sprzed 8-85 (`konto_<login>`) są do niego kopiowane; stary folder
// zostaje jako kopia i należy do pierwszego gracza, który go przejął. `may_move` = nic z nich teraz nie
// korzysta; bez tego wynikiem jest stary folder. Błąd = nie udało się skopiować, a stary folder jest
// nienaruszony.
[[nodiscard]] ClientResult<std::string> own_save_folder(db::Database& db, const std::filesystem::path& root,
                                                        const SaveOwner& owner, bool may_move,
                                                        const std::function<void(const std::string&)>& stage);

}  // namespace es::cli::app
