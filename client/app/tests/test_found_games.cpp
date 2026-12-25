#include "server_fixture.hpp"

#include "es/cli/app/found_games.hpp"
#include "es/cli/app/package_installer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using es::cli::app::find_games;

TEST_CASE("6b-18: gry GOG na dysku rozpoznane po goggame-*.info", "[fast][client]") {
    const es_cli_test::Dir t;
    const auto file = [&](const std::string& rel, const std::string& body) {
        fs::create_directories((t.path / rel).parent_path());
        std::ofstream(t.path / rel, std::ios::binary) << body;
    };
    // BOM jak w części plików GOG; DLC wskazuje grę główną.
    file("games/Gra/goggame-7.info",
         "\xEF\xBB\xBF{\"gameId\":\"7\",\"rootGameId\":\"7\",\"buildId\":\"55\",\"languages\":[\"en-US\"]}");
    file("games/Gra/goggame-8.info", R"({"gameId":"8","rootGameId":"7"})");
    // Starszy plik bez `rootGameId`.
    file("games/Stara/goggame-9.info", R"({"gameId":"9","playTasks":[{"path":"a.exe"}]})");
    file("games/Stara/goggame-10.info", R"({"gameId":"10","playTasks":[]})");
    file("games/Zepsuta/goggame-1.info", "{");
    file("games/Zla/goggame-2.info", R"({"gameId":"../2","rootGameId":"../2"})");
    file("games/Dwie/goggame-3.info", R"({"gameId":"3","rootGameId":"3"})");
    file("games/Dwie/goggame-4.info", R"({"gameId":"4","rootGameId":"4"})");
    file("games/Cudza/readme.txt", "x");

    auto found = find_games(t.path, "games");
    REQUIRE(found.size() == 2);
    const auto& gra = found[0].product_id == "7" ? found[0] : found[1];
    const auto& stara = found[0].product_id == "7" ? found[1] : found[0];
    CHECK(gra.dir == "games/Gra");
    CHECK(gra.build_id == "55");
    CHECK(gra.languages == std::vector<std::string>{"en-US"});
    CHECK(gra.dlcs == std::vector<std::string>{"8"});
    CHECK(stara.product_id == "9");
    CHECK(stara.dlcs == std::vector<std::string>{"10"});
    CHECK(find_games(t.path, "brak").empty());
}

TEST_CASE("Folder gier: sama litera dysku to jego glowny folder", "[fast][client]") {
    using es::cli::app::under;
    CHECK(under("C:/EmuStart", "games") == std::filesystem::path("C:/EmuStart/games"));
    CHECK(under("E:/EmuStart", "E:") == std::filesystem::path("E:/"));
    CHECK(under("C:/EmuStart", "E:/Gry") == std::filesystem::path("E:/Gry"));
}
