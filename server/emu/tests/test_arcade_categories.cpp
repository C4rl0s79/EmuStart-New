#include "emu_fixture.hpp"

#include "es/api/enums.hpp"
#include "es/srv/emu/arcade_categories.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

namespace {

struct TempDir {
    std::filesystem::path path;
    TempDir() {
        path = std::filesystem::temp_directory_path() / "es_test_arcade_categories";
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void write_text(const std::filesystem::path& p, std::string_view text) {
    std::ofstream out(p, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

}  // namespace

TEST_CASE("ArcadeCategories: wczytuje catver.ini i mature.ini oraz aktualizuje flagi i gatunki",
          "[fast][arcade_categories]") {
    TempDir tmp;
    write_text(tmp.path / "CatVer.ini",
               "[FOLDER_SETTINGS]\nRootFolderIcon mame\n\n[Category]\n"
               "sf2=Fighter / Versus\n"
               "100lions=Slot Machine / Video Slot\n"
               "100in1rg=Game Console / Home Mahjong\n"
               "quizgame=Quiz / Japanese\n"
               "pc10=System / BIOS\n"
               "erotic=Puzzle / Match * Mature *\n"
               "\n[VerAdded]\nsf2=0.1\n");
    write_text(tmp.path / "mature.ini", "[FOLDER_SETTINGS]\n\n[ROOT_FOLDER]\nadult2\n");

    const auto cats = es::srv::emu::load_arcade_categories(tmp.path);
    REQUIRE_FALSE(cats.signature.empty());
    CHECK(cats.sets.at("sf2").genre == "Fighting");
    CHECK(cats.sets.at("sf2").flags == 0);
    CHECK((cats.sets.at("100lions").flags & es::api::mask_bit(es::api::GameFlag::casino)) != 0);
    CHECK((cats.sets.at("100in1rg").flags & es::api::mask_bit(es::api::GameFlag::mahjong)) != 0);
    CHECK((cats.sets.at("100in1rg").flags & es::api::mask_bit(es::api::GameFlag::non_arcade)) != 0);
    CHECK((cats.sets.at("quizgame").flags & es::api::mask_bit(es::api::GameFlag::quiz)) != 0);
    CHECK(cats.sets.at("quizgame").genre == "Quiz & Trivia");
    CHECK((cats.sets.at("pc10").flags & es::api::mask_bit(es::api::GameFlag::non_arcade)) != 0);
    CHECK((cats.sets.at("erotic").flags & es::api::mask_bit(es::api::GameFlag::mature)) != 0);
    CHECK(cats.sets.at("erotic").genre == "Puzzle");
    CHECK((cats.sets.at("adult2").flags & es::api::mask_bit(es::api::GameFlag::mature)) != 0);

    es::srv::emu::test::Fixture f;
    es::db::Database* db = &f.db;
    REQUIRE(
        db->execute(
              "INSERT INTO games(id, source, system_id, title, sort_title, flags, rev, updated_at, deleted) "
              "VALUES "
              "(1, 'emu', 'mame', 'Street Fighter II', 'street fighter ii', 16, 1, 1, 0), "
              "(2, 'emu', 'mame', '100 Lions', '100 lions', 0, 1, 1, 0), "
              "(3, 'emu', 'mame', 'Adult 2', 'adult 2', 0, 1, 1, 0)")
            .has_value());
    REQUIRE(db->execute("INSERT INTO game_ext_ids(game_id, source, ext_id) VALUES "
                        "(1, 'emu', 'sf2'), (2, 'emu', '100lions'), (3, 'emu', 'adult2')")
                .has_value());
    REQUIRE(
        db->execute("INSERT INTO game_meta(game_id, genres_json) VALUES (1, '[\"Action\"]')").has_value());

    REQUIRE(es::srv::emu::apply_arcade_categories(*db, cats));

    // Gra 1 zachowuje istniejącą flagę (16 = multi_variant) i istniejący gatunek ["Action"].
    auto q1 = db->prepare(
        "SELECT flags, (SELECT genres_json FROM game_meta WHERE game_id = 1) FROM games WHERE id = 1");
    REQUIRE(q1.has_value());
    REQUIRE(q1->step().value());
    CHECK(q1->column_int(0) == 16);
    CHECK(q1->column_text(1) == "[\"Action\"]");

    // Gra 2 dostaje flagę casino.
    auto q2 = db->prepare("SELECT flags FROM games WHERE id = 2");
    REQUIRE(q2.has_value());
    REQUIRE(q2->step().value());
    CHECK(q2->column_int(0) == static_cast<std::int64_t>(es::api::mask_bit(es::api::GameFlag::casino)));

    // Gra 3 dostaje flagę mature.
    auto q3 = db->prepare("SELECT flags FROM games WHERE id = 3");
    REQUIRE(q3.has_value());
    REQUIRE(q3->step().value());
    CHECK(q3->column_int(0) == static_cast<std::int64_t>(es::api::mask_bit(es::api::GameFlag::mature)));

    // Usunięcie plików czyści flagi kategorii MAME, ale zachowuje pozostałe flagi.
    REQUIRE(es::srv::emu::apply_arcade_categories(*db, es::srv::emu::ArcadeCategories{}));
    auto q2b = db->prepare("SELECT flags FROM games WHERE id = 2");
    REQUIRE(q2b.has_value());
    REQUIRE(q2b->step().value());
    CHECK(q2b->column_int(0) == 0);
}
