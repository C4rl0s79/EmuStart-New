#include "es/cli/app/steam_library.hpp"

#include "es/common/path.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <iterator>
#include <map>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
// shellapi.h wymaga wcześniejszego windows.h
#include <shellapi.h>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxFile = std::size_t{1} << 20U;
constexpr std::uint32_t kInstalled = 4;        // EAppState::StateFullyInstalled
constexpr std::uint32_t kUninstalling = 2048;  // EAppState::StateUninstalling
constexpr wchar_t kSteamKey[] = L"Software\\Valve\\Steam";

struct Pair {
    std::size_t depth;
    std::string key;  // małe litery
    std::string value;
};

// Format VDF/ACF Steama: pary „klucz” „wartość” i zagnieżdżone bloki. Uszkodzony plik = tyle, ile się dało.
std::vector<Pair> read_vdf(std::string_view text) {
    std::vector<Pair> out;
    std::optional<std::string> key;
    std::size_t depth = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '{') {
            ++depth;
            key.reset();
        } else if (c == '}') {
            depth -= depth > 0 ? 1 : 0;
            key.reset();
        } else if (c == '"') {
            std::string token;
            for (++i; i < text.size() && text[i] != '"'; ++i) {
                if (text[i] == '\\' && i + 1 < text.size()) {
                    ++i;
                }
                token += text[i];
            }
            if (key) {
                out.push_back({depth, std::move(*key), std::move(token)});
                key.reset();
            } else {
                std::ranges::transform(token, token.begin(), [](char ch) {
                    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch;
                });
                key = std::move(token);
            }
        }
    }
    return out;
}

std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string text(kMaxFile, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return text;
}

std::uint32_t number(std::string_view s) {
    std::uint32_t v = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    return ec == std::errc{} && end == s.data() + s.size() ? v : 0;
}

// Narzędzia, które Steam instaluje obok gier. Zwykłe programy kupione w Steamie zostają na liście.
bool is_tool(std::uint32_t app, std::string_view name) {
    constexpr std::array<std::uint32_t, 2> kTools{228980, 250820};  // Steamworks Redistributables, SteamVR
    constexpr std::array<std::string_view, 4> kNames{"Steam Linux Runtime", "Proton ", "Steamworks SDK",
                                                     "Source SDK"};
    return std::ranges::find(kTools, app) != kTools.end() ||
           std::ranges::any_of(kNames, [&](std::string_view n) { return name.starts_with(n); });
}

DWORD steam_number(const wchar_t* name) {
    DWORD v = 0;
    DWORD size = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, kSteamKey, name, RRF_RT_REG_DWORD, nullptr, &v, &size) ==
                   ERROR_SUCCESS
               ? v
               : 0;
}

}  // namespace

std::optional<fs::path> steam_folder() {
    std::array<wchar_t, 2048> text{};
    DWORD size = sizeof text;
    if (RegGetValueW(HKEY_CURRENT_USER, kSteamKey, L"SteamPath", RRF_RT_REG_SZ, nullptr, text.data(),
                     &size) != ERROR_SUCCESS ||
        text[0] == L'\0') {
        return std::nullopt;
    }
    return fs::path(text.data()).make_preferred();
}

std::optional<std::vector<api::LibraryItem>> steam_games(const fs::path& steam) {
    std::error_code ec;
    if (!fs::is_directory(steam / "steamapps", ec)) {
        return std::vector<api::LibraryItem>{};  // Steam odinstalowany, wpis w rejestrze został
    }
    std::vector<fs::path> folders{steam};
    const fs::path list = steam / "steamapps" / "libraryfolders.vdf";
    if (fs::exists(list, ec)) {
        const auto text = read_file(list);
        if (!text) {
            return std::nullopt;
        }
        for (const Pair& p : read_vdf(*text)) {
            // Dawny format: „1” „D:\\Gry” wprost w głównym bloku.
            if (p.key == "path" || (p.depth == 1 && number(p.key) != 0 && p.value.find(':') == 1)) {
                folders.push_back(common::path_of(p.value));
            }
        }
    }
    std::map<std::uint32_t, std::string> games;  // przeniesiona gra bywa w dwóch bibliotekach naraz
    for (const fs::path& folder : folders) {
        // Odłączony dysk: jego gier nie da się teraz uruchomić, więc znikają z listy.
        for (fs::directory_iterator it(folder / "steamapps", ec), end; !ec && it != end; it.increment(ec)) {
            const std::wstring name = it->path().filename().wstring();
            if (!name.starts_with(L"appmanifest_") || !name.ends_with(L".acf")) {
                continue;
            }
            const auto text = read_file(it->path());
            if (!text) {
                return std::nullopt;
            }
            std::uint32_t app = 0;
            std::uint32_t state = 0;
            std::string title;
            for (Pair& p : read_vdf(*text)) {
                if (p.depth != 1) {
                    continue;
                }
                if (p.key == "appid") {
                    app = number(p.value);
                } else if (p.key == "stateflags") {
                    state = number(p.value);
                } else if (p.key == "name") {
                    title = std::move(p.value);
                }
            }
            if (app != 0 && !title.empty() && (state & kInstalled) != 0 && (state & kUninstalling) == 0 &&
                !is_tool(app, title)) {
                games.emplace(app, std::move(title));
            }
        }
        ec.clear();
    }
    std::vector<api::LibraryItem> out;
    for (auto& [app, title] : games) {
        api::LibraryItem g;
        g.id = "steam:" + std::to_string(app);
        g.source = api::GameSource::steam;
        g.sort_title = title;
        g.title = std::move(title);
        out.push_back(std::move(g));
    }
    return out;
}

SteamHost steam_host() {
    return {.open =
                [](std::uint32_t app) {
                    const std::wstring url = L"steam://rungameid/" + std::to_wstring(app);
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): kontrakt ShellExecuteW
                    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", url.c_str(), nullptr,
                                                                   nullptr, SW_SHOWNORMAL)) > 32;
                },
            .running = [] { return static_cast<std::uint32_t>(steam_number(L"RunningAppID")); },
            .pause = [](std::chrono::milliseconds time) { std::this_thread::sleep_for(time); }};
}

ClientResult<std::chrono::milliseconds> play_steam(const std::string& game_id, const SteamHost& host,
                                                   const std::function<bool()>& cancelled) {
    const auto fail = [](std::string text) {
        return std::unexpected(ClientError{ClientErrc::protocol, std::move(text)});
    };
    const std::uint32_t app = game_id.starts_with("steam:") ? number(std::string_view(game_id).substr(6)) : 0;
    if (app == 0) {
        return fail("niepoprawny numer gry Steam");
    }
    if (!host.open(app)) {
        return fail("nie udało się otworzyć Steama");
    }
    constexpr std::chrono::milliseconds kStep{500};
    constexpr int kStart = 360;  // 3 minuty
    constexpr int kGone = 4;     // program startowy gry bywa zastępowany właściwą grą
    bool started = false;
    std::chrono::milliseconds played{0};
    for (int quiet = 0; quiet < (started ? kGone : kStart); ++quiet) {
        if (cancelled && cancelled()) {
            return played;  // koniec czekania; samą grą zajmuje się Steam
        }
        if (host.running() == app) {
            started = true;
            quiet = -1;
            played += kStep;
        }
        host.pause(kStep);
    }
    return started ? ClientResult<std::chrono::milliseconds>(played)
                   : fail("gra jeszcze się nie uruchomiła; sprawdź okno Steama, może ją aktualizuje");
}

}  // namespace es::cli::app
