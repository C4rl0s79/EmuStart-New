// DTO biblioteki (openapi `LibraryItem`, `LibraryPage`, parametry `getLibrary`).
#include "es/api/dto.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace es::api;

namespace {

LibraryItem item(std::int64_t id) {
    LibraryItem it;
    it.id = "gog:" + std::to_string(id);
    it.source = GameSource::emu;
    it.system_id = "snes";
    it.title = "Gra " + std::to_string(id);
    it.sort_title = "gra " + std::to_string(id);
    it.year = 1994;
    it.cover_sha256 = std::string(64, 'c');
    it.flags = {GameFlag::has_dlc, GameFlag::multi_disc};
    it.genres = {"Action", "Puzzle"};
    it.players = 4;
    it.developer = "Konami";
    it.regions = {"USA", "Europe"};
    it.size = 5'000'000'000;
    it.rev = 7;
    return it;
}

}  // namespace

TEST_CASE("DTO round-trip: LibraryPage z kursorem i bez", "[fast][dto][library]") {
    LibraryPage page;
    page.rev = 12;
    page.server_rev = 15;
    page.upserts = {item(1), item(2)};
    page.upserts[1].system_id.reset();
    page.upserts[1].year.reset();
    page.upserts[1].cover_sha256.reset();
    page.upserts[1].flags.clear();
    page.deletes = {"gog:5", "steam:9"};
    page.next_cursor = "d12";
    for (int i = 0; i < 2; ++i) {
        const std::string json = to_json(page);
        INFO(json);
        const auto parsed = parse_library_page(json);
        REQUIRE(parsed.has_value());
        CHECK(*parsed == page);
        page.next_cursor.reset();
    }
    CHECK(to_json(page).find("\"next_cursor\":null") != std::string::npos);
}

TEST_CASE("DTO LibraryPage: brak next_cursor, powtorzona flaga, zly rok i pusty tytul odrzucone",
          "[fast][dto][library]") {
    const std::string ok =
        R"({"rev":1,"server_rev":1,"reset":false,"upserts":[],"deletes":[],"next_cursor":null})";
    REQUIRE(parse_library_page(ok).has_value());
    CHECK(parse_library_page(R"({"rev":1,"server_rev":1,"reset":false,"upserts":[],"deletes":[]})")
              .error()
              .code == ErrorCode::validation_failed);
    const auto with_item = [](const std::string& fields) {
        return R"({"rev":1,"server_rev":1,"reset":false,"deletes":[],"next_cursor":null,"upserts":[{"id":"gog:1","source":"gog","rev":1,)" +
               fields + "}]}";
    };
    CHECK(parse_library_page(with_item(R"("title":"A","sort_title":"a")")).has_value());
    CHECK_FALSE(parse_library_page(with_item(R"("title":"","sort_title":"a")")).has_value());
    CHECK_FALSE(parse_library_page(with_item(R"("title":"A","sort_title":"a","year":1949)")).has_value());
    CHECK_FALSE(parse_library_page(with_item(R"("title":"A","sort_title":"a","flags":["has_dlc","has_dlc"])"))
                    .has_value());
    CHECK_FALSE(
        parse_library_page(with_item(R"("title":"A","sort_title":"a","system_id":"SNES")")).has_value());
    CHECK_FALSE(parse_library_page(with_item(R"("title":"A","sort_title":"a","extra":1)")).has_value());
}

