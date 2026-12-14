// Wybór i scalanie jednostek (§6) oraz P9: przypadki `DiffManifests` z GogGui
// (tests/test_archive.py:1206-1335) przeniesione na SHA-256 i bez SFC (§7). Pominięte, bo nie dotyczą modelu
// EsManifest: SFC (test_sfc_*), MD5 pliku tylko po jednej stronie (SHA-256 pliku jest zawsze), chunk zgubiony
// z archiwum (to stan magazynu serwera, nie diff instalacji).
#include "support.hpp"

#include "es/manifest/plan.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::manifest;
using namespace es::manifest::testing;
using es::api::FileFlag;
using es::api::UnitKind;

namespace {

IndexUnit unit(std::string key, std::vector<std::string> langs = {}, std::optional<std::string> product = {},
               std::optional<std::string> os = {}) {
    IndexUnit u;
    u.key = std::move(key);
    u.kind = UnitKind::depot;
    u.languages = std::move(langs);
    u.product_id = std::move(product);
    u.os = std::move(os);
    return u;
}

EsIndex game_index(std::vector<IndexUnit> units) {
    EsIndex x;
    x.package_kind = es::api::PackageKind::gog_game;
    x.package_id = "gog:100";
    x.install_dir = "Gra";
    x.units = std::move(units);
    return x;
}

std::vector<std::string> keys(const std::vector<IndexUnit>& units) {
    std::vector<std::string> out;
    for (const IndexUnit& u : units) {
        out.push_back(u.key);
    }
    return out;
}

std::vector<std::string> paths(const std::vector<FilePlan>& list) {
    std::vector<std::string> out;
    for (const FilePlan& fp : list) {
        out.push_back(fp.target.path);
    }
    return out;
}

}  // namespace

TEST_CASE("Wybor jednostek: jezyki, DLC i system", "[fast][plan][select]") {
    const EsIndex x = game_index({unit("base", {}, "100"), unit("base-en", {"en-US"}, "100"),
                                  unit("base-pl", {"pl-PL"}, "100"), unit("dlc-200", {}, "200"),
                                  unit("dlc-300", {}, "300"), unit("mac", {}, "100", "osx")});
    const Selection s{{"PL-pl"}, "pl-PL", {"300"}};
    CHECK(keys(select_units(x, s)) == std::vector<std::string>{"base", "base-pl", "dlc-300"});
    const Selection none{{"de-DE"}, "de-DE", {}};
    CHECK(keys(select_units(x, none)) == std::vector<std::string>{"base"});
}

TEST_CASE("Scalanie: priorytety kolizji sciezek", "[fast][plan][merge]") {
    const EsIndex x =
        game_index({unit("a-base", {}, "100"), unit("b-en", {"en-US"}, "100"), unit("c-pl", {"pl-PL"}, "100"),
                    unit("d-dlc300", {}, "300"), unit("e-dlc25", {}, "25")});
    const Selection s{{"en-US", "pl-PL"}, "pl-PL", {"300", "25"}};
    const auto m = [](std::string content, std::string key) {
        return manifest_of({file_of("data/text.txt", {std::move(content)})}, std::move(key));
    };
    // Baza bez języka < język dodatkowy < język główny.
    auto r = merge_units(
        x, s,
        {{x.units[0], m("base", "a-base")}, {x.units[1], m("en", "b-en")}, {x.units[2], m("pl", "c-pl")}});
    REQUIRE(r.has_value());
    CHECK(r->files[0].sha256 == sha("pl"));
    CHECK(r->unit.key == "install");
    // DLC wygrywa z bazą, a DLC o większym product_id (liczbowo, 300 > 25) z mniejszym.
    r = merge_units(x, s,
                    {{x.units[2], m("pl", "c-pl")},
                     {x.units[3], m("dlc300", "d-dlc300")},
                     {x.units[4], m("dlc25", "e-dlc25")}});
    REQUIRE(r.has_value());
    CHECK(r->files[0].sha256 == sha("dlc300"));
    // Kolejność wejścia nie ma znaczenia.
    const auto r2 = merge_units(x, s,
                                {{x.units[4], m("dlc25", "e-dlc25")},
                                 {x.units[3], m("dlc300", "d-dlc300")},
                                 {x.units[2], m("pl", "c-pl")}});
    REQUIRE(r2.has_value());
    CHECK(serialize(*r2) == serialize(*r));
}

