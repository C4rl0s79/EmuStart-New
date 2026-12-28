// Zapisy gier na koncie (6c-1): wersje, konflikt, kawałki, historia, limity, rozdzielenie kont.
#include "temp_dir.hpp"

#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/infra/migrations.hpp"
#include "es/srv/infra/save_store.hpp"

#include <catch2/catch_test_macros.hpp>

#include <fstream>

using namespace es::srv::infra;
namespace api = es::api;
namespace fs = std::filesystem;

namespace {

constexpr std::int64_t kDay = 24LL * 3600 * 1000;

std::string sha_of(const std::string& text) {
    return es::crypto::to_hex(es::crypto::sha256(text));
}

struct Saves {
    testing::TempDir dir;
    Database db;
    SaveStore store;

    explicit Saves(std::int64_t limit = SaveStore::kMaxUserBytes)
        : db(Database::open_memory().value()), store(db, dir.path() / "saves", limit) {
        REQUIRE(migrate(db, server_migrations()).has_value());
        REQUIRE(db.execute("INSERT INTO users(id, login, pw_hash, role, created_at) VALUES(1, 'aaa', 'h', "
                           "'user', 1), (2, 'bbb', 'h', 'user', 1)")
                    .has_value());
        REQUIRE(db.execute("INSERT INTO devices(id, user_id, name, state, created_at) VALUES(5, 1, 'Laptop', "
                           "'pending', 1)")
                    .has_value());
    }

    static api::SaveCommit pack(std::int64_t base,
                                const std::vector<std::pair<std::string, std::string>>& files,
                                api::SaveKind kind = api::SaveKind::states) {
        api::SaveCommit c{{"retroarch", "snes9x", 1, kind}, base, {}};
        for (const auto& [name, text] : files) {
            c.files.push_back({name, static_cast<std::int64_t>(text.size()), 1, {sha_of(text)}});
        }
        return c;
    }
    void upload(std::int64_t user, const std::string& text, std::int64_t now) {
        const auto size = static_cast<std::int64_t>(text.size());
        if (store.needs_chunk(user, sha_of(text), size, now).value()) {
            REQUIRE(store.write(user, sha_of(text), text));
            REQUIRE(store.add_chunk(user, sha_of(text), size, now).has_value());
        }
    }
};

}  // namespace

TEST_CASE("SaveStore 6c-1: wersje, brakujace kawalki, konflikt, powtorzone zadanie", "[fast][saves]") {
    Saves f;
    const auto first = Saves::pack(0, {{"gra.state1", "jeden"}, {"gra.state2", "dwa"}});
    const auto asked = f.store.commit(1, 5, "snes_a", first, 10).value();
    CHECK(asked.version == 0);
    CHECK(asked.missing.size() == 2);
    CHECK(f.store.list(1, "snes_a").value().bundles.empty());
    f.upload(1, "jeden", 10);
    f.upload(1, "dwa", 10);
    const auto v1 = f.store.commit(1, 5, "snes_a", first, 10).value();
    REQUIRE(v1.version > 0);
    CHECK(f.store.commit(1, 5, "snes_a", first, 11).value().version == v1.version);  // zgubiona odpowiedź

    auto touched = first;  // emulator przepisał plik bez zmian
    touched.files[0].mtime = 99;
    CHECK(f.store.commit(1, 5, "snes_a", touched, 11).value().version == v1.version);

    // Zmiana jednego stanu wysyła tylko jego.
    const auto second = Saves::pack(v1.version, {{"gra.state1", "jeden"}, {"gra.state2", "trzy"}});
    CHECK(f.store.commit(1, 5, "snes_a", second, 12).value().missing == std::vector{sha_of("trzy")});
    f.upload(1, "trzy", 12);
    const auto v2 = f.store.commit(1, 5, "snes_a", second, 12).value();
    CHECK(v2.version > v1.version);
    // Drugie urządzenie zaczynało od poprzedniej wersji.
    CHECK(f.store.commit(1, 5, "snes_a", Saves::pack(v1.version, {}), 13).error() == SaveErrc::conflict);

    const auto list = f.store.list(1, "snes_a").value();
    REQUIRE(list.bundles.size() == 1);
    REQUIRE(list.bundles[0].versions.size() == 2);
    CHECK(list.bundles[0].versions[0] == api::SaveVersion{v2.version, 12, "Laptop", 2, 9});
    const auto old =
        api::parse_save_files(f.store.files(1, "snes_a", v1.version).value().value_or("")).value();
    CHECK(old.files == first.files);
    CHECK_FALSE(f.store.files(1, "snes_b", v1.version).value().has_value());

    // Inne konto nie widzi wersji ani tego, że serwer ma już taki kawałek.
    CHECK(f.store.list(2, "snes_a").value().bundles.empty());
    CHECK_FALSE(f.store.files(2, "snes_a", v1.version).value().has_value());
    CHECK_FALSE(f.store.chunk(2, sha_of("jeden")).value().has_value());
    CHECK(f.store.commit(2, 5, "snes_a", first, 14).value().missing.size() == 2);
}