// 5c-29: klucz gry = numer platformy; numer wewnętrzny serwera (liczba) nie przechodzi.
TEST_CASE("Klucz gry: gog/steam z numerem, reszta odrzucona", "[fast][dto][library]") {
    for (const char* ok :
         {"gog:1207666943", "steam:440", "gog:1", "gog:12345678901234567890", "emu:snes:0123456789abcdef"}) {
        INFO(ok);
        CHECK(valid_game_key(ok));
    }
    for (const char* bad : {"", "gog:", "gog:0", "gog:01", "gog:-1", "gog:1a", "GOG:1", "emu:snes:x",
                            "emu:10", "emu:SNES:0123456789abcdef", "emu::0123456789abcdef",
                            "emu:snes:0123456789abcdeF", "emu:snes:0123456789abcdef0", "epic:1", "1207666943",
                            "gog:123456789012345678901", " gog:1", "gog:1 "}) {
        INFO(bad);
        CHECK_FALSE(valid_game_key(bad));
    }
    const std::string base =
        R"({"rev":1,"server_rev":1,"reset":false,"upserts":[],"next_cursor":null,"deletes":)";
    CHECK(parse_library_page(base + R"(["gog:5"]})").has_value());
    CHECK_FALSE(parse_library_page(base + "[5]}").has_value());
    CHECK_FALSE(parse_library_page(base + R"(["5"]})").has_value());
}

TEST_CASE("Zapytanie /library: tryby, limity i bledy 400/422", "[fast][dto][library]") {
    CHECK(parse_library_query("").value() == LibraryQuery{});
    CHECK(parse_library_query("since=0").value().since == 0);
    CHECK(parse_library_query("limit=5000&since=42").value() == LibraryQuery{42, std::nullopt, 5000});
    CHECK(parse_library_query("cursor=s1-2").value().cursor == "s1-2");

    for (const char* bad :
         {"since=1&cursor=d1", "foo=1", "since=1&since=2", "since", "since=", "=1", "a&&b"}) {
        INFO(bad);
        CHECK(parse_library_query(bad).error().code == ErrorCode::bad_request);
    }
    for (const char* bad : {"limit=0", "limit=5001", "since=-1", "since=01", "since=9007199254740992",
                            "limit=1e3", "cursor=a%20b", "cursor=a.b"}) {
        INFO(bad);
        CHECK(parse_library_query(bad).error().code == ErrorCode::validation_failed);
    }
}

