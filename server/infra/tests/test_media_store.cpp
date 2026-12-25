// Magazyn grafik (T-66, ADR 0020): tylko wynik ponownego kodowania, nazwy plików z hasha, kontrola przy
// odczycie.
#include "temp_dir.hpp"

#include "es/crypto/hex.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/media_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

using namespace es::srv::infra;
namespace api = es::api;
namespace crypto = es::crypto;
namespace fs = std::filesystem;

namespace {

Database migrated() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

ReencodedImage image(const std::string& source, std::string orig_bytes) {
    ReencodedImage img;
    img.source_sha256 = crypto::sha256(source);
    img.mime = "image/webp";
    img.w = 600;
    img.h = 900;
    img.variants.push_back(ReencodedVariant{api::MediaVariant::orig, {orig_bytes.begin(), orig_bytes.end()}});
    return img;
}

es::srv::domain::Id add_game(Database& db) {
    LibraryStore lib(db);
    es::srv::domain::Game g;
    g.title = "Gra";
    g.sort_title = "gra";
    return lib.save_game(g, "7").value().id;  // klucz gog:7
}

}  // namespace

TEST_CASE("MediaStore: zapis, deduplikacja po hashu zrodla, odczyt wariantu", "[fast][media]") {
    const testing::TempDir dir;
    Database db = migrated();
    MediaStore store(dir.path() / "media", db);
    ReencodedImage img = image("zrodlo-1", "webp-orig");
    img.variants.push_back(ReencodedVariant{api::MediaVariant::w1920, {'w', '1'}});
    const auto id = store.add(img).value();
    CHECK(store.add(img).value() == id);  // ten sam obraz źródłowy

    const auto file = store.find(img.source_sha256, api::MediaVariant::orig).value();
    REQUIRE(file.has_value());
    CHECK(file->mime == "image/webp");
    CHECK(file->sha256 == crypto::sha256(std::string("webp-orig")));
    // Nazwa pliku wyłącznie z hasha bajtów wariantu.
    const std::string hex = crypto::to_hex(file->sha256);
    CHECK(file->path == dir.path() / "media" / hex.substr(0, 2) / hex.substr(2, 2) / (hex + ".webp"));
    CHECK(store.read(*file).value() == "webp-orig");
    CHECK(store.find(img.source_sha256, api::MediaVariant::w1920).value().has_value());
    CHECK_FALSE(store.find(img.source_sha256, api::MediaVariant::w3840).value().has_value());
    CHECK_FALSE(store.find(crypto::sha256(std::string("inne")), api::MediaVariant::orig).value().has_value());
}

TEST_CASE("MediaStore: plik zmieniony na dysku nie jest serwowany", "[fast][media]") {
    const testing::TempDir dir;
    Database db = migrated();
    MediaStore store(dir.path() / "media", db);
    const ReencodedImage img = image("zrodlo", "oryginal");
    REQUIRE(store.add(img).has_value());
    const auto file = store.find(img.source_sha256, api::MediaVariant::orig).value().value();
    {
        std::ofstream out(file.path, std::ios::binary | std::ios::trunc);
        out << "podmieniony";
    }
    CHECK(store.read(file).error().code == MediaErrc::io_error);
    fs::remove(file.path);
    CHECK(store.read(file).error().code == MediaErrc::io_error);
}

TEST_CASE("MediaStore: odrzucenie bez orig, zlego typu i wymiarow; brak wiersza bez pliku", "[fast][media]") {
    const testing::TempDir dir;
    Database db = migrated();
    MediaStore store(dir.path() / "media", db);
    ReencodedImage no_orig = image("a", "x");
    no_orig.variants[0].variant = api::MediaVariant::w1920;
    CHECK(store.add(no_orig).error().code == MediaErrc::invalid);
    ReencodedImage gif = image("b", "x");
    gif.mime = "image/gif";
    CHECK(store.add(gif).error().code == MediaErrc::invalid);
    ReencodedImage huge = image("c", "x");
    huge.w = 20000;
    CHECK(store.add(huge).error().code == MediaErrc::invalid);
    ReencodedImage empty = image("d", "");
    CHECK(store.add(empty).error().code == MediaErrc::invalid);
    // Powtórzony wariant: pliki mogą zostać, ale żaden wiersz `media` nie powstaje.
    ReencodedImage twice = image("e", "x");
    twice.variants.push_back(twice.variants[0]);
    CHECK_FALSE(store.add(twice).has_value());
    CHECK_FALSE(store.find(twice.source_sha256, api::MediaVariant::orig).value().has_value());
}

