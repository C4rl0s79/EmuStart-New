#include "server_fixture.hpp"

#include "es/cli/app/steam_library.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace app = es::cli::app;
namespace fs = std::filesystem;

namespace {

void put(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

void manifest(const fs::path& library, const std::string& app, const std::string& name,
              const std::string& state) {
    put(library / "steamapps" / ("appmanifest_" + app + ".acf"),
        "\"AppState\"\n{\n\t\"appid\"\t\t\"" + app + "\"\n\t\"name\"\t\t\"" + name +
            "\"\n\t\"StateFlags\"\t\t\"" + state +
            "\"\n\t\"UserConfig\"\n\t{\n\t\t\"name\"\t\t\"inna\"\n\t}\n}\n");
}

std::string escaped(const fs::path& p) {
    std::string out;
    for (const char c : p.string()) {
        out += c == '\\' ? "\\\\" : std::string(1, c);
    }
    return out;
}

}  // namespace

TEST_CASE("8-22: gry zainstalowane przez Steam ze wszystkich bibliotek", "[fast][client]") {
    const es_cli_test::Dir t;
    const fs::path steam = t.path / "Steam";
    const fs::path second = t.path / "Druga biblioteka";
    CHECK(app::steam_games(steam).value().empty());
    manifest(steam, "620", "Gra \\\"A\\\"", "4");
    manifest(steam, "228980", "Steamworks Common Redistributables", "4");
    manifest(steam, "5", "Proton 9.0", "4");
    manifest(steam, "30", "W trakcie instalacji", "1026");
    manifest(steam, "40", "Usuwana", "2052");
    manifest(second, "50", "Czeka na aktualizacje", "6");
    manifest(second, "620", "Gra \\\"A\\\"", "4");
    put(second / "steamapps" / "appmanifest_60.acf", "\"AppState\" { \"appid\" \"60");

    const auto ids = [&] {
        std::vector<std::string> out;
        for (const auto& g : app::steam_games(steam).value()) {
            out.push_back(g.id + "=" + g.title);
        }
        return out;
    };
    CHECK(ids() == std::vector<std::string>{"steam:620=Gra \"A\""});
    const std::vector<std::string> both{"steam:50=Czeka na aktualizacje", "steam:620=Gra \"A\""};
    put(steam / "steamapps" / "libraryfolders.vdf",
        "\"libraryfolders\"\n{\n\"0\"\n{\n\"path\" \"" + escaped(steam) + "\"\n}\n\"1\"\n{\n\"path\" \"" +
            escaped(second) +
            "\"\n\"apps\"\n{\n\"50\" \"1\"\n}\n}\n\"2\"\n{\n\"path\" \"Q:\\\\brak\"\n}\n}\n");
    CHECK(ids() == both);
    put(steam / "steamapps" / "libraryfolders.vdf",  // dawny format
        "\"LibraryFolders\"\n{\n\"TimeNextStatsReport\" \"1\"\n\"1\" \"" + escaped(second) + "\"\n}\n");
    CHECK(ids() == both);
}

TEST_CASE("8-22: start gry Steam czeka na jej koniec", "[fast][client]") {
    std::vector<std::uint32_t> seen;
    std::size_t at = 0;
    std::uint32_t opened = 0;
    app::SteamHost host{.open =
                            [&](std::uint32_t id) {
                                opened = id;
                                return true;
                            },
                        .running = [&] { return at < seen.size() ? seen[at++] : (++at, 0U); },
                        .pause = [](auto) {}};
    // Przerwa krótsza niż 2 s (program startowy zamienia się w grę) to jeszcze nie koniec.
    seen = {0, 0, 620, 620, 0, 0, 620, 620};
    CHECK(app::play_steam("steam:620", host, {}).value() == std::chrono::milliseconds(2000));
    CHECK(opened == 620);
    CHECK(at == seen.size() + 4);

    seen = {7, 7};  // działa inna gra, ta nie ruszyła
    at = 0;
    CHECK_FALSE(app::play_steam("steam:620", host, {}).has_value());
    CHECK(app::play_steam("steam:620", host, [] { return true; }).has_value());

    opened = 0;
    CHECK_FALSE(app::play_steam("steam:62x", host, {}).has_value());
    CHECK_FALSE(app::play_steam("gog:620", host, {}).has_value());
    CHECK(opened == 0);
    host.open = [](std::uint32_t) { return false; };
    CHECK_FALSE(app::play_steam("steam:620", host, {}).has_value());
}