TEST_CASE("DTO round-trip: GameDetails pelne i minimalne, odrzucenia", "[fast][dto][games]") {
    GameDetails d;
    d.id = "gog:4";
    d.source = GameSource::gog;
    d.title = "Gra";
    d.sort_title = "gra";
    d.rev = 9;
    const auto minimal = parse_game_details(to_json(d));
    REQUIRE(minimal.has_value());
    CHECK(*minimal == d);

    d.system_id = "psx";
    d.year = 2001;
    d.ext = GameExt{"1207664663", 220};
    d.meta = GameMeta{"Studio", "Wydawca", std::vector<std::string>{"RPG"}, "2000-02-29", "SLUS-00001", 2};
    d.description =
        GameDescription{{{DescriptionBlockType::heading, {{"Nagłówek", true, false}}},
                         {DescriptionBlockType::paragraph, {{"a", false, false}, {"b", false, true}}}},
                        DescriptionSource::gog,
                        "pt-BR",
                        DescriptionRefState::resolved};
    d.languages = {"en", "pl"};
    d.media = {
        MediaRef{MediaKind::cover, std::string(64, 'a'), "image/webp", 600, 900, false, {MediaVariant::orig}},
        MediaRef{MediaKind::background,
                 std::string(64, 'b'),
                 "image/jpeg",
                 3840,
                 2160,
                 false,
                 {MediaVariant::orig, MediaVariant::w1920}}};
    d.variants = {RomVariant{.id = 7,
                             .package = "rom:7",
                             .name = "Gra (Europe) [T-Pl]",
                             .regions = {"Europe"},
                             .languages = {"en"},
                             .tags = {RomVariantTag::translation, RomVariantTag::beta},
                             .translation_lang = "pl",
                             .discs = 2,
                             .size = 5'000'000'000,
                             .verified = false,
                             .hidden = true,
                             .is_default = true}};
    CHECK(parse_game_details(to_json(d)).value() == d);  // `me.variant_id` = null
    d.variant_choice = 7;
    const std::string json = to_json(d);
    INFO(json);
    const auto full = parse_game_details(json);
    REQUIRE(full.has_value());
    CHECK(*full == d);

    const auto replace = [&](const std::string& from, const std::string& to) {
        std::string t = json;
        const auto at = t.find(from);
        REQUIRE(at != std::string::npos);
        return t.replace(at, from.size(), to);
    };
    CHECK_FALSE(parse_game_details(replace("\"rom:7\"", "\"gog:7\"")).has_value());
    CHECK_FALSE(parse_game_details(replace("[\"Europe\"]", "[\"E1\"]")).has_value());
    CHECK_FALSE(parse_game_details(replace("\"discs\":2,\"size\"", "\"discs\":17,\"size\"")).has_value());
    CHECK_FALSE(parse_game_details(replace("\"image/webp\"", "\"image/gif\"")).has_value());
    CHECK_FALSE(parse_game_details(replace("[\"orig\",\"w1920\"]", "[\"orig\",\"orig\"]")).has_value());
    CHECK_FALSE(parse_game_details(replace("\"w\":600", "\"w\":0")).has_value());
    CHECK(parse_media_query("").value() == MediaVariant::orig);
    CHECK(parse_media_query("v=w1920").value() == MediaVariant::w1920);
    CHECK(parse_media_query("v=w99").error().code == ErrorCode::validation_failed);
    CHECK(parse_media_query("x=1").error().code == ErrorCode::bad_request);
    CHECK(parse_media_query("v=orig&v=orig").error().code == ErrorCode::bad_request);
    CHECK_FALSE(parse_game_details(replace("2000-02-29", "2001-02-29")).has_value());
    CHECK_FALSE(parse_game_details(replace("\"pt-BR\"", "\"p\"")).has_value());
    CHECK_FALSE(
        parse_game_details(replace("\"spans\":[{\"t\":\"a\"}", "\"spans\":[{\"t\":\"\"}")).has_value());
    CHECK_FALSE(parse_game_details(replace("[\"en\",\"pl\"]", "[\"en\",\"en\"]")).has_value());
    CHECK_FALSE(parse_game_details(replace("\"steam_appid\":220", "\"steam_appid\":4294967296")).has_value());
    CHECK(parse_description_blocks("[]").value().empty());
    CHECK_FALSE(parse_description_blocks(R"([{"type":"paragraph","spans":[]}])").has_value());
    CHECK_FALSE(
        parse_description_blocks("[{\"type\":\"paragraph\",\"spans\":[{\"t\":\"a\\u0001\"}]}]").has_value());
}

TEST_CASE("DTO round-trip: MediaPlanPage i DeviceMediaReport, odrzucenia", "[fast][dto][media]") {
    MediaPlanPage page;
    MediaPlanItem it;
    it.game_id = "gog:3";
    it.kind = MediaKind::background;
    it.sha256 = std::string(64, 'a');
    it.sources = {MediaPlanSource{}, MediaPlanSource{MediaFetchSource::launchbox, "images/x-1.png"}};
    page.items.push_back(it);
    CHECK(parse_media_plan_page(to_json(page)).value() == page);
    page.items[0].sources = {MediaPlanSource{MediaFetchSource::igdb, "a"}};
    CHECK_FALSE(parse_media_plan_page(to_json(page)).has_value());  // pierwsze źródło musi być server
    page.items[0].sources = {MediaPlanSource{MediaFetchSource::server, "../http://x"}};
    CHECK_FALSE(parse_media_plan_page(to_json(page)).has_value());      // ref spoza wzorca
    CHECK_FALSE(parse_media_plan_page(R"({"items":[]})").has_value());  // brak next_cursor

    DeviceMediaReport rep;
    rep.items.push_back({"gog:3", MediaKind::cover, std::string(64, 'b'), MediaFetchSource::server});
    CHECK(parse_device_media_report(to_json(rep)).value() == rep);
    CHECK_FALSE(parse_device_media_report(R"({"items":[]})").has_value());
    rep.items[0].sha256 = "krotki";
    CHECK_FALSE(parse_device_media_report(to_json(rep)).has_value());

    CHECK(parse_media_plan_query("").value() == kDefaultMediaPlanItems);
    CHECK(parse_media_plan_query("limit=5000").value() == 5000);
    CHECK_FALSE(parse_media_plan_query("limit=0").has_value());
    CHECK_FALSE(parse_media_plan_query("limit=5001").has_value());
    CHECK_FALSE(parse_media_plan_query("cursor=a").has_value());
}

