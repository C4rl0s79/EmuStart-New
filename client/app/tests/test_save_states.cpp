// 6c-3: stany gry na dysku: numery, slot, kosz i start od wybranego stanu.
#include "server_fixture.hpp"

#include "es/cli/app/emu_session.hpp"
#include "es/cli/app/save_states.hpp"

#include <chrono>
#include <fstream>
#include <iterator>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

void put(const fs::path& file, const std::string& text, int minute = 0) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
    fs::last_write_time(
        file, std::chrono::clock_cast<std::chrono::file_clock>(
                  std::chrono::sys_days{std::chrono::year{2026} / 12 / 1} + std::chrono::minutes(minute)));
}

std::string text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

TEST_CASE("6c-3: zmiana numeru i kopia do slotu nigdy nie nadpisuja stanu", "[fast][client]") {
    const Dir tmp;
    const fs::path dir = tmp.path / "states";
    const fs::path other = tmp.path / "slot2";
    put(dir / "gra.state", "zero", 1);
    put(dir / "gra.state.png", "obraz");
    put(dir / "gra.state3", "trzy", 2);
    put(dir / "gra.state.auto", "auto", 3);
    const auto states = app::list_states(dir);
    REQUIRE(states.size() == 3);  // miniatura nie jest stanem
    CHECK(states[0].name == "gra.state.auto");
    CHECK_FALSE(states[0].number);
    CHECK(states[2].picture.filename() == "gra.state.png");

    CHECK_FALSE(app::renumber_state(dir, "gra.state", 3).has_value());
    CHECK(text(dir / "gra.state3") == "trzy");
    REQUIRE(app::renumber_state(dir, "gra.state", 5).has_value());
    CHECK(text(dir / "gra.state5") == "zero");
    CHECK(text(dir / "gra.state5.png") == "obraz");
    CHECK_FALSE(fs::exists(dir / "gra.state"));
    CHECK(app::free_state_numbers(dir, "gra.state3").front() == 0);

    put(other / "gra.state3", "cudzy");
    REQUIRE(app::copy_state(dir, "gra.state3", other, false).has_value());
    CHECK(text(other / "gra.state3") == "cudzy");
    CHECK(text(other / "gra.state4") == "trzy");
    REQUIRE(app::copy_state(dir, "gra.state5", other, true).has_value());
    CHECK_FALSE(fs::exists(dir / "gra.state5"));
    CHECK(text(other / "gra.state5.png") == "obraz");
    CHECK_FALSE(app::copy_state(dir, "../slot2/gra.state3", dir, true).has_value());  // tylko z listy
}

TEST_CASE("6c-3: stan z kosza wraca, takze gdy numer jest juz zajety", "[fast][client]") {
    const Dir tmp;
    const fs::path dir = tmp.path / "states";
    const fs::path trash = tmp.path / "kosz";
    put(dir / "gra.state1", "stary");
    REQUIRE(app::trash_state(dir, "gra.state1", trash).has_value());
    CHECK(app::list_states(dir).empty());
    put(dir / "gra.state1", "nowy");
    const auto kept = app::list_trash(trash);
    REQUIRE(kept.size() == 1);
    REQUIRE(app::restore_state(trash, kept[0].name, dir).has_value());
    CHECK(text(dir / "gra.state1") == "nowy");
    CHECK(text(dir / "gra.state2") == "stary");
    CHECK(app::list_trash(trash).empty());

    // Autozapis jest jeden: z kosza wraca w zamian za obecny.
    put(dir / "gra.state.auto", "dawny");
    REQUIRE(app::trash_state(dir, "gra.state.auto", trash).has_value());
    put(dir / "gra.state.auto", "obecny");
    REQUIRE(app::restore_state(trash, app::list_trash(trash).at(0).name, dir).has_value());
    CHECK(text(dir / "gra.state.auto") == "dawny");
    REQUIRE(app::list_trash(trash).size() == 1);
    REQUIRE(app::restore_state(trash, app::list_trash(trash)[0].name, dir).has_value());
    CHECK(text(dir / "gra.state.auto") == "obecny");
}