TEST_CASE("MediaStore: grafiki gry - domyslna pierwsza, jedna domyslna na rodzaj", "[fast][media]") {
    const testing::TempDir dir;
    Database db = migrated();
    MediaStore store(dir.path() / "media", db);
    const auto game = add_game(db);
    ReencodedImage bg = image("tlo", "tlo-orig");
    bg.w = 3840;
    bg.h = 2160;
    bg.variants.push_back(ReencodedVariant{api::MediaVariant::w1920, {'1'}});
    const auto cover1 = store.add(image("okladka-1", "c1")).value();
    const auto cover2 = store.add(image("okladka-2", "c2")).value();
    const auto background = store.add(bg).value();
    REQUIRE(store.link(game, api::MediaKind::cover, cover1, api::MediaSource::launchbox, true).has_value());
    REQUIRE(
        store.link(game, api::MediaKind::background, background, api::MediaSource::gog, false).has_value());
    REQUIRE(store.link(game, api::MediaKind::cover, cover2, api::MediaSource::manual, true).has_value());

    const auto refs = store.game_media(game).value();
    REQUIRE(refs.size() == 3);
    CHECK(refs[0].kind == api::MediaKind::cover);
    CHECK(refs[0].sha256 == crypto::to_hex(crypto::sha256(std::string("okladka-2"))));
    CHECK(refs[1].sha256 == crypto::to_hex(crypto::sha256(std::string("tlo"))));
    CHECK(refs[1].variants == std::vector{api::MediaVariant::orig, api::MediaVariant::w1920});
    CHECK(refs[2].sha256 == crypto::to_hex(crypto::sha256(std::string("okladka-1"))));
    CHECK(store.game_media(9999).value().empty());
}

TEST_CASE("MediaStore: plan grafik urzadzenia - wybor konta, raport, zmiana grafiki", "[fast][media]") {
    const testing::TempDir dir;
    Database db = migrated();
    MediaStore store(dir.path() / "media", db);
    REQUIRE(
        db.execute("INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'ala', 'x', 'user', 0)")
            .has_value());
    REQUIRE(db.execute(
                  "INSERT INTO devices(id, user_id, name, state, created_at) VALUES(5, 1, 'pc', 'active', 0)")
                .has_value());
    const auto game = add_game(db);
    const auto cover = store.add(image("okladka", "c")).value();
    const auto other = store.add(image("inna", "i")).value();
    const auto shot = store.add(image("zrzut", "s")).value();
    REQUIRE(store.link(game, api::MediaKind::cover, cover, api::MediaSource::gog, true).has_value());
    REQUIRE(store.link(game, api::MediaKind::cover, other, api::MediaSource::launchbox, false).has_value());
    REQUIRE(store.link(game, api::MediaKind::screenshot, shot, api::MediaSource::gog, true).has_value());

    auto page = store.plan(1, 5, 100).value();
    REQUIRE(page.items.size() == 1);  // zrzuty poza lokalną kopią
    CHECK(page.items[0].game_id == "gog:7");
    CHECK(page.items[0].kind == api::MediaKind::cover);
    CHECK(page.items[0].sha256 == crypto::to_hex(crypto::sha256(std::string("okladka"))));
    CHECK(page.items[0].variant == api::MediaVariant::orig);
    REQUIRE(page.items[0].sources.size() == 1);
    CHECK(page.items[0].sources[0].type == api::MediaFetchSource::server);
    CHECK_FALSE(page.next_cursor.has_value());

    api::DeviceMediaReport rep;
    rep.items.push_back(
        {"gog:7", api::MediaKind::cover, page.items[0].sha256, api::MediaFetchSource::server});
    REQUIRE(store.report(5, rep, 1000).has_value());
    CHECK(store.plan(1, 5, 100).value().items.empty());  // urządzenie już ma

    // Wybór konta zmienia grafikę: plan znowu ją zawiera.
    REQUIRE(game == 1);
    REQUIRE(other == 2);
    REQUIRE(
        db.execute("INSERT INTO user_media_choice(user_id, game_id, kind, media_id) VALUES(1, 1, 'cover', 2)")
            .has_value());
    page = store.plan(1, 5, 100).value();
    REQUIRE(page.items.size() == 1);
    CHECK(page.items[0].sha256 == crypto::to_hex(crypto::sha256(std::string("inna"))));
    CHECK(store.plan(1, 5, 0).value().items.empty());
    rep.items[0].sha256 = "zly";
    CHECK_FALSE(store.report(5, rep, 1000).has_value());
}