TEST_CASE("SaveStore 6c-1: dziesiec poprzednich wersji i sprzatanie kawalkow", "[fast][saves]") {
    Saves f;
    std::int64_t base = 0;
    for (int i = 0; i < 13; ++i) {
        const std::string text = "stan " + std::to_string(i);
        f.upload(1, text, i);
        base = f.store.commit(1, 5, "g", Saves::pack(base, {{"s", text}}), i).value().version;
    }
    CHECK(f.store.list(1, "g").value().bundles[0].versions.size() == api::kMaxSaveVersions);
    CHECK(f.store.chunk(1, sha_of("stan 0")).value().has_value());  // świeży: może czekać na zatwierdzenie
    f.upload(1, "nowy", 2 * kDay);
    base = f.store.commit(1, 5, "g", Saves::pack(base, {{"s", "nowy"}}), 2 * kDay).value().version;
    CHECK_FALSE(f.store.chunk(1, sha_of("stan 0")).value().has_value());
    CHECK_FALSE(fs::exists(f.dir.path() / "saves" / "1" / sha_of("stan 0").substr(0, 2) / sha_of("stan 0")));
    CHECK(f.store.chunk(1, sha_of("stan 12")).value().has_value());
    // Plik zginął z dysku (baza z kopii): serwer prosi o niego jeszcze raz.
    f.upload(1, "inny", 2 * kDay);
    REQUIRE(fs::remove(f.dir.path() / "saves" / "1" / sha_of("inny").substr(0, 2) / sha_of("inny")));
    CHECK(f.store.commit(1, 5, "g", Saves::pack(base, {{"s", "inny"}}), 2 * kDay).value().missing.size() ==
          1);
}

TEST_CASE("SaveStore 6c-1: uszkodzony plik i zly rozmiar", "[fast][saves]") {
    Saves f;
    f.upload(1, "tresc", 1);
    const auto pack = Saves::pack(0, {{"s", "tresc"}});
    const auto version = f.store.commit(1, 5, "g", pack, 1).value().version;
    // Ucięty plik bieżącej wersji: to samo zgłoszenie prosi o niego, a wysłanie go naprawia.
    std::ofstream(f.dir.path() / "saves" / "1" / sha_of("tresc").substr(0, 2) / sha_of("tresc")) << "tr";
    CHECK(f.store.commit(1, 5, "g", pack, 2).value().missing == std::vector{sha_of("tresc")});
    f.upload(1, "tresc", 2);
    CHECK(f.store.commit(1, 5, "g", pack, 2).value().version == version);

    auto wrong = Saves::pack(version, {{"s", "tresc"}});
    wrong.files[0].size = 4;
    CHECK(f.store.commit(1, 5, "g", wrong, 3).error() == SaveErrc::invalid);
}

