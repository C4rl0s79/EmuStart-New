// Rdzeń klienta (wątek roboczy UI) przeciw prawdziwemu es-server: utrata i powrót połączenia przełączają
// bibliotekę między pełną a samymi zainstalowanymi grami.
#include "../../client/app/tests/package_fixture.hpp"

#include "es/cli/infra/client_db.hpp"
#include "es/cli/infra/device_file.hpp"
#include "es/cli/infra/package_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/ui/client_core.hpp"
#include "es/ui/library_model.hpp"

#include <QCoreApplication>
#include <QDateTime>

#include <algorithm>
#include <functional>
#include <regex>
#include <string>

using namespace es_cli_test;
namespace infra = es::cli::infra;

// Odmowa zamiast okna Windows: test nie zmienia rejestru komputera, na którym działa.
es::cli::app::ElevatedRun no_uac(const std::filesystem::path& /*exe*/, const std::wstring& /*args*/) {
    return {};
}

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

    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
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
    REQUIRE(wait_for([&] { return phase == QStringLiteral("ready"); }));  // po zadaniach w tle (8-33)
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

    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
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

TEST_CASE("6d-1: wybor gracza, PIN i nowy gracz", "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    Fixture f;
    const auto root = f.dir.path / "klient";
    {
        const auto client = infra::ClientRoot::open(root).value();
        REQUIRE(infra::save_device(client.device_file(), enrolled(f)).has_value());
    }
    struct Run {
        es::ui::ClientCore core{nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac};
        QString phase, message;
        QVariantList players;
        QVariantMap player;
        bool relaunch = false;
        explicit Run(const std::filesystem::path& root, const QString& mode = {}) {
            using es::ui::ClientCore;
            QObject::connect(&core, &ClientCore::phaseChanged,
                             [this](const QString& p, const QString&) { phase = p; });
            QObject::connect(&core, &ClientCore::playersLoaded,
                             [this](const QVariantList& l, const QString& m) {
                                 players = l;
                                 message = m;
                             });
            QObject::connect(&core, &ClientCore::playerOpened,
                             [this](const QVariantMap& p, const QString&) { player = p; });
            QObject::connect(&core, &ClientCore::relaunchRequested, [this] { relaunch = true; });
            core.start(QString::fromStdWString(root.wstring()), mode);
        }
    };
    {
        Run one(root);
        CHECK(one.phase == QStringLiteral("ready"));  // jeden gracz: bez pytania
        CHECK_FALSE(one.player["name"].toString().isEmpty());
        CHECK(one.player["others"].toInt() == 0);
        one.core.setPin(QStringLiteral("1234"));
        CHECK(one.player["pin"].toBool());
    }
    {
        Run asked(root, QStringLiteral("hidden"));
        REQUIRE(asked.phase == QStringLiteral("accounts"));
        asked.core.choosePlayer(1, QStringLiteral("9999"));
        CHECK(asked.phase == QStringLiteral("accounts"));
        CHECK(asked.message == QStringLiteral("Zły PIN."));
        asked.core.choosePlayer(1, QStringLiteral("1234"));
        CHECK(asked.phase == QStringLiteral("accounts"));
        CHECK(asked.message == QStringLiteral("Zły PIN."));
        asked.core.choosePlayer(1, QStringLiteral("9999"));
        asked.core.choosePlayer(1, QStringLiteral("1234"));
        CHECK(asked.message.startsWith(QStringLiteral("Za dużo złych PIN-ów")));
    }
    const auto guard = [&](const std::string& value) {
        auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
        REQUIRE(infra::UpdateStore(db).set_setting("pin.guard:1", value).has_value());
    };
    const auto ms = [] { return QDateTime::currentMSecsSinceEpoch(); };
    guard("8 " + std::to_string(ms()));
    {
        Run asked(root);  // blokada przetrwała ponowne uruchomienie
        asked.core.choosePlayer(1, QStringLiteral("1234"));
        CHECK(asked.message.startsWith(QStringLiteral("Za dużo złych PIN-ów")));
        CHECK(asked.phase == QStringLiteral("accounts"));
    }
    guard("8 " + std::to_string(ms() + 86'400'000LL));  // zegar cofnięty o dobę: najwyżej 64 s
    {
        Run asked(root);
        asked.core.choosePlayer(1, QStringLiteral("1234"));
        CHECK(asked.message == QStringLiteral("Za dużo złych PIN-ów. Spróbuj za 64 s."));
    }
    guard("0 0");
    {
        Run asked(root);
        asked.core.choosePlayer(1, QStringLiteral("1234"));
        asked.core.choosePlayer(1, QStringLiteral("1234"));
        REQUIRE(asked.phase == QStringLiteral("ready"));
        asked.core.setPin({});  // bez obecnego PIN-u nie znika
        asked.core.setPin(QStringLiteral("5678"), QStringLiteral("9999"));
        asked.core.setPin({}, QStringLiteral("1234"));
        CHECK(asked.player["pin"].toBool());
        CHECK(asked.phase == QStringLiteral("ready"));  // odmowa nie wraca do wyboru gracza
    }
    guard("0 0");
    {
        Run asked(root);
        asked.core.choosePlayer(1, QStringLiteral("1234"));
        asked.core.choosePlayer(1, QStringLiteral("1234"));
        REQUIRE(asked.phase == QStringLiteral("ready"));
        asked.core.setPin({}, QStringLiteral("1234"));
        CHECK(asked.player["pin"].toBool());
        CHECK(asked.phase == QStringLiteral("ready"));  // odmowa nie wraca do wyboru gracza
        asked.core.setPin({}, QStringLiteral("1234"));
        CHECK_FALSE(asked.player["pin"].toBool());
    }
    {
        Run add(root, QStringLiteral("players"));
        REQUIRE(add.phase == QStringLiteral("accounts"));
        add.core.newPlayer();
        CHECK(add.phase == QStringLiteral("enroll"));
    }
    {
        Run back(root);  // rezygnacja: niedokończony gracz znika
        CHECK(back.phase == QStringLiteral("ready"));
    }
    {
        Run add(root, QStringLiteral("players"));
        {
            auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
            REQUIRE(db.execute("INSERT INTO art_match(target, provider, provider_game, title) "
                               "VALUES('gog:1', 'steamgriddb', '7', 'Gra')")
                        .has_value());
        }
        add.core.newPlayer();
        // Kod z panelu ma port z konfiguracji (0), a serwer testowy wybrał własny.
        const auto uri = std::regex_replace(f.code().enroll_uri, std::regex("port=[0-9]+"),
                                            "port=" + std::to_string(f.port()));
        add.core.enroll(QString::fromStdString(uri), QStringLiteral("alice"),
                        QString::fromStdString(std::string(kHaslo)), QStringLiteral("Laptop"));
        REQUIRE(add.phase == QStringLiteral("ready"));
        auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
        CHECK(db.query_text("SELECT title FROM art_match").value() == "Gra");  // kopia przetrwała rejestrację
    }
    {
        Run two(root);
        REQUIRE(two.phase == QStringLiteral("accounts"));
        REQUIRE(two.players.size() == 2);
        two.core.choosePlayer(2, {});
        CHECK(two.phase == QStringLiteral("ready"));
        CHECK(two.player["others"].toInt() == 1);
        two.core.removePlayer(0);
        CHECK(two.relaunch);
        CHECK(two.player["others"].toInt() == 1);  // znika dopiero przy starcie
    }
    Run last(root);
    CHECK(last.phase == QStringLiteral("ready"));
}

