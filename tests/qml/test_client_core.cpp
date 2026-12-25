// Rdzeń klienta (wątek roboczy UI) przeciw prawdziwemu es-server: utrata i powrót połączenia przełączają
// bibliotekę między pełną a samymi zainstalowanymi grami.
#include "../../client/app/tests/server_fixture.hpp"

#include "es/cli/infra/client_db.hpp"
#include "es/cli/infra/device_file.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/ui/client_core.hpp"
#include "es/ui/library_model.hpp"

#include <QCoreApplication>

#include <algorithm>
#include <functional>

using namespace es_cli_test;
namespace infra = es::cli::infra;

TEST_CASE("7-26: skok do litery i do roku", "[fast][client]") {
    std::vector<es::api::LibraryItem> items;
    for (const char* title : {"1942", "[X]", "alfa", "Alibi", "\u00c1lamo", "beta", "Delta", "delta 2"}) {
        auto& g = items.emplace_back();
        g.id = "gog:" + std::to_string(items.size());
        g.title = g.sort_title = title;
        g.year = items.size() <= 3 ? 1990 : 1995;
    }
    es::ui::LibraryModel m;
    CHECK(m.jump(-1, true) == -1);  // pusta lista
    CHECK(m.jump(0, true) == 0);
    m.setItems(items);
    CHECK(m.jump(0, true) == 2);  // cyfry i znaki to jedna grupa
    CHECK(m.jump(3, true) == 5);
    CHECK(m.jump(5, true) == 6);
    CHECK(m.jump(7, true) == 0);
    CHECK(m.jump(7, false) == 5);
    CHECK(m.jump(5, false) == 2);  // początek litery, nie jej koniec
    CHECK(m.jump(1, false) == 6);
    m.setSort("old");
    CHECK(m.jump(0, true) == 3);
    CHECK(m.jump(7, false) == 0);
}

TEST_CASE("6b-14: bez serwera tylko zainstalowane gry, po powrocie cala biblioteka", "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);

    Fixture f;
    const std::uint16_t port = f.port();
    {
        auto db = open_server_db(f);
        es::srv::infra::LibraryStore store(db);
        for (const char* pid : {"100", "101"}) {
            es::srv::domain::Game g;
            g.title = std::string("Gra ") + pid;
            g.sort_title = g.title;
            REQUIRE(store.save_game(g, pid).has_value());
        }
    }
    const auto root = f.dir.path / "klient";
    {
        const auto client = infra::ClientRoot::open(root).value();
        REQUIRE(infra::save_device(client.device_file(), enrolled(f)).has_value());
        auto db = infra::open_client_db(client.data() / "client.sqlite").value();
        auto s =
            db.prepare("INSERT INTO packages_installed(package_id, state) VALUES('gog:100', 'installed')");
        REQUIRE(s.has_value());
        REQUIRE(s->step().has_value());
    }

    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt);
    QString phase;
    std::vector<std::string> games;
    QObject::connect(&core, &es::ui::ClientCore::phaseChanged,
                     [&](const QString& p, const QString&) { phase = p; });
    QObject::connect(&core, &es::ui::ClientCore::libraryLoaded, [&](const es::ui::LibraryItems& items) {
        games.clear();
        for (const auto& g : *items) {
            games.push_back(g.id);
        }
    });
    const auto wait_for = [&](const std::function<bool()>& done) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!done() && std::chrono::steady_clock::now() < until) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        }
        return done();
    };
    const std::vector<std::string> all{"gog:100", "gog:101"};
    const std::vector<std::string> local{"gog:100"};

    core.start(QString::fromStdWString(root.wstring()));
    CHECK(phase == QStringLiteral("ready"));
    CHECK(games == all);

    // Połączenie od nowa: rezygnacja wraca do tego samego serwera, bez zmiany pliku urządzenia.
    core.startEnroll();
    CHECK(phase == QStringLiteral("enroll"));
    core.cancelEnroll();
    CHECK(phase == QStringLiteral("ready"));
    CHECK(games == all);

    f.admin.reset();
    f.server.reset();
    REQUIRE(wait_for([&] { return phase == QStringLiteral("offline"); }));
    CHECK(games == local);

    es::srv::main::ServerConfig cfg;
    cfg.data_dir = f.dir.path / "server";
    cfg.hosts = {"127.0.0.1"};
    cfg.private_listeners = {{"127.0.0.1", port}};
    es::srv::main::ServerOptions o;
    o.test_hashing = true;
    o.internet = false;
    o.schedule_maintenance = false;
    o.admin_pipe = f.pipe;
    auto again = es::srv::main::Server::start(cfg, o);
    INFO((again ? std::string("ok") : again.error()));
    REQUIRE(again.has_value());
    REQUIRE(wait_for([&] { return phase == QStringLiteral("ready"); }));
    CHECK(games == all);
}

TEST_CASE("7-7b: kolekcje i poprawka serii bez polaczenia", "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    const Dir dir;

    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt);
    es::ui::LibraryGroupsPtr groups;
    QObject::connect(&core, &es::ui::ClientCore::groupsLoaded,
                     [&](const es::ui::LibraryGroupsPtr& g) { groups = g; });
    core.start(QString::fromStdWString((dir.path / "klient").wstring()));
    REQUIRE(groups);
    const auto members = [&] {
        std::vector<std::string> out;
        for (const auto& c : groups->collections) {
            if (c.member) {
                out.push_back(c.name + "/" + c.game);
            }
        }
        return out;
    };
    core.setCollection("gog:1", "  Na   wieczor ", true);
    core.setCollection("gog:2", "NA WIECZOR", true);  // znana pisownia
    CHECK(members() == std::vector<std::string>{"Na wieczor/gog:1", "Na wieczor/gog:2"});
    core.setCollection("gog:1", "na wieczor", false);
    CHECK(members() == std::vector<std::string>{"Na wieczor/gog:2"});
    core.setCollection("gog:1", "   ", true);  // pusta nazwa: odmowa
    CHECK(members().size() == 1);

    core.setSeries("gog:1", "own", "Moja seria");
    REQUIRE(groups->series.size() == 1);
    CHECK(groups->series[0].manual);
    CHECK(groups->series[0].series == std::vector<std::string>{"Moja seria"});
    core.setSeries("gog:1", "auto", "");
    CHECK(std::ranges::none_of(groups->series, [](const auto& s) { return s.series.has_value(); }));
}
