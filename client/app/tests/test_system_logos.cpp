#include "server_fixture.hpp"

#include "es/cli/app/system_logos.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <string>

namespace app = es::cli::app;

TEST_CASE("7-0: logo platform tylko o znanej tresci", "[fast][client]") {
    const es_cli_test::Dir t;
    const std::string body = "<svg/>";
    const std::string sha = es::crypto::to_hex(es::crypto::sha256(body));
    const app::SystemLogo logo{"sys:x", "x", sha, app::LogoSet::carbon, ""};
    int calls = 0;
    std::optional<std::string> answer = "<svg>podmienione</svg>";
    const app::LogoGet get = [&](const std::string& url) {
        ++calls;
        CHECK(url.starts_with("https://" + std::string(app::kSystemLogoHost) + "/"));
        CHECK(url.ends_with("/x/art/system.svg"));
        return answer;
    };
    CHECK_FALSE(app::fetch_system_logo(logo, t.path / "images", get));
    answer.reset();
    CHECK_FALSE(app::fetch_system_logo(logo, t.path / "images", get));
    CHECK_FALSE(std::filesystem::exists(t.path / "images" / sha));
    answer = body;
    CHECK(app::fetch_system_logo(logo, t.path / "images", get));
    CHECK(std::filesystem::exists(t.path / "images" / sha));
    CHECK(app::fetch_system_logo(logo, t.path / "images", get));
    CHECK(calls == 3);  // obecny plik nie jest pobierany drugi raz
}

TEST_CASE("7-0: tabela logo platform jest spojna", "[fast][client]") {
    std::set<std::string_view> keys;
    for (const app::SystemLogo& l : app::system_logos()) {
        CHECK(keys.insert(l.key).second);
        CHECK(l.sha256.size() == 64);
        CHECK((l.tint.empty() || l.tint == "light" || l.tint.size() == 6));
    }
    REQUIRE(app::find_system_logo("sys:snes") != nullptr);
    CHECK(app::find_system_logo("sys:amigawhdgames")->file == "amiga");
    CHECK(app::find_system_logo("sys:nieznany") == nullptr);
}

TEST_CASE("7-7: wlasne logo gracza ma pierwszenstwo, nazwa bez sciezek", "[fast][client]") {
    const es_cli_test::Dir t;
    std::ofstream(t.path / "snes.png") << "png";
    CHECK(app::own_logo("sys:snes", t.path) == t.path / "snes.png");
    std::ofstream(t.path / "snes.svg") << "<svg/>";
    CHECK(app::own_logo("sys:snes", t.path) == t.path / "snes.svg");
    CHECK_FALSE(app::own_logo("sys:nes", t.path));
    CHECK_FALSE(app::own_logo("sys:../snes", t.path));
    CHECK_FALSE(app::own_logo("sys:", t.path));
}