TEST_CASE("DTO round-trip: RuntimeResolution, RuntimeSet i wybor emulatora", "[fast][dto]") {
    RuntimeResolution r;
    r.game_id = "emu:snes:0123456789abcdef";
    r.system_id = "snes";
    r.variant_id = 7;
    r.rom = "rom:7";
    r.emulator = "emu:retroarch:nightly";
    r.core = "core:snes9x:nightly";
    r.bios = {"bios:all"};
    r.launch_profile.entry = "folder/Gra (Żółw).sfc";
    r.launch_profile.settings = {{"Main", "Key.x", "a b"}};
    r.launch_profile.save_key = "snes_0000000000000001";
    r.launch_profile.exts = {"sfc", "smc"};
    r.launch_profile.keyboard = true;
    r.options = {{{"retroarch", "snes9x", ReleaseChannel::nightly}, "RetroArch: Snes9x", true},
                 {{"snes9x", std::nullopt, ReleaseChannel::stable}, "Snes9x", false}};
    CHECK(parse_runtime_resolution(to_json(r)).value() == r);
    for (const char* bad : {"../x.sfc", "a//b", "/a", "C:/a", "a\\b", ""}) {
        auto x = r;
        x.launch_profile.entry = bad;
        CHECK_FALSE(parse_runtime_resolution(to_json(x)).has_value());
    }

    RuntimeSet set;
    set.items = {{"bios:all", PackageKind::bios_set, std::string(64, 'a'), 5, {}, 0},
                 {"core:snes9x:nightly", PackageKind::emu_core, std::string(64, 'b'), 9, {"snes"}, 3}};
    CHECK(parse_runtime_set(to_json(set)).value().items == set.items);

    CHECK_FALSE(parse_emulator_choice_request(R"({"choice":null})")->choice.has_value());
    CHECK(parse_emulator_choice_request(to_json(EmulatorChoiceRequest{r.options[0].choice}))->choice ==
          r.options[0].choice);
    CHECK_FALSE(parse_emulator_choice_request("{}").has_value());
    CHECK_FALSE(
        parse_emulator_choice_request(R"({"choice":{"emulator":"../x","channel":"stable"}})").has_value());
}

