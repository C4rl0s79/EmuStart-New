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
    return lib.save_game(g).value().id;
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
