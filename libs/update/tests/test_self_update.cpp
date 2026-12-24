// 8-1: podmiana plików programu, cofnięcie i przerwanie w połowie.
#include "es/update/self_update.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

namespace update = es::update;
namespace fs = std::filesystem;

namespace {

struct Rig {
    fs::path root = fs::temp_directory_path() / ("es_self_update_" + std::to_string(std::random_device{}()));

    Rig() {
        put("es-client.exe", "stary");
        put("Qt6Core.dll", "qt");
        put("qml/A.qml", "a1");
        put("data/client.sqlite", "baza1");
        put("games/gra.txt", "gra");
        put("update/new/es-client.exe", "nowy");
        put("update/new/Qt6Core.dll", "qt");
        put("update/new/qml/A.qml", "a2");
        put("update/new/qml/B.qml", "b2");
        put("update/state", "staged 0.1.9");
    }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;
    ~Rig() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    [[nodiscard]] update::Installation in() const { return update::client_at(root); }
    void put(const std::string& rel, const std::string& text) const {
        fs::create_directories((root / rel).parent_path());
        std::ofstream(root / rel, std::ios::binary) << text;
    }
    [[nodiscard]] std::string get(const std::string& rel) const {
        std::ifstream in(root / rel, std::ios::binary);
        return in ? std::string(std::istreambuf_iterator<char>(in), {}) : "brak";
    }
    void check_old() const {
        CHECK(get("es-client.exe") == "stary");
        CHECK(get("qml/A.qml") == "a1");
        CHECK(get("qml/B.qml") == "brak");
        CHECK(get("data/client.sqlite") == "baza1");
        CHECK(get("data/client.sqlite-wal") == "brak");
        CHECK(get("games/gra.txt") == "gra");
        CHECK(get("update/state") == "brak");
    }
};

}  // namespace

TEST_CASE("8-1: potwierdzona wersja zostaje", "[fast][self_update]") {
    const Rig r;
    CHECK(update::apply_update(r.in(), [&] {
              CHECK(r.get("es-client.exe") == "nowy");
              update::confirm_update(r.in());  // bez blokady launchera klient sprząta sam
              return true;
          }) == update::UpdateOutcome::installed);
    CHECK(r.get("es-client.exe") == "nowy");
    CHECK(r.get("qml/A.qml") == "a2");
    CHECK(r.get("qml/B.qml") == "b2");
    CHECK(r.get("update/state") == "brak");
    CHECK_FALSE(update::failed_update(r.in()).has_value());
}

TEST_CASE("8-1: niepotwierdzona wersja wraca razem z baza", "[fast][self_update]") {
    const Rig r;
    CHECK(update::apply_update(r.in(), [&] {
              r.put("data/client.sqlite", "baza2");  // nowa wersja przebudowała bazę
              r.put("data/client.sqlite-wal", "dziennik2");
              return false;
          }) == update::UpdateOutcome::restored);
    r.check_old();
    CHECK(update::failed_update(r.in()).value().version == "0.1.9");
    update::forget_failed_update(r.in());
    CHECK_FALSE(update::failed_update(r.in()).has_value());
}

TEST_CASE("8-1: zablokowany plik cofa juz podmienione", "[fast][self_update]") {
    const Rig r;
    fs::remove(r.root / "es-client.exe");
    fs::create_directories(r.root / "es-client.exe" / "x");  // tego celu nie da się zastąpić
    bool started = false;
    CHECK(update::apply_update(r.in(), [&] { return started = true; }) != update::UpdateOutcome::installed);
    CHECK_FALSE(started);
    CHECK(r.get("qml/A.qml") == "a1");
    CHECK(r.get("qml/B.qml") == "brak");
}

TEST_CASE("8-1: podmiana przerwana w polowie cofa sie", "[fast][self_update]") {
    const Rig r;
    struct Cut {};
    // Przerwanie po podmianie wszystkich plików, przed wynikiem próby, a potem stan z połowy.
    CHECK_THROWS_AS(update::apply_update(r.in(), []() -> bool { throw Cut{}; }), Cut);
    r.put("update/state", "swap 0.1.9");
    r.put("es-client.exe", "stary");
    CHECK(update::recover_update(r.in()) == update::UpdateOutcome::restored);
    r.check_old();
}

TEST_CASE("8-1: klient ustepuje trwajacej podmianie", "[fast][self_update]") {
    const Rig r;
    CHECK(update::may_start(r.in(), {}));  // przygotowane, nic nie podmieniono
    {
        const auto lock = update::FileLock::take(r.in().update_lock);
        REQUIRE(lock.has_value());
        bool busy = false;
        CHECK_FALSE(update::FileLock::take(r.in().update_lock, &busy).has_value());
        CHECK(busy);
        CHECK(update::FileLock::take(r.in().running_lock).has_value());
        CHECK_FALSE(update::may_start(r.in(), {}));
        CHECK(update::may_start(r.in(), {std::wstring(update::kPostUpdateArg)}));
    }
    r.put("update/state", "swap 0.1.9");
    CHECK(update::may_start(r.in(), {}));  // brak launchera: lepszy program w połowie niż żaden
}