TEST_CASE("Scalanie 5c-15: depoty jednego DLC w kilku jezykach - glowny, potem kolejnosc wyboru",
          "[fast][plan][merge]") {
    const EsIndex x = game_index(
        {unit("25:de", {"de-DE"}, "25"), unit("25:en", {"en-US"}, "25"), unit("25:pl", {"pl-PL"}, "25")});
    const auto m = [](std::string content, std::string key) {
        return manifest_of({file_of("goggame-25.info", {std::move(content)})}, std::move(key));
    };
    const std::vector<std::pair<IndexUnit, EsManifest>> units{
        {x.units[0], m("de", "25:de")}, {x.units[1], m("en", "25:en")}, {x.units[2], m("pl", "25:pl")}};
    auto r = merge_units(x, Selection{{"pl-PL", "en-US", "de-DE"}, "pl-PL", {"25"}}, units);
    REQUIRE(r.has_value());
    CHECK(r->files[0].sha256 == sha("pl"));
    // Bez języka głównego w depotach: wygrywa wcześniejszy w wyborze (en przed de).
    r = merge_units(x, Selection{{"pl-PL", "en-US", "de-DE"}, "pl-PL", {"25"}}, {units[0], units[1]});
    REQUIRE(r.has_value());
    CHECK(r->files[0].sha256 == sha("en"));
    r = merge_units(x, Selection{{"pl-PL", "de-DE", "en-US"}, "pl-PL", {"25"}}, {units[0], units[1]});
    REQUIRE(r.has_value());
    CHECK(r->files[0].sha256 == sha("de"));
}

TEST_CASE("Scalanie: rowny priorytet i rozna tresc to ambiguous_path, ta sama tresc nie",
          "[fast][plan][merge]") {
    const EsIndex x = game_index({unit("a", {}, "100"), unit("b", {}, "100")});
    const Selection s{{}, "", {}};
    const auto r = merge_units(x, s,
                               {{x.units[0], manifest_of({file_of("x.txt", {"1"})}, "a")},
                                {x.units[1], manifest_of({file_of("X.TXT", {"2"})}, "b")}});
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ManifestErrc::ambiguous_path);
    const auto same = merge_units(x, s,
                                  {{x.units[0], manifest_of({file_of("x.txt", {"1"})}, "a")},
                                   {x.units[1], manifest_of({file_of("x.txt", {"1"})}, "b")}});
    REQUIRE(same.has_value());
    CHECK(same->files.size() == 1);
}

TEST_CASE("Jezyki wykluczajace sie 5c-16: ten sam plik z rozna trescia w depotach dwoch jezykow",
          "[fast][plan][merge]") {
    const auto u = [](std::string key, std::vector<std::string> langs, std::vector<File> files) {
        return std::pair{unit(key, std::move(langs), "100"), manifest_of(std::move(files), key)};
    };
    // Wiedźmin 3: pliki mowy osobne dla każdego języka; `goggame-*.info` różni się zawsze, nie liczy się.
    CHECK_FALSE(languages_exclusive(
        {u("pl", {"pl-PL"}, {file_of("content/pl.w3speech", {"pl"}), file_of("goggame-100.info", {"pl"})}),
         u("en", {"en-US"}, {file_of("content/en.w3speech", {"en"}), file_of("GOGGAME-100.info", {"en"})})}));
    // Ten sam plik, ta sama treść: nie wyklucza.
    CHECK_FALSE(languages_exclusive({u("pl", {"pl-PL"}, {file_of("data/a.pak", {"x"})}),
                                     u("en", {"en-US"}, {file_of("data/a.pak", {"x"})})}));
    // NWN Diamond: `chitin.key` w każdym języku inny — tylko jeden język naraz.
    CHECK(languages_exclusive({u("de", {"de"}, {file_of("chitin.key", {"de"})}),
                               u("en", {"en"}, {file_of("CHITIN.KEY", {"en"})})}));
    // Depot wszystkich języków i baza bez języka nie są porównywane.
    CHECK_FALSE(languages_exclusive({u("all", {"de", "en"}, {file_of("chitin.key", {"x"})}),
                                     u("base", {}, {file_of("chitin.key", {"y"})}),
                                     u("en", {"en"}, {file_of("chitin.key", {"en"})})}));
}

// ------------------------------------------------------------------------------------------------ P9
TEST_CASE("P9 test_unchanged_file", "[fast][plan][p9]") {
    const EsManifest a = manifest_of({file_of("bin/game.exe", {"a", "b"})});
    const Plan p = diff(a, manifest_of({file_of("bin/game.exe", {"a", "b"})}));
    CHECK(p.add.empty());
    CHECK(p.replace.empty());
    CHECK(p.remove.empty());
    CHECK(p.download_bytes == 0);
}

TEST_CASE("P9 test_path_key_is_normalised_and_case_insensitive", "[fast][plan][p9]") {
    // GogGui normalizował `\` i wiodący `/`; u nas ścieżki są już kanoniczne, a zmiana wielkości liter
    // to wyłącznie rename_case (P8).
    const Plan p =
        diff(manifest_of({file_of("Bin/Game.EXE", {"a"})}), manifest_of({file_of("bin/game.exe", {"a"})}));
    CHECK(p.add.empty());
    CHECK(p.remove.empty());
    CHECK(p.replace.empty());
    REQUIRE(p.rename_case.size() == 1);
    CHECK(p.rename_case[0] == RenameCase{"Bin/Game.EXE", "bin/game.exe"});
}