TEST_CASE("6c-3b: obrazek obok stanu albo w jego srodku", "[fast][client]") {
    const Dir tmp;
    const std::string png = "\x89PNG\r\n\x1a\nobraz";
    put(tmp.path / "gra.state.auto", "stan", 5);
    put(tmp.path / "gra.state.auto.png", png);
    put(tmp.path / "SLUS-1 (AB).resume.p2s", "PK pamiec Screenshot.png" + png, 4);
    put(tmp.path / "SLUS-1 (AB).01.p2s", "PK bez obrazka", 3);
    put(tmp.path / "SLUS-2_1.sav", "DUCC naglowek", 2);
    put(tmp.path / "gra.state2", "stan", 1);
    const auto states = app::list_states(tmp.path);
    REQUIRE(states.size() == 5);
    CHECK(app::picture_bytes(states[0].picture) == png);
    CHECK(app::picture_bytes(states[1].picture) == png);
    CHECK(app::picture_bytes(states[2].picture).empty());
    CHECK(app::picture_bytes(states[3].picture) == "DUCC naglowek");
    CHECK(app::picture_bytes(states[4].picture).empty());
    const auto policy = app::default_emu_policy("retroarch");
    CHECK(policy.at("savestate_auto_save") == "true");
    CHECK(policy.at("savestate_auto_load") == "false");
}

TEST_CASE("6c-3: wybrany stan wczytuje sie jako autozapis, a autozapis gracza wraca", "[fast][client]") {
    const Dir tmp;
    const fs::path& dir = tmp.path;
    const fs::path live = dir / "gra.state.auto";
    put(dir / "gra.state2", "wybrany", 1);
    put(live, "gracza", 2);
    REQUIRE(app::begin_chosen_state(dir, "gra.state2").has_value());
    CHECK(text(live) == "wybrany");
    REQUIRE(app::end_chosen_state(dir).has_value());
    CHECK(text(live) == "gracza");
    CHECK(text(dir / "gra.state2") == "wybrany");

    // Gra zapisała własny autozapis: ten zostaje.
    REQUIRE(app::begin_chosen_state(dir, "gra.state2").has_value());
    put(live, "z tej gry", 9);
    REQUIRE(app::end_chosen_state(dir).has_value());
    CHECK(text(live) == "z tej gry");

    // Program zamknięty w trakcie: następny start najpierw przywraca.
    REQUIRE(app::begin_chosen_state(dir, "gra.state2").has_value());
    REQUIRE(app::begin_chosen_state(dir, "gra.state2").has_value());
    REQUIRE(app::end_chosen_state(dir).has_value());
    CHECK(text(live) == "z tej gry");

    fs::remove(live);
    REQUIRE(app::begin_chosen_state(dir, "gra.state2").has_value());
    REQUIRE(app::end_chosen_state(dir).has_value());
    CHECK_FALSE(fs::exists(live));
    CHECK_FALSE(app::begin_chosen_state(dir, "gra.srm").has_value());
}

TEST_CASE("8-69: Zapisz i wyjdz pamieta stan Dolphina do nastepnego uruchomienia", "[fast][client]") {
    const Dir d;
    const auto states = d.path / "states";
    fs::create_directories(states);
    CHECK_FALSE(app::newest_dolphin_state(states).has_value());
    CHECK_FALSE(app::resume_state(d.path).has_value());
    put(states / "GALE01.s01", "stary", 1);
    put(states / "GALE01.s02", "nowy", 5);
    put(states / "lastState.sav", "inny", 9);
    put(states / "GALE01.s02123.tmp", "polowa", 9);
    const auto newest = app::newest_dolphin_state(states);
    REQUIRE(newest.has_value());
    CHECK(newest->name == "GALE01.s02");
    REQUIRE(app::set_resume_state(d.path, newest->name).has_value());
    CHECK(app::resume_state(d.path) == "GALE01.s02");
    fs::remove(states / "GALE01.s02");  // usunięty na innym komputerze
    CHECK_FALSE(app::resume_state(d.path).has_value());
    // Znak przychodzi z zapisami z serwera: tylko nazwa stanu, nigdy ścieżka.
    put(d.path / "obcy.s01", "x", 1);
    for (const char* bad : {"../obcy.s01", "..\\obcy.s01", "gra.exe", ".s01", ""}) {
        put(d.path / "wznowienie.txt", bad, 1);
        CHECK_FALSE(app::resume_state(d.path).has_value());
    }
    REQUIRE(app::set_resume_state(d.path, {}).has_value());
    CHECK_FALSE(fs::exists(d.path / "wznowienie.txt"));
    REQUIRE(app::set_resume_state(d.path, {}).has_value());
}
