// 8-1: podmiana plików programu, cofnięcie i przerwanie w połowie.
#include "es/cli/infra/self_update.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

namespace infra = es::cli::infra;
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
    CHECK(infra::apply_update(r.root, [&] {
              CHECK(r.get("es-client.exe") == "nowy");
              infra::confirm_update(r.root);  // bez blokady launchera klient sprząta sam
              return true;
          }) == infra::UpdateOutcome::installed);
    CHECK(r.get("es-client.exe") == "nowy");
    CHECK(r.get("qml/A.qml") == "a2");
    CHECK(r.get("qml/B.qml") == "b2");
    CHECK(r.get("update/state") == "brak");
    CHECK_FALSE(infra::take_failed_update(r.root).has_value());
}

TEST_CASE("8-1: niepotwierdzona wersja wraca razem z baza", "[fast][self_update]") {
    const Rig r;
    CHECK(infra::apply_update(r.root, [&] {
              r.put("data/client.sqlite", "baza2");  // nowa wersja przebudowała bazę
              r.put("data/client.sqlite-wal", "dziennik2");
              return false;
          }) == infra::UpdateOutcome::restored);
    r.check_old();
    CHECK(infra::take_failed_update(r.root) == "0.1.9");
    CHECK_FALSE(infra::take_failed_update(r.root).has_value());
}

TEST_CASE("8-1: zablokowany plik cofa juz podmienione", "[fast][self_update]") {
    const Rig r;
    fs::remove(r.root / "es-client.exe");
    fs::create_directories(r.root / "es-client.exe" / "x");  // tego celu nie da się zastąpić
    bool started = false;
    CHECK(infra::apply_update(r.root, [&] { return started = true; }) != infra::UpdateOutcome::installed);
    CHECK_FALSE(started);
    CHECK(r.get("qml/A.qml") == "a1");
    CHECK(r.get("qml/B.qml") == "brak");
}

TEST_CASE("8-1: podmiana przerwana w polowie cofa sie", "[fast][self_update]") {
    const Rig r;
    struct Cut {};
    // Przerwanie po podmianie wszystkich plików, przed wynikiem próby, a potem stan z połowy.
    CHECK_THROWS_AS(infra::apply_update(r.root, []() -> bool { throw Cut{}; }), Cut);
    r.put("update/state", "swap 0.1.9");
    r.put("es-client.exe", "stary");
    CHECK(infra::recover_update(r.root) == infra::UpdateOutcome::restored);
    r.check_old();
}

TEST_CASE("8-1: klient ustepuje trwajacej podmianie", "[fast][self_update]") {
    const Rig r;
    CHECK(infra::may_start(r.root, {}));  // przygotowane, nic nie podmieniono
    {
        const auto lock = infra::FileLock::take(r.root, infra::FileLock::Kind::update);
        REQUIRE(lock.has_value());
        bool busy = false;
        CHECK_FALSE(infra::FileLock::take(r.root, infra::FileLock::Kind::update, &busy).has_value());
        CHECK(busy);
        CHECK(infra::FileLock::take(r.root, infra::FileLock::Kind::client).has_value());
        CHECK_FALSE(infra::may_start(r.root, {}));
        CHECK(infra::may_start(r.root, {std::wstring(infra::kPostUpdateArg)}));
    }
    r.put("update/state", "swap 0.1.9");
    CHECK(infra::may_start(r.root, {}));  // brak launchera: lepszy program w połowie niż żaden
}

TEST_CASE("8-1: nieudane cofniecie zachowuje kopie i nie wpuszcza kolejnej aktualizacji",
          "[fast][self_update]") {
    const Rig r;
    fs::remove(r.root / "data/client.sqlite");
    r.put("data/client.sqlite", "baza1");
    CHECK(infra::apply_update(r.root, [&] {
              fs::remove(r.root / "qml/A.qml");
              fs::create_directories(r.root / "qml/A.qml/x");  // przywrócenie tego pliku się nie uda
              return false;
          }) == infra::UpdateOutcome::incomplete);
    CHECK(r.get("update/state") == "swap 0.1.9");
    CHECK(r.get("update/old/files/es-client.exe") == "stary");
    CHECK_FALSE(infra::begin_update(r.root, "0.1.10", {}).has_value());
    CHECK(r.get("update/state") == "swap 0.1.9");
    fs::remove_all(r.root / "qml/A.qml");
    CHECK(infra::recover_update(r.root) == infra::UpdateOutcome::restored);
    r.check_old();
}

TEST_CASE("8-1: przerwana proba ma jedna szanse, stare potwierdzenie sie nie liczy", "[fast][self_update]") {
    const Rig r;
    struct Cut {};
    r.put("update/ok", "ok");
    CHECK_THROWS_AS(infra::apply_update(r.root,
                                        [&]() -> bool {
                                            CHECK_FALSE(infra::update_confirmed(r.root));
                                            throw Cut{};
                                        }),
                    Cut);
    CHECK(infra::may_start(r.root, {}));
    CHECK(r.get("update/tried") == "1");
    CHECK_FALSE(infra::start_recovery(r.root, {}));  // w teście nie ma launchera
    CHECK(infra::recover_update(r.root) == infra::UpdateOutcome::restored);
    r.check_old();
}
