#include "es/srv/domain/library.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::srv::domain;
namespace api = es::api;

TEST_CASE("Gra na LibraryItem: maska flag w kolejnosci enumeratorow, okladka hex", "[fast][library]") {
    Game g;
    g.id = 3;
    g.key = "steam:220";  // klucz idzie do klienta, numer `id` nie (5c-29)
    g.source = api::GameSource::emu;
    g.title = "Tytuł";
    g.sort_title = "tytul";
    g.flags = api::mask_bit(api::GameFlag::needs_bios) | api::mask_bit(api::GameFlag::has_dlc) | (1U << 31U);
    g.cover_sha256 = Sha256{};
    (*g.cover_sha256)[0] = 0xAB;
    g.rev = 9;
    const api::LibraryItem item = to_item(g);
    CHECK(item.flags == std::vector{api::GameFlag::has_dlc, api::GameFlag::needs_bios});
    CHECK(item.cover_sha256 == "ab" + std::string(62, '0'));
    CHECK(item.rev == 9);
    CHECK(item.id == "steam:220");
    CHECK(api::parse_library_page(api::to_json(api::LibraryPage{9, 9, false, {item}, {}, std::nullopt}))
              .has_value());
}

TEST_CASE("Kursor biblioteki: round-trip i odrzucenie obcych postaci", "[fast][library]") {
    for (const LibraryCursor c :
         {LibraryCursor{SnapshotCursor{0, 1}}, LibraryCursor{SnapshotCursor{18234, 501}},
          LibraryCursor{DeltaCursor{0}}, LibraryCursor{DeltaCursor{9007199254740991}}}) {
        const std::string text = encode_cursor(c);
        INFO(text);
        CHECK(api::valid_cursor(text));
        CHECK(decode_cursor(text) == c);
    }
    for (const char* bad : {"", "s", "d", "x1", "s1", "s1-0", "s01-2", "d01", "d-1", "s1-2-3",
                            "d9007199254740992", "s1--2", "d1a"}) {
        INFO(bad);
        CHECK_FALSE(decode_cursor(bad).has_value());
    }
}