TEST_CASE("8-1: nieudane cofniecie zachowuje kopie i nie wpuszcza kolejnej aktualizacji",
          "[fast][self_update]") {
    const Rig r;
    fs::remove(r.root / "data/client.sqlite");
    r.put("data/client.sqlite", "baza1");
    CHECK(update::apply_update(r.in(), [&] {
              fs::remove(r.root / "qml/A.qml");
              fs::create_directories(r.root / "qml/A.qml/x");  // przywrócenie tego pliku się nie uda
              return false;
          }) == update::UpdateOutcome::incomplete);
    CHECK(r.get("update/state") == "swap 0.1.9");
    CHECK(r.get("update/old/files/es-client.exe") == "stary");
    CHECK_FALSE(update::begin_update(r.in(), "0.1.10", {}).has_value());
    CHECK(r.get("update/state") == "swap 0.1.9");
    fs::remove_all(r.root / "qml/A.qml");
    CHECK(update::recover_update(r.in()) == update::UpdateOutcome::restored);
    r.check_old();
}

TEST_CASE("8-1: przerwana proba ma jedna szanse, stare potwierdzenie sie nie liczy", "[fast][self_update]") {
    const Rig r;
    struct Cut {};
    r.put("update/ok", "ok");
    CHECK_THROWS_AS(update::apply_update(r.in(),
                                         [&]() -> bool {
                                             CHECK_FALSE(update::update_confirmed(r.in()));
                                             throw Cut{};
                                         }),
                    Cut);
    CHECK(update::may_start(r.in(), {}));
    CHECK(r.get("update/tried") == "1");
    CHECK_FALSE(update::start_recovery(r.in(), {}));  // w teście nie ma launchera
    CHECK(update::recover_update(r.in()) == update::UpdateOutcome::restored);
    r.check_old();
}

TEST_CASE("8-3: serwer obok klienta: osobne pliki aktualizacji, baza bez kopii", "[fast][self_update]") {
    const Rig r;
    const auto in = update::server_at(r.root);
    r.put("es-server.exe", "stary");
    r.put("server-update/new/es-server.exe", "nowy");
    r.put("server-update/state", "staged 0.2.0");
    CHECK(update::apply_update(in, [&] {
              CHECK(update::in_trial(in));
              CHECK(r.get("es-server.exe") == "nowy");
              return false;  // zamknął się przed potwierdzeniem
          }) == update::UpdateOutcome::restored);
    CHECK(r.get("es-server.exe") == "stary");
    CHECK_FALSE(update::in_trial(in));
    CHECK(update::failed_update(in).value().version == "0.2.0");
    update::forget_failed_update(in);
    CHECK(r.get("update/state") == "staged 0.1.9");  // aktualizacja klienta nietknięta

    r.put("server-update/state", "staged 0.2.1");
    update::abandon_update(in);
    CHECK(update::may_start(in, {}));
    CHECK(update::failed_update(in).value().version == "0.2.1");
}

TEST_CASE("8-3: plik zajety przez inny program nie blokuje cofniecia", "[fast][self_update]") {
    const Rig r;
    r.put("update/state", "staged 0.1.9 1798027200000");
    // Jak działający program: czytać wolno, podmienić nie.
    const auto held = update::FileLock::share(r.root / "qml/A.qml");
    REQUIRE(held.has_value());
    CHECK(update::apply_update(r.in(), [] { return true; }) == update::UpdateOutcome::restored);
    r.check_old();
    CHECK(update::failed_update(r.in()).value().version == "0.1.9");
    CHECK(update::failed_update(r.in()).value().started_ms == 1'798'027'200'000);
    CHECK(r.get("update/log.txt").contains("A.qml"));
}

TEST_CASE("8-3: kilka serwerow z jednego folderu, launcher czeka na wszystkie", "[fast][self_update]") {
    const Rig r;
    const auto file = update::server_at(r.root).running_lock;
    auto first = update::FileLock::share(file);
    {
        const auto second = update::FileLock::share(file);
        REQUIRE(second.has_value());
        first.reset();
        CHECK_FALSE(update::FileLock::take(file).has_value());
    }
    CHECK(update::FileLock::take(file).has_value());
    CHECK(update::client_at(r.root).update_lock == update::server_at(r.root).update_lock);
}

TEST_CASE("8-3: potwierdzona wersja nie jest cofana po przerwanym sprzataniu", "[fast][self_update]") {
    const Rig r;
    r.put("update/state", "trial 0.1.9");
    r.put("update/tried", "1");
    r.put("update/ok", "ok");
    CHECK(update::may_start(r.in(), {}));
    CHECK(r.get("update/state") == "brak");
}