TEST_CASE("P9 test_partially_changed_file", "[fast][plan][p9]") {
    const std::string c100(100, 'c');
    const std::string a100(100, 'a');
    const std::string x100(100, 'x');
    const std::string b100(100, 'b');
    const Plan p = diff(manifest_of({file_of("data.pak", {a100, b100, c100})}),
                        manifest_of({file_of("data.pak", {a100, x100, c100})}));
    REQUIRE(p.replace.size() == 1);
    const auto& chunks = p.replace[0].chunks;
    CHECK(std::ranges::count_if(chunks, [](const ChunkPlan& c) { return c.local.has_value(); }) == 2);
    CHECK(p.download_set.size() == 1);
    CHECK(p.download_bytes == 100);
    CHECK(p.reuse_bytes == 200);
}

TEST_CASE("P9 test_added_file", "[fast][plan][p9]") {
    const std::string n1(100, '1');
    const std::string n2(100, '2');
    const Plan p = diff(manifest_of({file_of("a.txt", {"a"})}),
                        manifest_of({file_of("a.txt", {"a"}), file_of("new.dat", {n1, n2})}));
    CHECK(paths(p.add) == std::vector<std::string>{"new.dat"});
    CHECK(p.download_set.size() == 2);
    CHECK(p.download_bytes == 200);
}

TEST_CASE("P9 test_removed_file", "[fast][plan][p9]") {
    const Plan p = diff(manifest_of({file_of("a.txt", {"a"}), file_of("old.dat", {"o"})}),
                        manifest_of({file_of("a.txt", {"a"})}));
    CHECK(p.remove == std::vector<std::string>{"old.dat"});
    CHECK(p.download_bytes == 0);
}

TEST_CASE("P9 test_only_chunk_order_changed", "[fast][plan][p9]") {
    const Plan p =
        diff(manifest_of({file_of("x.bin", {"aa", "bb"})}), manifest_of({file_of("x.bin", {"bb", "aa"})}));
    REQUIRE(p.replace.size() == 1);
    CHECK(p.download_set.empty());  // te same chunki w innej kolejności: nic do pobrania
    CHECK(p.reuse_bytes == 4);
}

TEST_CASE("P9 test_empty_manifests i test_missing_manifest", "[fast][plan][p9]") {
    const Plan fresh = diff(empty_manifest(), manifest_of({file_of("a", {"a"})}));
    CHECK(paths(fresh.add) == std::vector<std::string>{"a"});
    const Plan nothing = diff(empty_manifest(), empty_manifest());
    CHECK(nothing.add.empty());
    CHECK(nothing.download_bytes == 0);
}

TEST_CASE("P9 test_chunk_shared_by_several_files_downloads_once", "[fast][plan][p9]") {
    const std::string s100(100, 'S');
    const std::string t100(100, 'T');
    const Plan p = diff(empty_manifest(), manifest_of({file_of("one.dat", {s100}), file_of("two.dat", {s100}),
                                                       file_of("three.dat", {s100, t100})}));
    CHECK(p.add.size() == 3);
    CHECK(p.download_set.size() == 2);
    CHECK(p.download_bytes == 200);
}

TEST_CASE("P9 test_have_sees_chunk_from_another_game", "[fast][plan][p9]") {
    const EsManifest old = manifest_of({file_of("data.pak", {"a"})});
    const EsManifest neu = manifest_of({file_of("data.pak", {"a", "FROM-OTHER"})});
    LocalIndex other = local_index_of(old);
    other.emplace(sha("FROM-OTHER"), LocalSource{"../inna-gra/x.pak", 0});
    const Plan with_other = diff(old, neu, &other);
    CHECK(with_other.download_set.empty());
    const Plan default_local = diff(old, neu);
    CHECK(default_local.download_set.size() == 1);
}

TEST_CASE("P9 test_duplicate_path_reported", "[fast][plan][p9]") {
    // GogGui zgłaszał problem w wyniku diff; u nas taki manifest w ogóle nie powstaje (§5).
    const auto m = make_manifest(Unit{UnitKind::depot, "u"}, {file_of("a", {"a"}), file_of("A", {"b"})});
    REQUIRE_FALSE(m.has_value());
    CHECK(m.error().code == ManifestErrc::duplicate_path);
}

TEST_CASE("P9 test_inputs_not_modified", "[fast][plan][p9]") {
    const EsManifest old = manifest_of({file_of("a", {"a"})});
    const EsManifest neu = manifest_of({file_of("a", {"b"}), file_of("c", {"c"})});
    const std::string before = serialize(old) + serialize(neu);
    (void)diff(old, neu);
    CHECK(serialize(old) + serialize(neu) == before);
}

TEST_CASE("Diff: pliki keep nie sa nadpisywane ani usuwane", "[fast][plan]") {
    const EsManifest old = manifest_of(
        {file_of("save.cfg", {"moje"}, {FileFlag::keep}), file_of("user.ini", {"u"}, {FileFlag::keep})});
    const EsManifest neu = manifest_of({file_of("save.cfg", {"domyslne"}, {FileFlag::keep})});
    const Plan p = diff(old, neu);
    CHECK(p.replace.empty());
    CHECK(p.remove.empty());
}
