#pragma once
// RetroAchievements (7-16): konto gracza w sejfie `<root>/data/keys.bin`, wpisywane do emulatora tylko na
// czas gry. Hasło idzie wyłącznie do retroachievements.org i nie jest zapisywane; serwer EmuStart nie zna
// konta.

#include "es/cli/app/art_sources.hpp"
#include "es/cli/app/emu_config.hpp"
#include "es/storage/secret_store.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::cli::app {

inline constexpr std::string_view kRaHost = "retroachievements.org";

inline constexpr std::string_view kRaKey = "retroachievements";  // wpis w `keys.bin`: „nazwa:token”

struct RaAccount {
    std::string user;
    storage::SecretValue token;
    bool hardcore = false;
};

// Konto wpisane przez gracza w emulatorze, do przejęcia bez podawania hasła.
struct RaFound {
    std::string family;
    RaAccount account;
};

// Logowanie bez zapisu.
[[nodiscard]] std::expected<RaAccount, KeyCheck> ra_check(std::string_view user, std::string_view password,
                                                          const ArtSend& send);
// Loguje i zapisuje token w sejfie. Każdy wynik inny niż `saved` zostawia poprzednie konto.
[[nodiscard]] KeyCheck ra_login(storage::SecretStore& keys, std::string_view user, std::string_view password,
                                const ArtSend& send);
[[nodiscard]] bool ra_save(storage::SecretStore& keys, const RaAccount& account);
[[nodiscard]] std::optional<RaAccount> ra_account(const storage::SecretStore& keys);
[[nodiscard]] bool ra_logout(storage::SecretStore& keys);
// `emulators`: `<root>/emulators` (rodzina / kanał).
[[nodiscard]] std::vector<RaFound> ra_found(const std::filesystem::path& emulators);

// Klucze konta na czas gry dla plików ini emulatora; rodzina bez osiągnięć = puste.
[[nodiscard]] std::map<std::filesystem::path, IniValues> ra_session(std::string_view family,
                                                                    const std::filesystem::path& emu_dir,
                                                                    const RaAccount& account,
                                                                    std::int64_t unix_seconds);
// To samo dla RetroArcha (`--appendconfig`).
[[nodiscard]] std::map<std::string, std::string> ra_retroarch(const RaAccount& account);

// DuckStation (tryb przenośny) trzyma token zaszyfrowany kluczem z nazwy gracza. Pusty wynik = nie da się.
[[nodiscard]] std::string duckstation_token(std::string_view token, std::string_view user);
[[nodiscard]] std::string duckstation_plain_token(std::string_view stored, std::string_view user);

}  // namespace es::cli::app
