#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/net/public_https.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/emu_check.hpp"
#include "es/srv/emu/release_source.hpp"
#include "es/srv/emu/release_verifier.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <random>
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
    CHECK_FALSE(has("", "capsimg"));  // bez Amigi
    // Wybrany w panelu pobiera się obok domyślnego z katalogu (8-31).
    REQUIRE(db->execute("INSERT INTO system_defaults(system_id, choice_key, priority) "
                        "VALUES('nes', 'emu:dolphin', 99)")
                .has_value());
    CHECK(needed_items(*db, *emus).value().size() == items.size());
    REQUIRE(db->execute("INSERT INTO system_choice VALUES('nes', 'emu:dolphin')").has_value());
    CHECK(needed_items(*db, *emus).value().size() == items.size() + 1);
    REQUIRE(db->execute("INSERT INTO rom_variants(id, game_id, system_id, name) VALUES (4, 1, 'amiga', 'D')")
                .has_value());
    // 8-74: brakuje, dopóki choć jedna pozycja nie ma pakietu ani pobranego wydania.
    CHECK_FALSE(any_item_missing(*db, {}).value());
    CHECK(any_item_missing(*db, items).value());
    for (const NeededItem& i : items) {
        CHECK(any_item_missing(*db, {i}).value());
        const std::string id = i.core.empty() ? "emu:" + i.emulator_id : "core:" + i.core;
        if (i.emulator_id == "pcsx2") {  // czeka na zgodę administratora
            REQUIRE(db->execute("INSERT INTO emulator_releases(emulator_id, channel, version, sha256, "
                                "verified_by, state) VALUES('pcsx2', 'stable', '1', zeroblob(32), "
                                "'tofu_pinned', 'pending_approval')")
                        .has_value());
        } else {
            auto pkg = db->prepare(
                "INSERT INTO packages(id, kind, title) VALUES(?1 || ':nightly', "
                "?2, 'x')");
            REQUIRE((pkg && pkg->bind_text(1, id) &&
                     pkg->bind_text(2, i.core.empty() ? "emulator" : "emu_core")));
            REQUIRE(pkg->step().has_value());
            auto ver = db->prepare(
                "INSERT INTO package_versions(package_id, index_sha256, state, created_at) "
                "VALUES(?1 || ':nightly', randomblob(32), 'current', 1)");
            REQUIRE((ver && ver->bind_text(1, id)));
            REQUIRE(ver->step().has_value());
        }
        CHECK_FALSE(any_item_missing(*db, {i}).value());
    }
    CHECK_FALSE(any_item_missing(*db, items).value());

    const auto amiga = needed_items(*db, *emus).value();
    CHECK(std::ranges::contains(amiga, std::string("capsimg"), &NeededItem::core));
}

TEST_CASE(
    "6b-8b: check_item - pobranie, skrot zgodny z digest, wpis wydania, druga kontrola bez zmian, rdzen",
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
    const fs::path dir =
        fs::temp_directory_path() / ("es_emu_check_" + std::to_string(std::random_device{}()));

    const std::string payload = "paczka duckstation";
    const auto sha = es::crypto::sha256(payload);
    std::string digest_hex;
    for (const auto b : sha) {
        static constexpr char kH[] = "0123456789abcdef";
        digest_hex += kH[b >> 4U];
        digest_hex += kH[b & 15U];
    }
    std::map<std::string, std::string> pages;
    std::map<std::string, int> hits;
    const std::string asset_url = "https://github.com/stenzek/duckstation/releases/download/v1/x.zip";
    const auto api_body = [&](const std::string& digest) {
        return R"({"tag_name":"v1","draft":false,"prerelease":false,"assets":[{"name":)"
               R"("duckstation-windows-x64-release.zip","browser_download_url":")" +
               asset_url + R"(","digest":"sha256:)" + digest + R"("}]})";
    };
    pages["https://api.github.com/repos/stenzek/duckstation/releases/latest"] = api_body(digest_hex);
    EmuNet net;
    net.send = [&](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
        ++hits[r.url];
        es::net::Response res;
        if (r.method == boost::beast::http::verb::head) {
            res.result(200);
            res.set(boost::beast::http::field::last_modified, "Tue, 22 Dec 2026 06:38:04 GMT");
            return res;
        }
        const auto it = pages.find(r.url);
        res.result(it == pages.end() ? 404 : 200);
        res.body() = it == pages.end() ? "" : it->second;
        return res;
    };
    net.send_to_file = [&](const es::net::PublicRequest& r, const fs::path& file,
                           std::uint64_t) -> es::net::NetResult<es::net::Response> {
        ++hits[r.url];
        std::ofstream(file, std::ios::binary) << payload;
        es::net::Response res;
        res.result(200);
        return res;
    };
    const NeededItem duck{"duckstation", {}, {"psx"}};
    const auto first = check_item(*db, *emus, net, dir, duck, 1000);
    REQUIRE(first.has_value());
    CHECK(first->version == "v1");
    CHECK(first->outcome == "nowe wydanie, zatwierdzone");  // pierwsza wersja (6b-8c)
    CHECK(hits[asset_url] == 1);
    auto row =
        db->prepare("SELECT version, verified_by FROM emulator_releases WHERE emulator_id = 'duckstation'");
    REQUIRE(row.has_value());
    REQUIRE(row->step().value());
    CHECK(row->column_text(0) == "v1");
    CHECK(row->column_text(1) == "github_digest");

    const auto again = check_item(*db, *emus, net, dir, duck, 2000);
    REQUIRE(again.has_value());
    CHECK(again->outcome == "bez zmian");
    CHECK(hits[asset_url] == 1);  // bez drugiego pobrania

    pages["https://api.github.com/repos/stenzek/duckstation/releases/latest"] =
        api_body(std::string(64, '0'))
            .replace(api_body("").find("\"tag_name\":\"v1\""), 14, "\"tag_name\":\"v2\"");
    CHECK_FALSE(check_item(*db, *emus, net, dir, duck, 3000).has_value());  // skrót ≠ digest

    const auto core = check_item(*db, *emus, net, dir, NeededItem{{}, "snes9x", {"snes"}}, 4000);
    REQUIRE(core.has_value());
    CHECK(core->item == "core:snes9x");
    CHECK(core->version == "nightly-20261222");
    CHECK(core->outcome == "pobrany");

    std::error_code ec;
    fs::remove_all(dir, ec);
}

// Prawdziwi wydawcy (atrapy nie wykryły, że HEAD z dużym `Content-Length` jest odrzucany); poza CI.
TEST_CASE("6b-15: najnowsze wydanie kazdego emulatora i rdzenia z prawdziwej sieci", "[.live]") {
    const fs::path data(ES_SERVER_DATA_DIR);
    const auto systems = load_systems_file(data / "systems.json").value();
    const auto catalog = load_emulators_dir(data, systems).value();
    es::net::PublicHttpsOptions o;
    for (const std::string_view h : emu_allowed_hosts()) {
        o.allowed_hosts.emplace_back(h);
    }
    es::net::PublicHttpsClient client(std::move(o));
    EmuNet net;
    net.send = [&](const es::net::PublicRequest& r) { return client.send(r); };
    for (const EmulatorDef& e : catalog.emulators) {
        const auto r = latest_release(net, &e, {});
        INFO(e.id << ": " << (r ? r->version : r.error()));
        CHECK(r.has_value());
    }
    for (const CoreDef& c : catalog.cores) {
        const auto r = latest_release(net, nullptr, c.name);
        INFO(c.name << ": " << (r ? r->version : r.error()));
        CHECK(r.has_value());
    }
}