TEST_CASE("8-33: w trakcie instalacji dzialaja ustawienia i inne gry, zadania ida po kolei",
          "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);

    Fixture f;
    {
        auto db = open_server_db(f);
        es::srv::infra::LibraryStore store(db);
        for (const char* pid : {"7", "8"}) {
            es::srv::domain::Game g;
            g.title = std::string("Gra ") + pid;
            g.sort_title = g.title;
            REQUIRE(store.save_game(g, pid).has_value());
        }
    }
    const auto files = [](char first) {
        std::vector<TestFile> out;
        for (int i = 0; i < 60; ++i) {
            out.push_back({"plik" + std::to_string(i), {std::string(20'000, first) + std::to_string(i)}});
        }
        return out;
    };
    publish(f, files('a'), "1", 60'000, "gog:7", "Gra7");
    publish(f, files('b'), "1", 60'000, "gog:8", "Gra8");
    const auto root = f.dir.path / "klient";
    {
        const auto client = infra::ClientRoot::open(root).value();
        REQUIRE(infra::save_device(client.device_file(), enrolled(f)).has_value());
    }
    const auto pump = [](const std::function<bool()>& done) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (!done() && std::chrono::steady_clock::now() < until) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        }
        return done();
    };
    const auto state_of = [&](const std::string& id) {
        auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
        auto s = db.prepare("SELECT state FROM packages_installed WHERE package_id = ?1");
        REQUIRE(s.has_value());
        REQUIRE(s->bind_text(1, "gog:" + id).has_value());
        return s->step().value() ? s->column_text(0) : std::string();
    };
    {
        es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
        std::vector<std::string> log;  // kolejność zadań
        QString profile;
        QString opened;
        QObject::connect(&core, &es::ui::ClientCore::jobRunning, [&](bool on, const QString& game) {
            log.push_back(on ? "start " + game.toStdString() : "koniec");
        });
        QObject::connect(&core, &es::ui::ClientCore::settingsLoaded,
                         [&](const QVariantMap& m) { profile = m["profile"].toString(); });
        QObject::connect(&core, &es::ui::ClientCore::gameLoaded,
                         [&](const QVariantMap& g) { opened = g["gameId"].toString(); });
        core.start(QString::fromStdWString(root.wstring()));

        core.openGame("gog:7");
        core.install("gog:7", {}, false, {}, {});
        REQUIRE(pump([&] { return log == std::vector<std::string>{"start gog:7"}; }));
        // Bez pętli zdarzeń koniec zadania nie może tu dojść: polecenia działają w jego trakcie.
        core.setSetting("profile", "tv");
        CHECK(profile == "tv");
        core.openGame("gog:8");
        CHECK(opened == "gog:8");
        core.setCollection("gog:8", "Teraz", true);
        bool ended = false;
        QObject::connect(&core, &es::ui::ClientCore::playEnded,
                         [&](const QString&, bool ok) { ended = !ok; });
        core.play("gog:8");
        CHECK(ended);  // gra nie wystartuje sama po instalacji
        core.install("gog:8", {}, false, {}, {});
        CHECK(log.size() == 1);

        REQUIRE(pump([&] { return log.size() == 4; }));
        CHECK(log == std::vector<std::string>{"start gog:7", "koniec", "start gog:8", "koniec"});
        CHECK(opened == "gog:8");  // koniec pierwszej instalacji nie podmienił otwartej strony
        CHECK(state_of("7") == "installed");
        CHECK(state_of("8") == "installed");

        core.setSetting("profile", "kosmos");  // odrzucone: ekran dostaje prawdziwą wartość
        CHECK(profile == "tv");

        core.remove("gog:7", true, {});
        REQUIRE(pump([&] { return log.size() == 6; }));
        CHECK(state_of("7").empty());
        core.install("gog:7", {}, false, {}, {});
        REQUIRE(pump([&] { return !state_of("7").empty(); }));  // instalacja już zapisana w bazie
        core.requestStop();
    }  // zamknięcie w trakcie: czeka na przerwanie zadania
    CHECK_FALSE(state_of("7").empty());  // do wznowienia albo już gotowe, nigdy zgubione

    es::ui::ClientCore again(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
    int ends = 0;
    QObject::connect(&again, &es::ui::ClientCore::jobRunning, [&](bool on, const QString&) { ends += !on; });
    again.start(QString::fromStdWString(root.wstring()));
    again.install("gog:7", {}, false, {}, {});
    REQUIRE(pump([&] { return ends == 1; }));
    CHECK(state_of("7") == "installed");
}
