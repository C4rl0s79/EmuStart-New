// Rdzeń klienta (wątek roboczy UI) przeciw prawdziwemu es-server: utrata i powrót połączenia przełączają
// bibliotekę między pełną a samymi zainstalowanymi grami.
#include "../../client/app/tests/package_fixture.hpp"

#include "es/cli/app/runtime_provisioner.hpp"
#include "es/cli/app/vault_sync.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/cli/infra/device_file.hpp"
#include "es/cli/infra/package_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/media_store.hpp"
#include "es/storage/secret_store.hpp"
#include "es/ui/client_core.hpp"
#include "es/ui/library_model.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <boost/asio/as_tuple.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/buffer.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/asio/write.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <regex>
#include <string>
#include <thread>

using namespace es_cli_test;
namespace infra = es::cli::infra;

// Odmowa zamiast okna Windows: test nie zmienia rejestru komputera, na którym działa.
es::cli::app::ElevatedRun no_uac(const std::filesystem::path& /*exe*/, const std::wstring& /*args*/) {
    return {};
}

// Odpowiedzi sieci wracają do pętli zdarzeń (8-36).
bool pump(const std::function<bool()>& done, std::chrono::milliseconds limit = std::chrono::seconds(60)) {
    const auto until = std::chrono::steady_clock::now() + limit;
    while (!done() && std::chrono::steady_clock::now() < until) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

// Wolna sieć: przekazuje połączenia do serwera, a każdą porcję odpowiedzi zatrzymuje na `delay` ms.
class SlowNet {
public:
    explicit SlowNet(std::uint16_t server) : server_(server) {
        boost::asio::co_spawn(io_, accept(), boost::asio::detached);
        thread_ = std::thread([this] { io_.run(); });
    }
    SlowNet(const SlowNet&) = delete;
    SlowNet& operator=(const SlowNet&) = delete;
    SlowNet(SlowNet&&) = delete;
    SlowNet& operator=(SlowNet&&) = delete;
    ~SlowNet() {
        io_.stop();
        thread_.join();
    }
    [[nodiscard]] std::uint16_t port() const { return port_; }
    std::atomic<int> delay{0};

private:
    using Tcp = boost::asio::ip::tcp;
    using Socket = std::shared_ptr<Tcp::socket>;
    static constexpr auto kUse = boost::asio::as_tuple(boost::asio::use_awaitable);

    boost::asio::awaitable<void> accept() {
        for (;;) {
            auto [ec, client] = co_await acceptor_.async_accept(kUse);
            if (ec) {
                co_return;
            }
            boost::asio::co_spawn(io_, join(std::make_shared<Tcp::socket>(std::move(client))),
                                  boost::asio::detached);
        }
    }
    boost::asio::awaitable<void> join(Socket client) {
        const auto server = std::make_shared<Tcp::socket>(io_);
        const auto [ec] =
            co_await server->async_connect({boost::asio::ip::make_address("127.0.0.1"), server_}, kUse);
        if (!ec) {
            boost::asio::co_spawn(io_, copy(client, server, false), boost::asio::detached);
            co_await copy(server, client, true);
        }
    }
    boost::asio::awaitable<void> copy(Socket from, Socket to, bool slow) {
        std::array<char, 16384> data{};
        boost::asio::steady_timer timer(io_);
        for (;;) {
            const auto [ec, n] = co_await from->async_read_some(boost::asio::buffer(data), kUse);
            if (ec) {
                break;
            }
            if (slow && delay > 0) {
                timer.expires_after(std::chrono::milliseconds(delay));
                co_await timer.async_wait(kUse);
            }
            const auto [failed, sent] =
                co_await boost::asio::async_write(*to, boost::asio::buffer(data.data(), n), kUse);
            if (failed) {
                break;
            }
        }
        boost::system::error_code ignored;
        ignored = from->close(ignored);
        ignored = to->close(ignored);
    }

    boost::asio::io_context io_;
    Tcp::acceptor acceptor_{io_, {boost::asio::ip::make_address("127.0.0.1"), 0}};
    std::uint16_t port_ = acceptor_.local_endpoint().port();
    std::uint16_t server_;
    std::thread thread_;
};

TEST_CASE("7-26: skok do litery i do roku", "[fast][client]") {
    std::vector<es::api::LibraryItem> items;
    for (const char* title : {"1942", "[X]", "alfa", "Alibi", "\u00c1lamo", "beta", "Delta", "delta 2"}) {
        auto& g = items.emplace_back();
        g.id = "gog:" + std::to_string(items.size());
        g.title = g.sort_title = title;
        g.year = items.size() <= 3 ? 1990 : 1995;
    }
    es::ui::LibraryModel m;
    const auto groups = [&m] {
        QStringList out;
        for (const QVariant& g : m.groups()) {
            out << g.toMap()["label"].toString() + g.toMap()["row"].toString();
        }
        return out.join(' ');
    };
    CHECK(groups().isEmpty());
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
    CHECK(groups() == "#0 A2 B5 D6");
    m.setSort("old");
    CHECK(groups() == "19900 19953");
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
    REQUIRE(wait_for([&] { return phase == QStringLiteral("ready"); }));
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
    // 8-104: ustawienie zmienione w czasie przerwy idzie na serwer po jego powrocie.
    core.setSetting("library.hidden_series", "[\"Seria\"]");
    auto watch = infra::open_client_db(root / "data" / "client.sqlite").value();
    const auto waiting = [&] { return watch.query_text("SELECT count(*) FROM setting_pending").value(); };
    CHECK(waiting() == std::optional<std::string>("1"));
    // 8-114: uszkodzony wpis nie zastępuje dobrego.
    for (const char* bad : {"[", "{}", "*[\"A\"", "x"}) {
        core.setSetting("library.hidden_series", bad);
    }
    core.setSetting("library.series_saved", "[1]");
    core.setSetting("deck.layout", "{");
    CHECK(watch.query_text("SELECT value FROM settings WHERE key = 'library.hidden_series'").value() ==
          std::optional<std::string>("[\"Seria\"]"));
    CHECK(waiting() == std::optional<std::string>("1"));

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
    CHECK(wait_for([&] { return waiting() == std::optional<std::string>("0"); }));
}

TEST_CASE("A2-2: powrot programu na ekran laczy od razu, bez czekania na termin proby", "[client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    Fixture f;
    const std::uint16_t port = f.port();
    const auto root = f.dir.path / "klient";
    REQUIRE(infra::save_device(infra::ClientRoot::open(root).value().device_file(), enrolled(f)).has_value());
    {
        es::ui::ClientCore seen(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
        QStringList phases;
        QObject::connect(&seen, &es::ui::ClientCore::phaseChanged,
                         [&](const QString& p, const QString&) { phases.append(p); });
        seen.start(QString::fromStdWString(root.wstring()));
        REQUIRE(pump([&] { return phases.contains(QStringLiteral("ready")); }));
        seen.sleep();
        f.admin.reset();
        f.server.reset();
        pump([] { return false; }, std::chrono::seconds(4));
        CHECK_FALSE(phases.contains(QStringLiteral("offline")));  // brak sieci w tle to nie awaria serwera
        seen.wake();
        CHECK(pump([&] { return phases.contains(QStringLiteral("offline")); }));
    }

    // Nastepna proba dopiero za godzine, jak po wielu nieudanych w tle.
    es::ui::ClientCore core(nullptr, std::chrono::hours(1), std::nullopt, no_uac);
    QString phase;
    QObject::connect(&core, &es::ui::ClientCore::phaseChanged,
                     [&](const QString& p, const QString&) { phase = p; });
    core.start(QString::fromStdWString(root.wstring()));
    REQUIRE(pump([&] { return phase == QStringLiteral("offline"); }));
    pump([] { return false; }, std::chrono::seconds(8));  // pierwsza proba kanalu zdarzen tez za nami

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
    CHECK_FALSE(pump([&] { return phase == QStringLiteral("ready"); }, std::chrono::seconds(3)));
    core.wake();
    CHECK(pump([&] { return phase == QStringLiteral("ready"); }, std::chrono::seconds(20)));
}

TEST_CASE("8-104: program w niedozwolonym folderze mowi dlaczego", "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
    QString phase;
    QString why;
    QObject::connect(&core, &es::ui::ClientCore::phaseChanged, [&](const QString& p, const QString& m) {
        phase = p;
        why = m;
    });
    core.start(QStringLiteral("wzgledny"));
    CHECK(phase == QStringLiteral("failed"));
    CHECK_FALSE(why.isEmpty());
}

TEST_CASE("A1-3: okladki i kolekcje pokazuja sie w trakcie pobierania, nie dopiero po calosci",
          "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    Fixture f;
    {
        es::db::Database sdb = open_server_db(f);
        es::srv::infra::LibraryStore lib(sdb);
        es::srv::infra::MediaStore store(f.dir.path / "server" / "media", sdb);
        for (int i = 0; i < 60; ++i) {  // trzy porcje po 25
            const std::string n = std::to_string(100 + i);
            es::srv::domain::Game g;
            g.title = "Gra " + n;
            g.sort_title = "gra " + n;
            const auto game = lib.save_game(g, n).value().id;
            es::srv::infra::ReencodedImage img;
            img.source_sha256 = es::crypto::sha256("okladka" + n);
            img.mime = "image/webp";
            img.w = 300;
            img.h = 400;
            img.variants.push_back({es::api::MediaVariant::orig, {n.begin(), n.end()}});
            const auto pic = store.add(img).value();
            REQUIRE(store.link(game, es::api::MediaKind::cover, pic, es::api::MediaSource::gog, true)
                        .has_value());
        }
    }
    const auto root = f.dir.path / "klient";
    const auto client = infra::ClientRoot::open(root).value();
    auto id = enrolled(f);
    {
        es::db::Database sdb = open_server_db(f);
        REQUIRE(sdb.execute("INSERT INTO user_collections(user_id, name, game, member) SELECT id, 'Wieczor', "
                            "'gog:100', 1 FROM users")
                    .has_value());
    }
    REQUIRE(infra::save_device(client.device_file(), id).has_value());
    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
    double done = 0;
    double total = 0;
    bool early = false;
    std::optional<bool> groups_early;
    std::size_t covers = 0;
    QObject::connect(&core, &es::ui::ClientCore::jobProgress, [&](const QString& title, double d, double t) {
        if (title == QStringLiteral("Pobieranie grafik")) {
            done = d;
            total = t;
        }
    });
    QObject::connect(&core, &es::ui::ClientCore::libraryLoaded, [&](const es::ui::LibraryItems& items) {
        covers = static_cast<std::size_t>(
            std::ranges::count_if(*items, [](const auto& g) { return g.cover_sha256.has_value(); }));
        early = early || (covers > 0 && done < total);
    });
    QObject::connect(&core, &es::ui::ClientCore::groupsLoaded, [&](const es::ui::LibraryGroupsPtr& g) {
        if (!groups_early && !g->collections.empty()) {
            groups_early = total == 0 || done < total;
        }
    });
    core.start(QString::fromStdWString(root.wstring()));
    REQUIRE(pump([&] { return covers == 60 && groups_early.has_value(); }));
    CHECK(early);
    CHECK(groups_early == true);
}

TEST_CASE("8-43: zainstalowane gry widac, zanim serwer potwierdzi gracza", "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    Fixture f;
    const auto root = f.dir.path / "klient";
    {
        const auto client = infra::ClientRoot::open(root).value();
        auto dead = enrolled(f);
        dead.endpoints.front().port = 1;  // serwer zamilkł zaraz po rejestracji
        REQUIRE(infra::save_device(client.device_file(), dead).has_value());
        auto db = infra::open_client_db(client.data() / "client.sqlite").value();
        REQUIRE(db.execute("INSERT INTO settings(key, value) VALUES('account.check', '1')").has_value());
        REQUIRE(db.execute("INSERT INTO packages_installed(package_id, state) VALUES('gog:100', 'installed')")
                    .has_value());
        es::api::LibraryItem have;
        have.id = "gog:100";
        have.title = have.sort_title = "Mam";
        es::api::LibraryItem other;
        other.id = "gog:101";
        other.title = other.sort_title = "Nie mam";
        es::api::LibraryPage page;
        page.upserts = {have, other};
        REQUIRE(infra::LibraryCache(db).apply(page, true).has_value());
    }
    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
    QString phase;
    std::vector<std::string> games;
    int lists = 0;
    QObject::connect(&core, &es::ui::ClientCore::phaseChanged,
                     [&](const QString& p, const QString&) { phase = p; });
    QObject::connect(&core, &es::ui::ClientCore::libraryLoaded, [&](const es::ui::LibraryItems& items) {
        ++lists;
        games.clear();
        for (const auto& g : *items) {
            games.push_back(g.id);
        }
    });
    core.start(QString::fromStdWString(root.wstring()));
    REQUIRE(pump([&] { return phase == QStringLiteral("offline"); }));
    CHECK(games == std::vector<std::string>{"gog:100"});
    pump([] { return false; }, std::chrono::seconds(4));  // pierwsza próba i zegar 3 s już za nami
    const int before = lists;
    pump([] { return false; }, std::chrono::seconds(2));  // kolejne próby nie przeładowują listy
    CHECK(lists == before);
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
    std::optional<bool> found;
    QObject::connect(&core, &es::ui::ClientCore::jobFinished, [&](bool ok, const QString&) { found = ok; });
    core.findSeries();
    CHECK(found == false);  // 8-84: bez serwera komunikat, a poprawka gracza zostaje
    CHECK(groups->series.size() == 1);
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
        REQUIRE(pump([&] { return one.phase == QStringLiteral("ready"); }));  // jeden gracz: bez pytania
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
        REQUIRE(pump([&] { return asked.phase == QStringLiteral("ready"); }));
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
        REQUIRE(pump([&] { return asked.phase == QStringLiteral("ready"); }));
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
        CHECK(pump([&] { return back.phase == QStringLiteral("ready"); }));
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
        REQUIRE(pump([&] { return add.phase == QStringLiteral("ready"); }));
        auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
        CHECK(db.query_text("SELECT title FROM art_match").value() == "Gra");  // kopia przetrwała rejestrację
    }
    {
        Run two(root);
        REQUIRE(two.phase == QStringLiteral("accounts"));
        REQUIRE(two.players.size() == 2);
        two.core.choosePlayer(2, {});
        CHECK(pump([&] { return two.phase == QStringLiteral("ready"); }));
        CHECK(two.player["others"].toInt() == 1);
        two.core.removePlayer(0);
        CHECK(two.relaunch);
        CHECK(two.player["others"].toInt() == 1);  // znika dopiero przy starcie
    }
    Run last(root);
    CHECK(pump([&] { return last.phase == QStringLiteral("ready"); }));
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
        core.setCollection("gog:8", "Teraz", true);
        bool ended = false;
        QObject::connect(&core, &es::ui::ClientCore::playEnded,
                         [&](const QString&, bool ok) { ended = !ok; });
        core.install("gog:8", {}, false, {}, {});
        CHECK(log.size() == 1);
        ended = false;
        core.play("gog:8");  // ma już zadanie w kolejce: Deck i tak dostaje odpowiedź
        CHECK(ended);
        bool enrolling = false;
        QObject::connect(&core, &es::ui::ClientCore::enrollOpened, [&] { enrolling = true; });
        core.startEnroll();
        CHECK_FALSE(enrolling);  // łączenie od nowa nie przerywa instalacji

        REQUIRE(pump([&] { return log.size() == 4; }));
        CHECK(log == std::vector<std::string>{"start gog:7", "koniec", "start gog:8", "koniec"});
        CHECK(pump(
            [&] { return opened == "gog:8"; }));  // koniec pierwszej instalacji nie podmienił otwartej strony
        CHECK(state_of("7") == "installed");
        CHECK(state_of("8") == "installed");

        // Własny folder gier i powrót do domyślnego.
        QVariantMap places;
        QObject::connect(&core, &es::ui::ClientCore::foldersLoaded,
                         [&](const QVariantMap& m) { places = m; });
        const auto own = f.dir.path / "inne gry";
        std::filesystem::create_directories(own);
        core.setSetting("dir.games", QString::fromStdWString(own.generic_wstring()));
        CHECK(places["dir.games"].toMap()["custom"].toBool());
        core.setSetting("dir.games", "games");
        CHECK_FALSE(places["failed"].toBool());
        CHECK_FALSE(places["dir.games"].toMap()["custom"].toBool());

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

TEST_CASE("8-66: kolejnosc kolejki decyduje, co pracuje", "[fast][client]") {
    es::ui::GameQueue q;
    const auto add = [&](const char* game) { q.add({.game = game}); };
    const auto next = [&] { return q.next() == nullptr ? QString() : q.next()->game; };
    CHECK(next().isEmpty());
    add("a");
    add("b");
    add("c");
    q.next()->running = q.next()->started = true;
    CHECK_FALSE(q.must_yield());
    q.change("b", "first");
    CHECK(next() == "b");
    CHECK(q.must_yield());  // a ustępuje i zostaje druga
    q.change("b", "down");
    CHECK(next() == "a");
    CHECK_FALSE(q.must_yield());
    q.change("a", "pause");
    CHECK(q.must_yield());
    q.find("a")->running = false;
    q.change("b", "cancel");  // niezaczęta: znika
    CHECK(next() == "c");
    q.change("a", "cancel");  // zaczęta: jeszcze raz, żeby posprzątać
    CHECK(next() == "a");
    q.remove("a");
    q.change("c", "pause");
    CHECK(q.next() == nullptr);
    q.change("c", "resume");
    q.find("c")->playing = q.find("c")->running = true;
    add("d");
    q.change("d", "first");
    CHECK_FALSE(q.must_yield());  // uruchomionej gry kolejka nie przerywa
}

TEST_CASE("8-68: uruchamiana gra wyprzedza pobieranie, ktore potem wraca", "[fast][client]") {
    es::ui::GameQueue q;
    q.add({.game = "a"});
    q.next()->running = q.next()->started = true;
    q.add({.game = "gra", .playing = true});
    CHECK(q.must_yield());
    q.find("a")->running = false;
    CHECK(q.next()->game == "gra");
    q.find("gra")->running = true;
    q.change("a", "first");
    CHECK_FALSE(q.must_yield());
    q.remove("gra");
    CHECK(q.next()->game == "a");
    CHECK_FALSE(q.next()->paused);
}

TEST_CASE("8-99: po zamknieciu emulatora bez gry zadanie sie konczy", "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    Fixture f;
    publish(f,
            {{"retroarch.exe", {read_file(std::filesystem::path(ES_LAUNCH_PROBE))}},
             {"retroarch.cfg", {"x"}, false, true}},
            "r1", 60'000, "emu:retroarch:nightly", "RetroArch");
    const auto root = f.dir.path / "klient";
    {
        const auto client = infra::ClientRoot::open(root).value();
        REQUIRE(infra::save_device(client.device_file(), enrolled(f)).has_value());
        es::cli::app::Session session(enrolled(f), quick());
        auto db = infra::open_client_db(client.data() / "client.sqlite").value();
        es::cli::app::PackageInstaller installer(session, db, client);
        es::cli::app::RuntimeProvisioner provisioner(session, installer, db);
        REQUIRE(provisioner.install("emu:retroarch:nightly", {}).has_value());
    }
    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
    bool ready = false;
    bool opened = false;
    std::vector<std::pair<bool, std::string>> ends;
    QObject::connect(&core, &es::ui::ClientCore::phaseChanged,
                     [&](const QString& phase) { ready = phase == QStringLiteral("ready"); });
    QObject::connect(&core, &es::ui::ClientCore::jobProgress, [&](const QString& text) {
        opened = opened || text == QStringLiteral("Emulator otwarty");
    });
    QObject::connect(&core, &es::ui::ClientCore::jobFinished, [&](bool ok, const QString& m) {
        if (opened) {
            ends.emplace_back(ok, m.toStdString());
        }
    });
    core.start(QString::fromStdWString(root.wstring()));
    REQUIRE(pump([&] { return ready; }));
    core.openEmulator("retroarch||nightly");
    REQUIRE(pump([&] { return !ends.empty(); }));
    CHECK(ends.front() == std::pair<bool, std::string>{true, ""});
}

TEST_CASE("A4: wybrany emulator pobiera sie, gdy tylko serwer go ma", "[client]") {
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
    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
    bool ready = false;
    QObject::connect(&core, &es::ui::ClientCore::phaseChanged,
                     [&](const QString& phase) { ready = phase == QStringLiteral("ready"); });
    core.start(QString::fromStdWString(root.wstring()));
    REQUIRE(pump([&] { return ready; }));
    core.chooseEmulator("emu:snes:0000000000000000", "snes9x|snes9x|nightly");
    const auto asked = std::chrono::steady_clock::now();
    pump([&] { return std::chrono::steady_clock::now() - asked > std::chrono::seconds(1); });
    publish(f, {{"snes9x_libretro.dll", {"rdzen"}}}, "c1", 60'000, "core:snes9x:nightly", "snes9x");
    auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
    REQUIRE(pump([&] {
        return db.query_text("SELECT state FROM packages_installed WHERE package_id = 'core:snes9x:nightly'")
                   .value() == "installed";
    }));
}

TEST_CASE("8-66: wstrzymanie, zmiana kolejnosci i anulowanie pobierania", "[fast][client]") {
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
    const auto state_of = [&](const std::string& id) {
        auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
        auto s = db.prepare("SELECT state FROM packages_installed WHERE package_id = ?1");
        REQUIRE(s.has_value());
        REQUIRE(s->bind_text(1, "gog:" + id).has_value());
        return s->step().value() ? s->column_text(0) : std::string();
    };
    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
    std::vector<std::string> log;
    QVariantList queue;
    QStringList errors;
    QObject::connect(&core, &es::ui::ClientCore::jobRunning, [&](bool on, const QString& game) {
        log.push_back(on ? "start " + game.toStdString() : "koniec");
    });
    QObject::connect(&core, &es::ui::ClientCore::queueLoaded, [&](const QVariantList& l) { queue = l; });
    QObject::connect(&core, &es::ui::ClientCore::jobFinished, [&](bool ok, const QString& m) {
        if (!ok) {
            errors << m;
        }
    });
    const auto shown = [&](int i) { return queue.value(i).toMap()["state"].toString(); };
    core.start(QString::fromStdWString(root.wstring()));

    // B przed A: A staje, B pobiera się całe, A wznawia się i kończy.
    core.install("gog:7", {}, false, {}, {});
    REQUIRE(pump([&] { return log.size() == 1; }));
    core.install("gog:8", {}, false, {}, {});
    CHECK(queue.size() == 2);
    core.changeQueue("gog:8", "first");
    CHECK(shown(1) == "yielding");
    REQUIRE(pump([&] { return queue.isEmpty(); }));
    CHECK(log == std::vector<std::string>{"start gog:7", "koniec", "start gog:8", "koniec", "start gog:7",
                                          "koniec"});
    CHECK(state_of("7") == "installed");
    CHECK(state_of("8") == "installed");

    // Wstrzymana zostaje na dysku i nie blokuje gry; łączenie od nowa czeka na pustą kolejkę.
    core.remove("gog:7", true, {});
    REQUIRE(pump([&] { return queue.isEmpty() && state_of("7").empty(); }));
    log.clear();
    core.install("gog:7", {}, false, {}, {});
    REQUIRE(pump([&] { return !state_of("7").empty(); }));
    core.changeQueue("gog:7", "pause");
    REQUIRE(pump([&] { return shown(0) == "paused"; }));
    REQUIRE(pump([&] { return log.size() == 2; }));
    CHECK(state_of("7") == "installing");
    bool enrolling = false;
    QObject::connect(&core, &es::ui::ClientCore::enrollOpened, [&] { enrolling = true; });
    CHECK(errors.isEmpty());
    core.startEnroll();
    CHECK_FALSE(enrolling);
    CHECK(errors.size() == 1);

    // 8-68: GRAJ przerywa pobieranie, a po grze (tu: nieudanym starcie) pobieranie samo wraca.
    log.clear();
    std::vector<std::string> ends;
    QObject::connect(&core, &es::ui::ClientCore::playEnded,
                     [&](const QString& game, bool) { ends.push_back(game.toStdString()); });
    core.changeQueue("gog:7", "resume");
    REQUIRE(pump([&] { return log.size() == 1; }));
    core.play("gog:8");
    CHECK(ends.empty());
    core.play("gog:7");  // sama się pobiera: odmowa
    CHECK(ends == std::vector<std::string>{"gog:7"});
    REQUIRE(pump([&] { return log.size() >= 5; }));
    CHECK(std::vector(log.begin(), log.begin() + 5) ==
          std::vector<std::string>{"start gog:7", "koniec", "start gog:8", "koniec", "start gog:7"});
    CHECK(ends == std::vector<std::string>{"gog:7", "gog:8"});
    REQUIRE(pump([&] { return queue.isEmpty(); }));
    CHECK(state_of("7") == "installed");

    // Anulowanie wstrzymanej usuwa pobrane pliki.
    core.remove("gog:7", true, {});
    REQUIRE(pump([&] { return queue.isEmpty() && state_of("7").empty(); }));
    core.install("gog:7", {}, false, {}, {});
    REQUIRE(pump([&] { return !state_of("7").empty(); }));
    core.changeQueue("gog:7", "pause");
    REQUIRE(pump([&] { return shown(0) == "paused"; }));
    core.changeQueue("gog:7", "cancel");
    REQUIRE(pump([&] { return queue.isEmpty(); }));
    CHECK(state_of("7").empty());
    core.install("gog:7", {}, false, {}, {});  // anulowanie nie przechodzi na następne zadanie
    REQUIRE(pump([&] { return queue.isEmpty(); }));
    CHECK(state_of("7") == "installed");

    // Koniec sesji: wstrzymane zadanie znika, więc można połączyć się od nowa.
    core.remove("gog:7", true, {});
    REQUIRE(pump([&] { return queue.isEmpty() && state_of("7").empty(); }));
    core.install("gog:7", {}, false, {}, {});
    REQUIRE(pump([&] { return !state_of("7").empty(); }));
    core.changeQueue("gog:7", "pause");
    REQUIRE(pump([&] { return shown(0) == "paused"; }));
    QString phase;
    QObject::connect(&core, &es::ui::ClientCore::phaseChanged, [&](const QString& p) { phase = p; });
    {
        auto db = open_server_db(f);
        REQUIRE(db.execute("UPDATE devices SET state = 'revoked', revoked_at = 1").has_value());
    }
    REQUIRE(pump([&] { return phase == "enroll"; }));
    CHECK(queue.isEmpty());
    core.startEnroll();
    CHECK(enrolling);
}

TEST_CASE("8-36: wolny serwer nie zatrzymuje polecen, a stara sesja nie zmienia nowej", "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);

    Fixture f;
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
    SlowNet net(f.port());
    const auto root = f.dir.path / "klient";
    {
        const auto client = infra::ClientRoot::open(root).value();
        auto id = enrolled(f);
        id.endpoints.front().port = net.port();
        REQUIRE(infra::save_device(client.device_file(), id).has_value());
    }
    es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
    QString phase;
    QStringList phases;
    QStringList opened;
    QString sort;
    QString languages;
    es::ui::LibraryGroupsPtr groups;
    using es::ui::ClientCore;
    QObject::connect(&core, &ClientCore::phaseChanged, [&](const QString& p, const QString&) {
        phase = p;
        phases.append(p);
    });
    QObject::connect(&core, &ClientCore::gameLoaded,
                     [&](const QVariantMap& g) { opened.append(g["gameId"].toString()); });
    QObject::connect(&core, &ClientCore::groupsLoaded,
                     [&](const es::ui::LibraryGroupsPtr& g) { groups = g; });
    QObject::connect(&core, &ClientCore::settingsLoaded, [&](const QVariantMap& m) {
        sort = m["sort"].toString();
        languages = m["languages"].toString();
    });
    core.start(QString::fromStdWString(root.wstring()));
    REQUIRE(pump([&] { return phase == QStringLiteral("ready"); }));
    REQUIRE(pump([&] { return !languages.isEmpty(); }));  // języki konta wczytane z serwera
    const auto waiting = [&] {
        auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
        return db
            .query_text(
                "SELECT (SELECT count(*) FROM collections WHERE pending = 1) + (SELECT count(*) FROM series "
                "WHERE pending = 1) + (SELECT count(*) FROM setting_pending)")
            .value();
    };

    constexpr int kDelay = 400;
    net.delay = kDelay;
    using Clock = std::chrono::steady_clock;
    Clock::duration worst{0};
    const auto timed = [&](const std::function<void()>& f_) {
        const auto from = Clock::now();
        f_();
        worst = std::max(worst, Clock::now() - from);
    };
    // Każde polecenie, które rozmawia z serwerem, oddaje wątek od razu.
    timed([&] { core.openGame("gog:100"); });
    timed([&] { core.openGame("gog:101"); });
    timed([&] { core.setCollection("gog:100", "Wieczor", true); });
    timed([&] { core.setSeries("gog:100", "own", "Pierwsza"); });
    timed([&] { core.setSetting("library.sort", "new"); });
    timed([&] { core.chooseVersion("gog:100", ""); });
    timed([&] { core.chooseTask("gog:100", "x"); });
    timed([&] { core.chooseEmulator("gog:100", "x"); });
    timed([&] { core.openSystemEmulators(); });
    timed([&] { core.chooseSystemEmulator("psx", ""); });
    timed([&] { core.openSaves("gog:100"); });
    timed([&] { core.openEmuSettings(); });
    timed([&] { core.chooseArt("gog:100", "cover", false, "", ""); });
    timed([&] { core.decideDevice(12345, false); });
    timed([&] { core.setSetting("account.languages", "pl"); });
    timed([&] { core.checkUpdatesNow(); });
    CHECK(groups->collections.size() == 1);  // zmiana lokalna widoczna od razu
    CHECK(sort == "new");
    core.setSetting("account.languages", "pl,de");
    core.setSetting("library.sort", "title");  // inne ustawienie nie cofa wyboru w drodze na serwer
    CHECK(languages == "pl,de");

    // Zmiana w czasie wysyłania poprzedniej nie ginie.
    for (int i = 0; i < 12; ++i) {
        const auto until = Clock::now() + std::chrono::milliseconds(150);
        while (Clock::now() < until) {
            timed([] { QCoreApplication::processEvents(QEventLoop::AllEvents, 5); });
        }
        timed([&] { core.setCollection("gog:100", "Wieczor", i % 2 != 0); });
        timed([&] { core.setSetting("library.sort", i % 2 != 0 ? "old" : "size"); });
        timed([&] { core.setSeries("gog:100", "own", i % 2 != 0 ? "Druga" : "Trzecia"); });
    }
    CHECK(worst < std::chrono::milliseconds(kDelay));
    REQUIRE(pump([&] { return waiting() == "0"; }));
    {
        auto db = open_server_db(f);
        CHECK(db.query_text("SELECT member FROM user_collections WHERE name = 'Wieczor'").value() == "1");
        CHECK(db.query_text("SELECT value FROM user_settings WHERE key = 'library.sort'").value() == "old");
        CHECK(db.query_text("SELECT series FROM game_series WHERE user_id > 0")
                  .value()
                  .value_or("")
                  .find("Druga") != std::string::npos);
    }
    CHECK(sort == "old");
    CHECK(pump([&] { return !opened.isEmpty(); }));
    CHECK_FALSE(opened.contains("gog:100"));  // odpowiedź na wcześniejsze kliknięcie jest już nieważna

    // Koniec sesji w trakcie zapytania: bez czekania i bez późniejszych wyników.
    opened.clear();
    core.openGame("gog:100");
    const auto from = Clock::now();
    core.startEnroll();
    CHECK(Clock::now() - from < std::chrono::milliseconds(kDelay));
    phases.clear();
    pump([] { return false; }, std::chrono::milliseconds(5 * kDelay));
    CHECK(phases.isEmpty());
    CHECK(opened.isEmpty());
    core.cancelEnroll();
    CHECK(pump([&] { return phase == QStringLiteral("ready"); }));
}

TEST_CASE("Polaczenie od nowa: niewyslane ustawienia zostaja tylko przy tym samym koncie", "[fast][client]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    Fixture f;
    const auto on_server = [&] {
        auto db = open_server_db(f);
        return db.query_text("SELECT value FROM user_settings WHERE key = 'library.sort'")
            .value()
            .value_or("");
    };
    struct Case {
        const char* folder;
        const char* player;  // nazwa zapamiętana na komputerze
        bool same_id;
        const char* sort;
        const char* expected;
    };
    for (const Case& c :
         {Case{"ten sam", "dawna nazwa", true, "old", "old"}, Case{"inny", "alice", false, "size", "old"}}) {
        INFO(c.folder);
        const auto root = f.dir.path / c.folder;
        QString phase;
        const auto watch = [&](es::ui::ClientCore& core) {
            phase.clear();
            QObject::connect(&core, &es::ui::ClientCore::phaseChanged,
                             [&](const QString& p, const QString&) { phase = p; });
            core.start(QString::fromStdWString(root.wstring()));
        };
        const auto id = enrolled(f);
        {
            const auto client = infra::ClientRoot::open(root).value();
            REQUIRE(infra::save_device(client.device_file(), id).has_value());
        }
        {
            es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
            watch(core);
            REQUIRE(pump([&] { return phase == QStringLiteral("ready"); }));
        }
        {
            auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
            auto rename = db.prepare("UPDATE accounts SET name = ?1");
            REQUIRE(rename.has_value());
            REQUIRE(rename->bind_text(1, std::string(c.player)).has_value());
            REQUIRE(rename->step().has_value());
        }
        if (!c.same_id) {
            auto keys = es::storage::SecretStore::open(root / "data" / "keys.bin").value();
            auto owner = es::cli::app::keys_owner(keys).value();
            ++owner.user_id;
            REQUIRE(es::cli::app::claim_keys(keys, owner).has_value());
        }
        {
            const auto client = infra::ClientRoot::open(root).value();
            auto dead = id;
            dead.endpoints.front().port = 1;  // serwer niedostępny: zmiana czeka
            REQUIRE(infra::save_device(client.device_file(), dead).has_value());
        }
        es::ui::ClientCore core(nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac);
        watch(core);
        REQUIRE(pump([&] { return phase == QStringLiteral("offline"); }));
        core.setSetting("library.sort", c.sort);
        core.startEnroll();
        REQUIRE(phase == QStringLiteral("enroll"));
        core.enroll(QString::fromStdString("esn-enroll:?host=127.0.0.1&port=" + std::to_string(f.port()) +
                                           "&code=" + f.code().code + "&fp=" + f.server->spki_sha256()),
                    {}, {}, "Laptop");
        REQUIRE(pump([&] { return phase == QStringLiteral("ready"); }));
        const auto waiting = [&] {
            auto db = infra::open_client_db(root / "data" / "client.sqlite").value();
            return db.query_text("SELECT count(*) FROM setting_pending").value();
        };
        REQUIRE(pump([&] { return waiting() == "0"; }));
        CHECK(on_server() == c.expected);
    }
}

TEST_CASE("8-65: klucze przechodza na nowy komputer przez ekran ustawien", "[fast][client][vault]") {
    int argc = 1;
    char name[] = "es_ui_core_tests";
    char* argv[] = {name, nullptr};
    const QCoreApplication app(argc, argv);
    using es::ui::ClientCore;

    Fixture f;
    struct Pc {
        ClientCore core{nullptr, std::chrono::milliseconds(200), std::nullopt, no_uac};
        QString phase;
        QString dir;
        QVariantMap vault;
        QVariantList sources;
        explicit Pc(const std::filesystem::path& root) {
            QObject::connect(&core, &ClientCore::phaseChanged,
                             [this](const QString& p, const QString&) { phase = p; });
            QObject::connect(&core, &ClientCore::playerOpened,
                             [this](const QVariantMap&, const QString& d) { dir = d; });
            QObject::connect(&core, &ClientCore::vaultLoaded, [this](const QVariantMap& m) { vault = m; });
            QObject::connect(&core, &ClientCore::artSourcesLoaded,
                             [this](const QVariantList& l) { sources = l; });
            core.start(QString::fromStdWString(root.wstring()));
            REQUIRE(pump([this] { return phase == QStringLiteral("ready"); }));
        }
        [[nodiscard]] bool is(const char* state) const {
            return vault["state"].toString() == QLatin1String(state) && !vault["busy"].toBool();
        }
        [[nodiscard]] bool ready(const char* id) const {
            return std::ranges::any_of(sources, [&](const QVariant& s) {
                return s.toMap()["id"].toString() == QLatin1String(id) && s.toMap()["ready"].toBool();
            });
        }
    };
    const auto root_a = f.dir.path / "a";
    const auto root_b = f.dir.path / "b";
    for (const auto& root : {root_a, root_b}) {
        const auto client = infra::ClientRoot::open(root).value();
        REQUIRE(infra::save_device(client.device_file(), enrolled(f)).has_value());
    }
    std::filesystem::path keys;
    {
        const Pc a(root_a);
        REQUIRE(pump([&] { return a.is("off"); }));
        keys = std::filesystem::path(a.dir.toStdWString()) / "keys.bin";
    }
    REQUIRE(
        es::storage::SecretStore::open(keys).value().set("art.iidb", es::storage::SecretValue("zmyslony")));

    QString code;
    {
        Pc a(root_a);
        REQUIRE(pump([&] { return a.is("off"); }));
        a.core.startVault();
        a.core.startVault();  // podwójne naciśnięcie nie psuje pierwszego
        REQUIRE(pump([&] { return a.is("on"); }));
        pump([] { return false; }, std::chrono::seconds(2));
        REQUIRE(a.is("on"));
        code = a.vault["code"].toString();
        CHECK(code.size() >= 32);
        a.core.hideVaultCode();
        CHECK(a.vault["code"].toString().isEmpty());
    }
    Pc b(root_b);
    REQUIRE(pump([&] { return b.is("locked"); }));  // widać bez pytania gracza
    CHECK_FALSE(b.ready("iidb"));
    b.core.joinVault("0000-0000");
    REQUIRE(pump([&] { return b.vault["failed"].toBool() && b.is("locked"); }));
    b.core.joinVault(code.toLower());
    REQUIRE(pump([&] { return b.is("on"); }));
    CHECK(b.ready("iidb"));

    b.core.removeArtKey("iidb");
    REQUIRE(pump([&] { return b.is("on") && !b.ready("iidb"); }));
    pump([] { return false; }, std::chrono::seconds(1));
    b.core.deleteVault("zle-haslo-konta");
    REQUIRE(pump([&] { return b.vault["failed"].toBool() && b.is("on"); }));
    b.core.deleteVault(QString::fromStdString(kHaslo));
    REQUIRE(pump([&] { return b.is("missing"); }));

    Pc a(root_a);
    REQUIRE(pump([&] { return a.is("missing"); }));
    CHECK(a.ready("iidb"));  // usunięcie z serwera nie rusza kluczy na komputerze
    a.core.leaveVault();
    REQUIRE(pump([&] { return a.is("off"); }));

    // Kod niezapisany przed połączeniem od nowa nie zostaje na ekranie; bez serwera widać dlaczego nic nie
    // działa.
    a.core.startVault();
    REQUIRE(pump([&] { return a.is("on") && !a.vault["code"].toString().isEmpty(); }));
    a.core.startEnroll();
    CHECK(a.vault["code"].toString().isEmpty());
    a.core.deleteVault("cokolwiek-dluzszego");
    CHECK(a.vault["failed"].toBool());
    CHECK_FALSE(a.vault["message"].toString().isEmpty());
}

TEST_CASE("A2: powiadomienie telefonu pokazuje trwajace pobieranie, a wstrzymane go nie trzyma", "[client]") {
    const auto job = [](const char* title, const char* state) {
        return QVariantMap{{QStringLiteral("gameTitle"), QString::fromUtf8(title)},
                           {QStringLiteral("title"), QStringLiteral("Instalacja")},
                           {QStringLiteral("state"), QString::fromUtf8(state)}};
    };
    using es::ui::download_notice;
    CHECK(download_notice({}, 1, 2).title.isEmpty());
    CHECK(download_notice({job("A", "paused")}, 1, 2).title.isEmpty());
    const auto running = download_notice({job("A", "waiting"), job("B", "running")}, 1, 4);
    CHECK(running.title == QStringLiteral("B"));
    CHECK(running.percent == 25);
    const auto waiting = download_notice({job("", "waiting")}, 1, 4);
    CHECK(waiting.title == QStringLiteral("Instalacja"));
    CHECK(waiting.percent == -1);
}
