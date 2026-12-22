#include "es/crypto/hex.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/release_source.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>

using namespace es::srv::emu;
namespace fs = std::filesystem;

namespace {

const std::string kHex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

std::string release(const std::string& tag, bool pre = false) {
    return R"({"tag_name":")" + tag + R"(","draft":false,"prerelease":)" + (pre ? "true" : "false") +
           R"(,"published_at":"2026-12-20T10:00:00Z","assets":[)"
           R"({"name":"duckstation-linux.AppImage","browser_download_url":"https://github.com/x/l"},)"
           R"({"name":"duckstation-windows-x64-release.zip","browser_download_url":)"
           R"("https://github.com/stenzek/duckstation/releases/download/v1/duckstation-windows-x64-release.zip",)"
           R"("digest":"sha256:)" +
           kHex + R"("}]})";
}

}  // namespace

TEST_CASE(
    "6b-8b: GitHub releases/latest - zasob wg wzorca, digest, tag kroczacy z data, pre-release odrzucony",
    "[fast][server][emu]") {
    const auto r = parse_github_release(release("v0.1-9000"), R"(duckstation-windows-x64-release\.zip$)");
    REQUIRE(r.has_value());
    CHECK(r->version == "v0.1-9000");
    CHECK(r->asset == "duckstation-windows-x64-release.zip");
    CHECK(r->url.starts_with("https://github.com/stenzek/"));
    REQUIRE(r->digest.has_value());
    CHECK(*r->digest == *es::crypto::sha256_from_hex(kHex));

    const auto rolling = parse_github_release(release("latest"), R"(windows-x64-release\.zip$)");
    REQUIRE(rolling.has_value());
    CHECK(rolling->version == "latest@2026-12-20");

    CHECK_FALSE(parse_github_release(release("v2", true), R"(\.zip$)").has_value());  // tylko release
    CHECK_FALSE(parse_github_release(release("v2"), R"(nie-ma\.7z$)").has_value());
    CHECK_FALSE(parse_github_release("nie json", R"(\.zip$)").has_value());
}

TEST_CASE("6b-8b: Dolphin z tagow, Eden ze strony, wersja rdzenia z Last-Modified", "[fast][server][emu]") {
    const auto d =
        parse_dolphin_tags(R"([{"name":"5.0-21000"},{"name":"2503"},{"name":"2506a"},{"name":"2412"}])");
    REQUIRE(d.has_value());
    CHECK(d->version == "2506a");
    CHECK(d->url == "https://dl.dolphin-emu.org/releases/2506a/dolphin-2506a-x64.7z");
    CHECK_FALSE(parse_dolphin_tags(R"([{"name":"5.0-21000"}])").has_value());

    const std::string page =
        R"(<a href="https://stable.eden-emu.dev/v0.0.4/Eden-Windows-v0.0.4-amd64-clang-pgo.zip">x</a>)"
        R"(<a href="https://stable.eden-emu.dev/v0.0.4/Eden-Linux-v0.0.4.AppImage">y</a>)";
    const auto e = parse_eden_page(page, R"(Eden-Windows-.*amd64-clang-pgo\.zip$)");
    REQUIRE(e.has_value());
    CHECK(e->version == "v0.0.4");
    CHECK(e->asset == "Eden-Windows-v0.0.4-amd64-clang-pgo.zip");
    CHECK_FALSE(parse_eden_page("<html></html>", R"(\.zip$)").has_value());

    CHECK(buildbot_version("Tue, 22 Dec 2026 06:38:04 GMT").value() == "nightly-20261222");
    CHECK_FALSE(buildbot_version("wczoraj").has_value());
    CHECK(buildbot_url("") == "https://buildbot.libretro.com/nightly/windows/x86_64/RetroArch.7z");
    CHECK(buildbot_url("snes9x") ==
          "https://buildbot.libretro.com/nightly/windows/x86_64/latest/snes9x_libretro.dll.zip");
}

TEST_CASE(
    "6b-8b: needed_items - tylko systemy z biblioteki ROM, samodzielny przed RetroArchem, rdzenie alternatyw",
    "[fast][server][emu]") {
    auto db = es::db::Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(es::db::migrate(*db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                .has_value());
    const auto systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json");
    REQUIRE(systems.has_value());
    const auto emus = load_emulators_dir(fs::path(ES_SERVER_DATA_DIR), *systems);
    REQUIRE(emus.has_value());
    REQUIRE(seed_catalogs(*db, *systems, *emus).has_value());

    CHECK(needed_items(*db, *emus).value().empty());  // pusta biblioteka: nic do pobrania

    REQUIRE(db->execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at) VALUES "
                        "(1, 'emu', 'ps2', 'A', 'a', 1, 1), (2, 'emu', 'nes', 'B', 'b', 1, 1), "
                        "(3, 'emu', 'snes', 'C', 'c', 1, 1)")
                .has_value());
    REQUIRE(db->execute("INSERT INTO rom_variants(id, game_id, system_id, name) VALUES "
                        "(1, 1, 'ps2', 'A'), (2, 2, 'nes', 'B'), (3, 3, 'snes', 'C')")
                .has_value());
    const auto items = needed_items(*db, *emus).value();
    const auto has = [&](const std::string& emu, const std::string& core) {
        return std::ranges::any_of(
            items, [&](const NeededItem& i) { return i.emulator_id == emu && i.core == core; });
    };
    CHECK(has("pcsx2", ""));          // PS2: samodzielny (NXT STANDALONE_PREF)
    CHECK(has("snes9x", ""));         // SNES: samodzielny przed rdzeniem
    CHECK(has("retroarch", ""));      // rdzenie są potrzebne
    CHECK(has("", "nestopia"));       // NES: rdzeń domyślny
    CHECK(has("", "snes9x"));         // alternatywa SNES dla wyboru na koncie
    CHECK_FALSE(has("dolphin", ""));  // brak gier GameCube/Wii
    CHECK_FALSE(has("mame", ""));
}