TEST_CASE("MediaStore 7-3: wybor grafik - wspolny i konta, cofniecie, strony, rosnacy rev", "[fast][media]") {
    const testing::TempDir dir;
    auto db = Database::open_memory().value();
    REQUIRE(migrate(db, server_migrations()).has_value());
    MediaStore store(dir.path() / "media", db);
    REQUIRE(db.execute(
                  "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'ala', 'x', 'user', 0), "
                  "(2, 'ola', 'x', 'user', 0)")
                .has_value());
    (void)add_game(db);  // gog:7
    REQUIRE(db.execute("INSERT INTO systems(id, name) VALUES('snes', 'SNES')").has_value());
    REQUIRE(db.execute("WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i < 2499) "
                       "INSERT INTO systems(id, name) SELECT 's' || i, 'x' FROM n")
                .has_value());
    using P = api::ArtProvider;
    const api::ArtChoice shared{"gog:7", api::MediaKind::cover, false, P::steamgriddb, "grid/1.png", false};
    const api::ArtChoice mine{"gog:7", api::MediaKind::cover, false, P::iidb, "a/2.webp", true};
    const api::ArtChoice platform{"sys:snes", api::MediaKind::logo, true, P::igdb, "x", false};
    const api::ArtChoice unknown{"gog:999", api::MediaKind::logo, false, P::igdb, "x", false};
    const api::ArtChoice no_system{"sys:zmyslona", api::MediaKind::logo, false, P::igdb, "x", false};
    REQUIRE(store.save_art_choices(1, {{shared, mine, platform, unknown, no_system}}).has_value());

    const auto ala = store.art_choices(1, 0).value();
    CHECK(ala.items == std::vector{shared, mine, platform});  // nieznana gra i platforma pominięte
    CHECK_FALSE(ala.more);
    CHECK(store.art_choices(2, 0).value().items ==
          std::vector{shared, platform});  // cudzy ręczny niewidoczny

    REQUIRE(store.save_art_choices(1, {{shared}}).has_value());  // to samo: bez zmiany
    CHECK(store.art_choices(1, ala.rev).value().items.empty());
    CHECK(store.art_choices(1, ala.rev).value().rev == ala.rev);

    api::ArtChoice undo = mine;
    undo.provider.reset();
    undo.ref.clear();
    REQUIRE(store.save_art_choices(1, {{undo}}).has_value());
    const auto after = store.art_choices(1, ala.rev).value();
    CHECK(after.items == std::vector{undo});

    // Usunięcie konta z najnowszym wpisem: następna zmiana ma nadal większy numer niż wszystkie wydane.
    REQUIRE(db.execute("DELETE FROM users WHERE id = 1").has_value());
    api::ArtChoice next = shared;
    next.ref = "grid/3.png";
    REQUIRE(store.save_art_choices(2, {{next}}).has_value());
    CHECK(store.art_choices(2, after.rev).value().items == std::vector{next});

    for (int part = 0; part < 5; ++part) {
        api::ArtChoiceReport many;
        for (int i = 0; i < 500; ++i) {
            many.items.push_back({"sys:s" + std::to_string((part * 500) + i), api::MediaKind::logo, false,
                                  P::iidb, "r", false});
        }
        REQUIRE(store.save_art_choices(2, many).has_value());
    }
    auto page = store.art_choices(2, 0).value();
    CHECK(page.more);
    std::size_t total = page.items.size();
    while (page.more) {
        page = store.art_choices(2, page.rev).value();
        total += page.items.size();
    }
    CHECK(total == 2502);
}

