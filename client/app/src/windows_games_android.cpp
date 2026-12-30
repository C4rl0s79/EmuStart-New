// Instalowanie gier dla Windows (rejestr, zgody administratora, dodatki) i Steam nie istnieją na Androidzie.
// Zamiast `gog_finalizer.cpp`, `gog_windows.cpp`, `gog_elevated_windows.cpp` i `steam_library.cpp`.

#include "es/cli/app/gog_elevated.hpp"
#include "es/cli/app/gog_exec.hpp"
#include "es/cli/app/gog_finalizer.hpp"
#include "es/cli/app/steam_library.hpp"

namespace es::cli::app {

namespace fs = std::filesystem;

namespace {

std::unexpected<ClientError> windows_only() {
    return std::unexpected(ClientError{ClientErrc::disk, "gry dla Windows nie działają na tym urządzeniu"});
}

}  // namespace

ClientResult<FinalizeResult> GogFinalizer::finalize(const std::string& /*package_id*/,
                                                    const GogInstallInfo& /*info*/) {
    return windows_only();
}

ClientResult<void> GogFinalizer::before_update(const std::string& /*package_id*/,
                                               const GogInstallInfo& /*info*/) {
    return windows_only();
}

ClientResult<void> GogFinalizer::after_update(const std::string& /*package_id*/,
                                              const GogInstallInfo& /*info*/) {
    return windows_only();
}

ClientResult<std::vector<std::string>> GogFinalizer::undo(const std::string& /*package_id*/,
                                                          const fs::path& /*app*/) {
    return std::vector<std::string>{};
}

ClientResult<void> GogFinalizer::add_requires(const std::string& /*package_id*/,
                                              const std::vector<std::string>& /*requires_*/) {
    return windows_only();
}

ClientResult<void> GogFinalizer::forget(const std::string& /*package_id*/) {
    return {};
}

ClientResult<std::int64_t> GogFinalizer::users_of(const std::string& /*dependency*/,
                                                  const std::string& /*except*/) {
    return 0;
}

ClientResult<std::optional<bool>> GogFinalizer::state(const std::string& /*package_id*/) {
    return std::nullopt;
}

bool GogFinalizer::unfinished(const std::string& /*package_id*/) {
    return false;
}

ClientResult<RedistResult> GogFinalizer::run_redist(const std::string& /*dependency*/,
                                                    const fs::path& /*dir*/) {
    return windows_only();
}

std::optional<RegValue> WindowsRegistry::read(const RegValue& /*where*/) {
    return std::nullopt;
}

bool WindowsRegistry::write_user(const RegValue& /*v*/) {
    return false;
}

bool WindowsRegistry::remove_user(const RegValue& /*where*/) {
    return false;
}

bool WindowsRegistry::key_exists(const RegValue& /*where*/) {
    return false;
}

bool WindowsRegistry::remove_user_key(const std::string& /*subkey*/) {
    return false;
}

ElevatedRun run_elevated(const fs::path& /*exe*/, const std::wstring& /*arguments*/) {
    return {};
}

ElevatedRun run_elevated_in(const fs::path& /*exe*/, const std::wstring& /*arguments*/,
                            const fs::path& /*cwd*/) {
    return {};
}

ElevatedRun run_hidden(const fs::path& /*exe*/, const std::wstring& /*arguments*/, const fs::path& /*cwd*/) {
    return {};
}

RedistOutcome run_redist_checked(const fs::path& /*exe*/, const std::wstring& /*arguments*/,
                                 std::string_view /*id*/) {
    return {};
}

ScriptFolders system_folders(const fs::path& /*app*/) {
    return {};
}

std::unique_ptr<ElevatedSession> ElevatedSession::open(const fs::path& /*helper*/) {
    return nullptr;
}

ElevatedSession::~ElevatedSession() = default;

RedistOutcome ElevatedSession::run_redist(std::string_view /*id*/) {
    return {};
}

ClientResult<ElevatedRun> ElevatedSession::import_reg(const std::vector<RegValue>& /*values*/,
                                                      bool /*remove*/,
                                                      const std::vector<RegValue>& /*drop_keys*/) {
    return windows_only();
}

ClientResult<ElevatedRun> ElevatedSession::run_admin(const AdminOp& /*op*/) {
    return windows_only();
}

ClientResult<ElevatedRun> ElevatedSession::run_sdb(const fs::path& /*file*/, const std::string& /*guid*/,
                                                   bool /*remove*/) {
    return windows_only();
}

std::optional<fs::path> steam_folder() {
    return std::nullopt;
}

std::optional<std::vector<api::LibraryItem>> steam_games(const fs::path& /*steam*/) {
    return std::nullopt;
}

SteamHost steam_host() {
    return {.open = [](std::uint32_t) { return false; },
            .running = [] { return std::uint32_t{0}; },
            .pause = [](std::chrono::milliseconds) {}};
}

ClientResult<std::chrono::milliseconds> play_steam(const std::string& /*game_id*/, const SteamHost& /*host*/,
                                                   const std::function<bool()>& /*cancelled*/) {
    return windows_only();
}

}  // namespace es::cli::app