TEST_CASE("SaveStore 6c-1: numer wersji nie wraca po przywroceniu bazy", "[fast][saves]") {
    Saves f;
    f.upload(1, "a", 1000);
    const auto lost = f.store.commit(1, 5, "g", Saves::pack(0, {{"s", "a"}}), 1000).value().version;
    REQUIRE(f.db.execute("DELETE FROM save_versions").has_value());
    REQUIRE(f.db.execute("DELETE FROM sqlite_sequence").has_value());
    f.upload(1, "b", 2000);
    CHECK(f.store.commit(1, 5, "g", Saves::pack(0, {{"s", "b"}}), 2000).value().version > lost);
    CHECK(f.store.commit(1, 5, "g", Saves::pack(lost, {{"s", "a"}}), 3000).error() == SaveErrc::conflict);
}

TEST_CASE("SaveStore 6c-3: wybrany slot jest wspolny, pozniejszy wybor wygrywa", "[fast][saves]") {
    Saves f;
    CHECK(f.store.list(1, "g").value().active == api::SaveSlot{});
    CHECK(f.store.set_slot(1, "g", {3, 500}, 1000).value() == api::SaveSlot{3, 500});
    CHECK(f.store.set_slot(1, "g", {2, 400}, 1000).value() == api::SaveSlot{3, 500});
    CHECK(f.store.set_slot(1, "g", {4, 99'999}, 1000).value() ==
          api::SaveSlot{4, 1000});  // zegar w przyszłości
    CHECK(f.store.set_slot(1, "g", {1, 1100}, 1200).value() == api::SaveSlot{1, 1100});
    CHECK(f.store.list(1, "g").value().active == api::SaveSlot{1, 1100});
    CHECK(f.store.list(2, "g").value().active == api::SaveSlot{});
}

TEST_CASE("SaveStore 6c-1: pelne konto oddaje najstarsza historie, nigdy biezace wersje", "[fast][saves]") {
    Saves f(std::int64_t{3} * 4096 + 2000);  // trzy kawałki i ich spisy
    std::int64_t base = 0;
    for (int i = 0; i < 3; ++i) {
        const std::string text = "stan " + std::to_string(i);
        f.upload(1, text, i);
        base = f.store.commit(1, 5, "g", Saves::pack(base, {{"s", text}}), i).value().version;
    }
    f.upload(1, "stan 3", 4);
    CHECK(f.store.list(1, "g").value().bundles[0].versions.size() == 2);
    CHECK_FALSE(f.store.chunk(1, sha_of("stan 0")).value().has_value());
    base = f.store.commit(1, 5, "g", Saves::pack(base, {{"s", "stan 3"}}), 4).value().version;
    CHECK(f.store.needs_chunk(2, sha_of("abc"), 3, 4).value());  // limit jest na konto

    // 8-82: zgubiony plik jest już policzony, więc jego powrót na pełne konto nie kasuje historii.
    const auto lost = f.store.chunk(1, sha_of("stan 3")).value();
    REQUIRE((lost && std::filesystem::remove(lost->path)));
    f.upload(1, "stan 3", 5);
    CHECK(f.store.chunk(1, sha_of("stan 3")).value().has_value());
    CHECK(f.store.list(1, "g").value().bundles[0].versions.size() == 3);
    // Kawałek większy niż całe wolne miejsce: odmowa i nic nie ginie.
    CHECK(f.store.needs_chunk(1, sha_of("duzy"), std::int64_t{3} * 4096, 5).error() == SaveErrc::limit);
    CHECK(f.store.list(1, "g").value().bundles[0].versions.size() == 3);
    // Sam spis plików też liczy się do limitu.
    auto many = Saves::pack(base, {});
    for (int i = 0; i < 200; ++i) {
        many.files.push_back({"s" + std::to_string(i), 6, 1, {sha_of("stan 3")}});
    }
    CHECK(f.store.commit(1, 5, "g", many, 6).error() == SaveErrc::limit);
    CHECK(f.store.list(1, "g").value().bundles[0].versions.front().id == base);
}