TEST_CASE("7-7c: serie - wspolna i poprawka konta, nadrzedne, nieznana gra pominieta, stronami",
          "[fast][media]") {
    const testing::TempDir dir;
    auto db = Database::open_memory().value();
    REQUIRE(migrate(db, server_migrations()).has_value());
    MediaStore store(dir.path() / "media", db);
    REQUIRE(db.execute(
                  "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'ala', 'x', 'user', 0), "
                  "(2, 'ola', 'x', 'user', 0)")
                .has_value());
    (void)add_game(db);  // gog:7
    using Names = std::vector<std::string>;
    const api::GameSeries shared{"gog:7", Names{"Baldur's Gate", "Bhaal"}, {"Forgotten Realms"}, 100, false};
    const api::GameSeries world{"series:Forgotten Realms", Names{"Dungeons & Dragons"}, {}, 0, false};
    api::GameSeries mine{"gog:7", Names{"Moja"}, {}, 100, true};
    REQUIRE(
        store.save_series(1, {{shared, world, mine, {"gog:999", Names{"Obca"}, {}, 0, false}}}).has_value());

    const auto ala = store.series(1, 0).value();
    CHECK(ala.items == std::vector{shared, world, mine});
    CHECK(store.series(2, 0).value().items == std::vector{shared, world});
    REQUIRE(store.save_series(1, {{shared, world, mine}}).has_value());  // to samo: bez zmiany
    CHECK(store.series(1, ala.rev).value().items.empty());

    mine.series = Names{};  // bez serii to co innego niż poprawka cofnięta
    REQUIRE(store.save_series(1, {{mine}}).has_value());
    CHECK(store.series(1, ala.rev).value().items == std::vector{mine});
    mine.series.reset();
    REQUIRE(store.save_series(1, {{mine}}).has_value());
    CHECK(store.series(1, ala.rev).value().items == std::vector{mine});

    REQUIRE(db.execute("DELETE FROM users WHERE id = 1").has_value());
    CHECK(store.series(1, 0).value().items == std::vector{shared, world});

    REQUIRE(db.execute("WITH RECURSIVE n(i) AS (SELECT 0 UNION ALL SELECT i + 1 FROM n WHERE i < 19998) "
                       "INSERT INTO game_series(user_id, target, series, grps, released) "
                       "SELECT 0, 'series:x' || i, '[]', '[]', 0 FROM n")
                .has_value());
    // Limit wspólnych serii: najdawniejsze ustępują nowym; gry i serie konta mają osobne miejsce.
    const api::GameSeries known{"series:x1", Names{"Nowa"}, {}, 0, false};
    const api::GameSeries own{"series:Nowa", Names{}, {}, 0, true};
    const api::GameSeries fresh{"series:Nowa", Names{}, {}, 0, false};
    REQUIRE(store.save_series(2, {{fresh, known, own}}).has_value());
    CHECK(store.series(2, 20'004).value().items == std::vector{fresh, known, own});
    CHECK(db.query_text("SELECT count(*) FROM game_series WHERE user_id = 0 AND target LIKE 'series:%'")
              .value() == "19902");
    const auto first = store.series(2, 0).value();
    CHECK(first.items.size() == api::kMaxSeriesPage);
    REQUIRE(first.more);
    CHECK_FALSE(store.series(2, 19'900).value().more);
}

TEST_CASE("Ustawienia gracza: kazde konto swoje, limit cofa caly zapis", "[fast][media]") {
    auto db = Database::open_memory().value();
    REQUIRE(migrate(db, server_migrations()).has_value());
    const testing::TempDir dir;
    MediaStore store(dir.path() / "media", db);
    REQUIRE(db.execute(
                  "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'ala', 'x', 'user', 0), "
                  "(2, 'ola', 'x', 'user', 0)")
                .has_value());
    CHECK(store.save_settings(1, {{{"library.sort", "new"}, {"look.animations", "0"}}}).value());
    CHECK(store.save_settings(1, {{{"library.sort", "old"}}}).value());
    CHECK(store.settings(1).value().items ==
          std::vector<api::AccountSetting>{{"library.sort", "old"}, {"look.animations", "0"}});
    CHECK(store.settings(2).value().items.empty());
    const std::string big(api::kMaxAccountSettingValue, 'x');
    CHECK(store.save_settings(1, {{{"a", big}, {"b", big}}}).value());
    CHECK_FALSE(store.save_settings(1, {{{"library.sort", "title"}, {"c", big}}}).value());
    CHECK(store.settings(1).value().items.size() == 4);
    CHECK(db.query_text("SELECT value FROM user_settings WHERE key = 'library.sort'").value() == "old");
    REQUIRE(db.execute("DELETE FROM users WHERE id = 1").has_value());
    CHECK(store.settings(1).value().items.empty());
}

TEST_CASE("Kolekcje: zmiany z urzadzen lacza sie po wpisie, kazde konto swoje", "[fast][media]") {
    auto db = Database::open_memory().value();
    REQUIRE(migrate(db, server_migrations()).has_value());
    const testing::TempDir dir;
    MediaStore store(dir.path() / "media", db);
    REQUIRE(db.execute(
                  "INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'ala', 'x', 'user', 0), "
                  "(2, 'ola', 'x', 'user', 0)")
                .has_value());
    const api::CollectionEntry a{"Na wieczór", "gog:1", true};
    const api::CollectionEntry b{"Na wieczór", "gog:2", true};
    REQUIRE(store.save_collections(1, {{a}}).has_value());
    REQUIRE(store.save_collections(1, {{b}}).has_value());  // drugie urządzenie nie kasuje pierwszego
    const auto first = store.collections(1, 0).value();
    CHECK(first.items == std::vector{a, b});
    CHECK_FALSE(first.more);
    CHECK(store.collections(2, 0).value().items.empty());

    REQUIRE(store.save_collections(1, {{a}}).has_value());  // to samo: bez zmiany
    CHECK(store.collections(1, first.rev).value().items.empty());
    const api::CollectionEntry gone{"Na wieczór", "gog:1", false};
    REQUIRE(store.save_collections(1, {{gone}}).has_value());
    CHECK(store.collections(1, first.rev).value().items == std::vector{gone});

    // Limit liczy tylko niepuste kolekcje: opróżnienie jednej robi miejsce na nową.
    REQUIRE(db.execute(
                  "WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 500) INSERT INTO "
                  "user_collections(user_id, name, game, member) SELECT 1, 'K' || i, 'gog:9', 1 FROM n")
                .has_value());
    const auto has_new = [&] {
        return db.query_text("SELECT count(*) FROM user_collections WHERE name = 'Nowa'").value();
    };
    REQUIRE(store.save_collections(1, {{{"Nowa", "gog:1", true}}}).has_value());
    CHECK(has_new() == "0");
    REQUIRE(store.save_collections(1, {{{"K1", "gog:9", false}, {"Nowa", "gog:2", false}}}).has_value());
    CHECK(has_new() == "0");
    REQUIRE(
        store.save_collections(1, {{{"K1", "gog:9", false}, {"Na wieczór", "gog:2", false}}}).has_value());
    REQUIRE(store.save_collections(1, {{{"Nowa", "gog:1", true}}}).has_value());
    CHECK(has_new() == "1");

    REQUIRE(db.execute("DELETE FROM users WHERE id = 1").has_value());
    CHECK(db.query_text("SELECT count(*) FROM user_collections").value() == "0");
}
