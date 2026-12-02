// Przenośność klienta (ADR 0014, ETAPY wiersz 4): pełny przebieg (rejestracja, synchronizacja, instalacja,
// deinstalacja) nie zostawia śladów poza `<root>` — ani w AppData (Roaming, Local), Dokumentach, ani w
// HKCU\Software;
// `<root>` skopiowany w inne miejsce działa dalej; zmieniony device.bin jest odrzucany.
#include "package_fixture.hpp"

#include "es/cli/app/library_sync.hpp"
#include "es/cli/app/package_installer.hpp"
#include "es/cli/infra/client_db.hpp"

#include <windows.h>
// Po windows.h: shlobj korzysta z jego typów.
#include <shlobj.h>

#include <algorithm>
#include <cwctype>
#include <set>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

bool ours(std::wstring name) {
    std::ranges::transform(name, name.begin(),
                           [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    for (const wchar_t* needle : {L"emustart", L"es-client", L"es_cli", L"es-server"}) {
        if (name.find(needle) != std::wstring::npos) {
            return true;
        }
    }
    return false;
}

fs::path known_folder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    fs::path out;
    if (SHGetKnownFolderPath(id, 0, nullptr, &p) == S_OK) {
        out = p;
    }
    CoTaskMemFree(p);
    return out;
}

// Nazwy związane z EmuStart do głębokości 3 w folderach użytkownika (bez Temp, gdzie żyją katalogi testów).
std::set<std::wstring> files_snapshot() {
    std::set<std::wstring> out;
    for (const auto& id : {FOLDERID_RoamingAppData, FOLDERID_LocalAppData, FOLDERID_Documents}) {
        const fs::path base = known_folder(id);
        std::error_code ec;
        for (auto it =
                 fs::recursive_directory_iterator(base, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) {
                break;
            }
            const std::wstring name = it->path().filename().wstring();
            if (it.depth() == 0 && (name == L"Temp" || name == L"Packages")) {
                it.disable_recursion_pending();  // Temp: katalogi testów; Packages: profil AppContainer
                                                 // serwera
                continue;
            }
            if (ours(name)) {
                out.insert(it->path().wstring());
            }
            if (it.depth() >= 2) {
                it.disable_recursion_pending();
            }
        }
    }
    return out;
}

void reg_walk(HKEY key, const std::wstring& path, int depth, std::set<std::wstring>& out) {
    wchar_t name[256];
    for (DWORD i = 0;; ++i) {
        DWORD len = 256;
        if (RegEnumKeyExW(key, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            return;
        }
        const std::wstring child = path + L"\\" + name;
        if (ours(name)) {
            out.insert(child);
        }
        HKEY sub = nullptr;
        if (depth < 2 && RegOpenKeyExW(key, name, 0, KEY_READ, &sub) == ERROR_SUCCESS) {
            reg_walk(sub, child, depth + 1, out);
            RegCloseKey(sub);
        }
    }
}

std::set<std::wstring> registry_snapshot() {
    std::set<std::wstring> out;
    HKEY software = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software", 0, KEY_READ, &software) == ERROR_SUCCESS) {
        reg_walk(software, L"HKCU\\Software", 0, out);
        RegCloseKey(software);
    }
    return out;
}

std::vector<std::wstring> added(const std::set<std::wstring>& before, const std::set<std::wstring>& after) {
    std::vector<std::wstring> out;
    std::ranges::set_difference(after, before, std::back_inserter(out));
    return out;
}

}  // namespace

TEST_CASE(
    "Przenosnosc: przebieg klienta bez sladow poza <root>, kopia <root> dziala, obcy device.bin odrzucony",
    "[fast][client]") {
    Fixture f;
    publish(f, {{"bin/game.exe", {std::string(50'000, 'G')}}, {"readme.txt", {"czytaj"}}}, "1");
    const auto files_before = files_snapshot();
    const auto reg_before = registry_snapshot();

    const fs::path root_dir = f.dir.path / "klient";
    {
        auto root = infra::ClientRoot::open(root_dir).value();
        REQUIRE(infra::save_device(root.device_file(), enrolled(f)).has_value());
        app::Session session(infra::load_device(root.device_file()).value(), quick());
        auto db = infra::open_client_db(root.data() / "client.sqlite").value();
        infra::LibraryCache cache(db);
        app::LibrarySync sync(session, cache);
        REQUIRE(sync.sync().has_value());
        app::PackageInstaller installer(session, db, root);
        REQUIRE(installer.install("gog:7", {}, {}).has_value());
        REQUIRE(installer.uninstall("gog:7").has_value());
        REQUIRE(installer.install("gog:7", {}, {}).has_value());
    }

    for (const auto& p : added(files_before, files_snapshot())) {
        FAIL_CHECK("nowy plik poza <root>: " << fs::path(p).string());
    }
    for (const auto& k : added(reg_before, registry_snapshot())) {
        FAIL_CHECK("nowy klucz rejestru: " << fs::path(k).string());
    }

    // Kopia <root> w innym miejscu: baza ma ścieżki względne, instalacja przechodzi weryfikację.
    const fs::path moved = f.dir.path / "przeniesiony" / "EmuStart";
    fs::create_directories(moved.parent_path());
    fs::copy(root_dir, moved, fs::copy_options::recursive);
    {
        auto root = infra::ClientRoot::open(moved).value();
        app::Session session(infra::load_device(root.device_file()).value(), quick());
        auto db = infra::open_client_db(root.data() / "client.sqlite").value();
        app::PackageInstaller installer(session, db, root);
        CHECK(installer.verify("gog:7").value().empty());
        CHECK(installer.dir_of(installer.installed("gog:7").value().first)
                  .string()
                  .starts_with(moved.string()));
    }

    // device.bin zmieniony (albo z innego konta Windows): odrzucony jako obcy, bez próby użycia.
    {
        const auto file = moved / "data" / "device.bin";
        std::string bytes = read_file(file);
        bytes.back() = static_cast<char>(bytes.back() ^ 0x5A);
        std::ofstream(file, std::ios::binary | std::ios::trunc) << bytes;
        const auto loaded = infra::load_device(file);
        REQUIRE_FALSE(loaded.has_value());
        CHECK(loaded.error().code == infra::DeviceFileErrc::foreign);
    }
}