TEST_CASE("DTO 7-7c: serie gier i serie nadrzedne - round-trip i odrzucenia", "[fast][dto][media]") {
    using Names = std::vector<std::string>;
    GameSeriesPage page;
    page.rev = 3;
    page.items.push_back({"gog:3", Names{"Pok\xC3\xA9mon", "Druga"}, {"Nintendo"}, -86400, false});
    page.items.push_back({"series:Baldur's Gate", Names{"Forgotten Realms"}, {}, 0, false});
    page.items.push_back({"steam:4", Names{}, {}, 0, true});       // gracz: bez serii
    page.items.push_back({"steam:5", std::nullopt, {}, 0, true});  // poprawka cofnięta
    CHECK(parse_game_series_page(to_json(page)).value() == page);

    const auto accepts = [](const GameSeries& g) {
        return parse_game_series_report(to_json(GameSeriesReport{{g}})).has_value();
    };
    CHECK(accepts({"gog:3", Names{"Yakuza"}, {}, 1, false}));
    CHECK_FALSE(accepts({"sys:snes", Names{"Yakuza"}, {}, 1, false}));
    CHECK_FALSE(accepts({"series:", Names{"Yakuza"}, {}, 1, false}));
    CHECK_FALSE(accepts({"series:Yakuza", Names{"Yakuza"}, {}, 1, false}));
    CHECK_FALSE(accepts({"series:Yakuza", Names{}, {"Sega"}, 1, false}));
    CHECK_FALSE(accepts({"gog:3", Names{"a\nb"}, {}, 1, false}));
    CHECK_FALSE(accepts({"gog:3", Names{""}, {}, 1, false}));
    CHECK_FALSE(accepts({"gog:3", Names{std::string(257, 'a')}, {}, 1, false}));
    CHECK_FALSE(accepts({"gog:3", Names(9, "a"), {}, 1, false}));
    CHECK_FALSE(accepts({"gog:3", Names(4, std::string(200, 'a')), {}, 1, false}));
    CHECK_FALSE(accepts({"gog:3", Names{"a"}, {}, 100'000'000'001, false}));
    GameSeriesPage full;  // najwięcej bajtów, z podwojeniem przez ucieczki JSON
    full.items.assign(500,
                      {"gog:3", Names(8, std::string(49, '"')), Names(8, std::string(49, '"')), 0, true});
    CHECK(to_json(full).size() < kMaxResponseBody);
    CHECK(parse_game_series_page(to_json(full)).has_value());
    CHECK_FALSE(parse_game_series_report(R"({"items":[]})").has_value());
    GameSeriesReport report{std::vector<GameSeries>(100, full.items.front())};
    CHECK(parse_game_series_report(to_json(report)).has_value());
    report.items.push_back(full.items.front());
    CHECK_FALSE(parse_game_series_report(to_json(report)).has_value());
}

TEST_CASE("DTO 8-58: pytanie o gry Steam", "[fast][dto]") {
    const DescriptionCandidates found{"Gra", true, {{7, "Zażółć", 1991}, {8, "Bez roku", {}}}};
    CHECK(parse_description_candidates(to_json(found)).value() == found);
    CHECK(parse_description_query(to_json(DescriptionQuery{""})).has_value());
    CHECK_FALSE(parse_description_query(to_json(DescriptionQuery{std::string(257, 'a')})).has_value());
    CHECK(parse_description_match(to_json(DescriptionMatch{"Gra", 7})).value() == DescriptionMatch{"Gra", 7});
    CHECK(parse_description_match(R"({"title":""})").has_value());
    CHECK_FALSE(parse_description_match(R"({"title":"","id":7})").has_value());
    CHECK_FALSE(parse_description_match(R"({"title":"Gra","id":0})").has_value());
    for (const ReleaseFix& fix :
         {ReleaseFix{true, {}}, ReleaseFix{false, {}}, ReleaseFix{false, "emu:snes:0123456789abcdef"}}) {
        CHECK(parse_release_fix(to_json(fix)).value() == fix);
    }
    CHECK_FALSE(parse_release_fix(R"({"automatic":true,"main":"emu:snes:0123456789abcdef"})").has_value());
    CHECK_FALSE(parse_release_fix(R"({"automatic":false,"main":"../x"})").has_value());
    CHECK_FALSE(parse_release_fix("{}").has_value());
    const SeriesLookup ask{{{"steam:7", "Zażółć"}}};
    CHECK(parse_series_lookup(to_json(ask)).value() == ask);
    CHECK_FALSE(parse_series_lookup(R"({"games":[]})").has_value());
    CHECK_FALSE(parse_series_lookup(to_json(SeriesLookup{{{"gog:7", "Gra"}}})).has_value());
    CHECK_FALSE(parse_series_lookup(to_json(SeriesLookup{{{"steam:7", ""}}})).has_value());
    CHECK_FALSE(parse_series_lookup(to_json(SeriesLookup{{{"steam:7\"", "Gra"}}})).has_value());
    CHECK_FALSE(
        parse_series_lookup(to_json(SeriesLookup{std::vector<SeriesLookup::Game>(101, {"steam:7", "Gra"})}))
            .has_value());
}

TEST_CASE("DTO 6c-1: zapisy gier - round-trip i odrzucenia", "[fast][dto][saves]") {
    const std::string sha(64, 'a');
    const SaveBundleKey key{"pcsx2", "_", 2, SaveKind::states};
    const SaveList list{{{key, {{7, 1000, "Sal\xC3\xB3n", 2, 30}}}}};
    CHECK(parse_save_list(to_json(list)).value() == list);
    CHECK(parse_save_list(to_json(SaveList{{}, {3, 5}})).value().active == SaveSlot{3, 5});
    CHECK(parse_save_slot(to_json(SaveSlot{4, 1})).value() == SaveSlot{4, 1});
    CHECK_FALSE(parse_save_slot(R"({"slot":5,"at":1})").has_value());
    CHECK_FALSE(parse_save_list(to_json(SaveList{{{key, {}}}})).has_value());
    const SaveCommitResult result{0, {sha}};
    CHECK(parse_save_commit_result(to_json(result)).value() == result);

    const auto accepts = [&](std::vector<SaveFile> files, SaveBundleKey k) {
        return parse_save_commit(to_json(SaveCommit{std::move(k), 3, std::move(files)})).has_value();
    };
    const SaveFile good{"karty/gra.ps2", kSaveChunk + 1, 5, {sha, sha}};
    const SaveCommit commit{key, 3, {good, {"pusty.srm", 0, 5, {}}}};
    CHECK(parse_save_commit(to_json(commit)).value() == commit);
    CHECK(parse_save_files(to_json(SaveFiles{commit.files})).value().files == commit.files);
    CHECK(accepts({}, key));
    CHECK_FALSE(accepts({}, {"pcsx2", "_", 2, SaveKind::saves}));  // pusty folder nie kasuje zapisów
    CHECK_FALSE(accepts({good}, {"pcsx2", "_", 5, SaveKind::saves}));
    CHECK_FALSE(accepts({good}, {"PCSX2", "_", 1, SaveKind::saves}));
    for (const char* name : {"../x", "/x", "a//b", "C:/x", "a\\b", "", "x\ny", "a.", "a ", "a./b", "a /b"}) {
        INFO(name);
        CHECK_FALSE(accepts({{name, 1, 5, {sha}}}, key));
    }
    CHECK_FALSE(accepts({{"a", 1, 5, {sha}}, {"A/b", 1, 5, {sha}}}, key));
    CHECK_FALSE(accepts({{"a", 1, 5, {}}}, key));
    CHECK_FALSE(accepts({{"a", 1, 5, {sha, sha}}}, key));
    CHECK_FALSE(accepts({{"a", 1, 5, {sha}}, {"A", 1, 5, {sha}}}, key));
    CHECK_FALSE(
        accepts({{"a", kMaxSaveBundle, 5, std::vector<std::string>(256, sha)}, {"b", 1, 5, {sha}}}, key));
}

TEST_CASE("DTO 8-6: ilustracje serii - round-trip i odrzucenia", "[fast][dto][media]") {
    const std::string id(64, 'a');
    const SeriesArtList list{{{"Pok\xC3\xA9mon", id}, {"Saga", id}}};
    CHECK(parse_series_art_list(to_json(list)).value() == list);
    CHECK(parse_series_art_list(to_json(SeriesArtList{})).has_value());
    CHECK_FALSE(parse_series_art_list(to_json(SeriesArtList{{{"Saga", "../x"}}})).has_value());
    CHECK_FALSE(parse_series_art_list(to_json(SeriesArtList{{{"", id}}})).has_value());
    SeriesArtList full;
    full.items.assign(kMaxSeriesArt, {std::string(kMaxSeriesArtName, 'a'), id});
    CHECK(to_json(full).size() < kMaxResponseBody);
    CHECK(parse_series_art_list(to_json(full)).has_value());
    full.items.push_back(full.items.front());
    CHECK_FALSE(parse_series_art_list(to_json(full)).has_value());
}

TEST_CASE("DTO 7-3: wybor grafik - round-trip i odrzucenia", "[fast][dto][media]") {
    ArtChoicePage page;
    page.rev = 12;
    page.more = true;
    page.items.push_back({"gog:3", MediaKind::hero, true, ArtProvider::iidb, "a/b.webp", true});
    page.items.push_back({"sys:snes", MediaKind::logo, false, std::nullopt, "", false});
    CHECK(parse_art_choice_page(to_json(page)).value() == page);

    const auto accepts = [](const ArtChoice& c) {
        return parse_art_choice_report(to_json(ArtChoiceReport{{c}})).has_value();
    };
    ArtChoice c{"gog:3",
                MediaKind::cover,
                false,
                ArtProvider::libretro,
                "Nintendo - SNES/Named_Boxarts/Pok\xC3\xA9mon, The (USA).png",
                false};
    CHECK(accepts(c));
    for (const char* bad : {"", "/x", "a/../b", "https://x/y", "a?b", "a#b", "a%2e", "a\\b", "a\nb"}) {
        c.ref = bad;
        INFO(bad);
        CHECK_FALSE(accepts(c));
    }
    c.ref = "x";
    c.kind = MediaKind::screenshot;  // zrzut nie jest rodzajem do wyboru
    CHECK_FALSE(accepts(c));
    c.kind = MediaKind::logo;
    c.target = "sys:../x";
    CHECK_FALSE(accepts(c));
    CHECK_FALSE(parse_art_choice_report(R"({"items":[]})").has_value());
    CHECK_FALSE(
        parse_art_choice_report(
            R"({"items":[{"target":"gog:3","kind":"logo","animated":false,"manual":false,"ref":"x"}]})")
            .has_value());  // ref bez dostawcy

    CHECK(parse_since_query("").value() == 0);
    CHECK(parse_since_query("since=7").value() == 7);
    CHECK_FALSE(parse_since_query("since=-1").has_value());
    CHECK_FALSE(parse_since_query("limit=1").has_value());
}

TEST_CASE("DTO 7-7b: kolekcje - round-trip i odrzucenia", "[fast][dto]") {
    CollectionPage page{{{"Na wiecz\xC3\xB3r", "gog:3", true}, {"RPG", "steam:4", false}}, 7, true};
    CHECK(parse_collection_page(to_json(page)).value() == page);
    const auto accepts = [](const std::string& name, const std::string& game) {
        return parse_collection_report(to_json(CollectionReport{{{name, game, true}}})).has_value();
    };
    std::string longest;
    for (int i = 0; i < 120; ++i) {
        longest += "\xC3\xB3";
    }
    CHECK(accepts(longest, "gog:3"));
    CHECK_FALSE(accepts(longest + "a", "gog:3"));
    CHECK_FALSE(accepts("", "gog:3"));
    CHECK_FALSE(accepts(" RPG", "gog:3"));
    CHECK_FALSE(accepts("a\nb", "gog:3"));
    CHECK_FALSE(accepts("RPG", "sys:snes"));
    CHECK_FALSE(parse_collection_report(R"({"items":[]})").has_value());
    CollectionReport report{std::vector<CollectionEntry>(kMaxCollectionReport, page.items.front())};
    CHECK(parse_collection_report(to_json(report)).has_value());
    report.items.push_back(page.items.front());
    CHECK_FALSE(parse_collection_report(to_json(report)).has_value());
}

TEST_CASE("DTO 8-11: wydania jednej gry", "[fast][dto]") {
    const ReleasePage page{{{"gog:1", "gog:2", "Sand II"}}, 11, true};
    CHECK(parse_release_page(to_json(page)).value() == page);
    CHECK(parse_release_page(R"({"items":[{"id":"gog:1","main":"gog:2","title":"x"}],"rev":1,"more":false})")
              .has_value());
    CHECK_FALSE(
        parse_release_page(R"({"items":[{"id":"gog:1","main":"x y","title":"x"}],"rev":1,"more":false})")
            .has_value());
    CHECK_FALSE(
        parse_release_page(R"({"items":[{"id":"gog:1","title":"x"}],"rev":1,"more":false})").has_value());
}

TEST_CASE("8-32: clean_text przepuszcza tylko to, co przyjmie parser", "[fast][dto][library]") {
    CHECK(es::api::clean_text("Za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87") == "Za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87");
    CHECK(es::api::clean_text("a\xE2\x80\x8E"
                              "b\xC2\xAD\n\x7F"
                              "c") == "abc");    // U+200E, U+00AD
    CHECK(es::api::clean_text("a\xC3") == "a");  // ucięte
    CHECK(es::api::clean_text("a\xFF"
                              "b\xC0\xAF"
                              "c\xED\xA0\x80"
                              "d") == "abcd");  // zły UTF-8
    CHECK(es::api::clean_text(std::string(300, 'x')).size() == 256);
    CHECK(es::api::clean_text("\xEF\xBB\xBF").empty());
}

TEST_CASE("DTO paczki kluczy: zapis tam i z powrotem, granice", "[fast][dto][vault]") {
    SecretVault v;
    v.vault_id = std::string(32, 'a');
    v.revision = 5;
    v.salt = std::string(22, 'A');
    v.wrapped_dek = {std::string(16, 'A'), std::string(43, 'A'), std::string(22, 'A')};
    v.payload = {std::string(16, 'A'), std::string(kMaxVaultData, 'A'), std::string(22, 'A')};
    CHECK(parse_secret_vault(to_json(v)).value() == v);

    const auto refused = [&](auto change) {
        SecretVault bad = v;
        change(bad);
        return !parse_secret_vault(to_json(bad)).has_value();
    };
    CHECK(refused([](SecretVault& b) { b.payload.ciphertext += 'A'; }));
    CHECK(refused([](SecretVault& b) { b.payload.ciphertext.clear(); }));
    CHECK(refused([](SecretVault& b) { b.payload.nonce = std::string(15, 'A'); }));
    CHECK(refused([](SecretVault& b) { b.payload.tag = std::string(22, '='); }));
    CHECK(refused([](SecretVault& b) { b.wrapped_dek.ciphertext += 'A'; }));
    CHECK(refused([](SecretVault& b) { b.salt.pop_back(); }));
    CHECK(refused([](SecretVault& b) { b.vault_id = "x"; }));
    CHECK(refused([](SecretVault& b) { b.revision = 0; }));
    CHECK(refused([](SecretVault& b) { b.memory_kib = 65535; }));
    CHECK(refused([](SecretVault& b) { b.memory_kib = 262145; }));
    CHECK(refused([](SecretVault& b) { b.iterations = 2; }));
    CHECK(refused([](SecretVault& b) { b.iterations = 11; }));
    CHECK(refused([](SecretVault& b) { b.parallelism = 0; }));
    CHECK(refused([](SecretVault& b) { b.parallelism = 9; }));
    std::string other = to_json(v);
    other.replace(other.find("argon2id"), 8, "argon2ii");
    CHECK_FALSE(parse_secret_vault(other));
    other = to_json(v);
    other.replace(other.find("\"format_version\":1"), 18, "\"format_version\":2");
    CHECK_FALSE(parse_secret_vault(other));

    SecretVaultReset reset{"haslo-testowe-1", std::string(32, 'b')};
    CHECK(parse_secret_vault_reset(to_json(reset)).value() == reset);
    reset.vault_id = "x";
    CHECK_FALSE(parse_secret_vault_reset(to_json(reset)));
}
