// Złożenie es-server: dane w katalogu serwera, stały server_id i pin, /info przez TLS, zadania w tle.
#include "es/api/dto.hpp"
#include "es/common/version.hpp"
#include "es/srv/admin_ipc/pipe.hpp"
#include "es/srv/infra/db_backup.hpp"
#include "es/srv/infra/db_recovery.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/migrations.hpp"
#include "es/srv/main/server.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/core/tcp_stream.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl/ssl_stream.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <thread>

using namespace es::srv::main;
namespace infra = es::srv::infra;
namespace asio = boost::asio;
namespace beast = boost::beast;
namespace bhttp = beast::http;

namespace {

struct Dir {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("es_server_test_" + std::to_string(std::random_device{}()));
    Dir() = default;
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

ServerConfig config_for(const Dir& dir) {
    ServerConfig c;
    c.data_dir = dir.path;
    c.name = "Test";
    c.hosts = {"127.0.0.1", "localhost"};
    c.private_listeners = {{"127.0.0.1", 0}};
    return c;
}

ServerOptions fast() {
    ServerOptions o;
    o.test_hashing = true;
    o.internet = false;
    o.job_tick = std::chrono::milliseconds(20);
    o.admin_pipe = std::nullopt;
    return o;
}

std::string get_info(const asio::ip::tcp::endpoint& ep) {
    asio::io_context ioc;
    asio::ssl::context ctx(asio::ssl::context::tls_client);
    ctx.set_verify_mode(asio::ssl::verify_none);  // pin sprawdzają testy TLS; tu chodzi o złożenie
    beast::ssl_stream<beast::tcp_stream> stream(ioc, ctx);
    beast::get_lowest_layer(stream).expires_after(std::chrono::seconds(5));
    beast::get_lowest_layer(stream).connect(ep);
    stream.handshake(asio::ssl::stream_base::client);
    bhttp::request<bhttp::string_body> req{bhttp::verb::get, "/api/v1/info", 11};
    req.set(bhttp::field::host, "127.0.0.1");
    bhttp::write(stream, req);
    beast::flat_buffer buf;
    bhttp::response<bhttp::string_body> res;
    bhttp::read(stream, buf, res);
    REQUIRE(res.result() == bhttp::status::ok);
    return res.body();
}

}  // namespace

TEST_CASE("Serwer: start na pustym katalogu, /info przez TLS, staly server_id i pin po restarcie",
          "[fast][server]") {
    const Dir dir;
    std::string id;
    std::string pin;
    {
        auto s = Server::start(config_for(dir), fast());
        REQUIRE(s.has_value());
        id = (*s)->server_id();
        pin = (*s)->spki_sha256();
        CHECK(id.size() == 32);
        CHECK(std::filesystem::exists(dir.path / "server.sqlite"));
        CHECK(std::filesystem::exists(dir.path / "secrets.bin"));
        CHECK(std::filesystem::exists(dir.path / "tls" / "cert.pem"));
        const auto info = es::api::parse_server_info(get_info((*s)->bound().at(0))).value();
        CHECK(info.server_id == id);
        CHECK(info.name == "Test");
        CHECK(info.spki_sha256 == pin);
        (*s)->stop();
    }
    auto again = Server::start(config_for(dir), fast());
    REQUIRE(again.has_value());
    CHECK((*again)->server_id() == id);
    CHECK((*again)->spki_sha256() == pin);
    // 5d-17: baza serwera w trybie WAL (nagłówek pliku: wersja zapisu 2), nie DELETE z pełnym fsync.
    std::ifstream f(dir.path / "server.sqlite", std::ios::binary);
    std::array<char, 20> head{};
    f.read(head.data(), head.size());
    CHECK(head[18] == 2);
    CHECK(head[19] == 2);
}

TEST_CASE("Serwer 7-23: drugi serwer na tych samych danych nie rusza", "[fast][server]") {
    const Dir dir;
    const auto first = Server::start(config_for(dir), fast());
    REQUIRE(first.has_value());
    const auto second = Server::start(config_for(dir), fast());
    REQUIRE_FALSE(second.has_value());
    CHECK(second.error().find("już działa") != std::string::npos);
}

TEST_CASE("Serwer 8-3: po cofnietej aktualizacji wraca baza sprzed niej", "[fast][server]") {
    const Dir dir;
    const auto db = dir.path / "server.sqlite";
    std::string id;
    {
        const auto s = Server::start(config_for(dir), fast());
        REQUIRE(s.has_value());
        id = (*s)->server_id();
    }
    REQUIRE(infra::make_backup({db, {}, dir.path / "backup"}, 1'798'027'200'000).has_value());
    {
        auto newer = infra::Database::open(db);
        REQUIRE(newer.has_value());
        REQUIRE(newer->execute("PRAGMA user_version = 9999").has_value());
    }
    REQUIRE(infra::make_backup({db, {}, dir.path / "backup"}, 1'798'027'260'000).has_value());  // już nowa

    CHECK_FALSE(Server::start(config_for(dir), fast()).has_value());  // zwykły start nic nie cofa sam
    CHECK(infra::newer_than_program(db));
    auto o = fast();
    o.failed_update = "0.2.0";
    o.update_started = 1'798'027'230'000;  // jedyna dobra kopia jest starsza: bez pytania nie wraca
    CHECK_FALSE(Server::start(config_for(dir), o).has_value());
    CHECK(infra::newer_than_program(db));
    o.update_started = 1'798'027'199'500;
    const auto s = Server::start(config_for(dir), o);
    REQUIRE(s.has_value());
    CHECK((*s)->server_id() == id);
}

TEST_CASE("Serwer 7-23: po naglym wylaczeniu uszkodzona baza wraca z kopii tylko za zgoda",
          "[fast][server]") {
    const Dir dir;
    const auto db = dir.path / "server.sqlite";
    const auto marker = dir.path / "serwer-pracuje";
    std::string id;
    {
        const auto s = Server::start(config_for(dir), fast());
        REQUIRE(s.has_value());
        id = (*s)->server_id();
        CHECK(std::filesystem::exists(marker));
        REQUIRE(infra::make_backup({db, {}, dir.path / "backup"}, 1'798'027'200'000).has_value());
    }
    CHECK_FALSE(std::filesystem::exists(marker));  // zwykłe zamknięcie

    std::ofstream(marker) << "";  // sprawna baza po nagłym wyłączeniu: start bez pytania
    auto o = fast();
    int asked = 0;
    bool agree = false;
    o.confirm_restore = [&](const RestoreOffer& offer) {
        ++asked;
        CHECK(offer.made == 1'798'027'200'000);
        return agree;
    };
    {
        const auto s = Server::start(config_for(dir), o);
        REQUIRE(s.has_value());
    }
    CHECK(asked == 0);
    CHECK_FALSE(std::filesystem::exists(marker));

    std::ofstream(marker) << "";
    const std::string junk(16384, 'x');
    std::ofstream(db, std::ios::binary | std::ios::trunc) << junk;
    const auto refused = Server::start(config_for(dir), o);
    CHECK_FALSE(refused.has_value());
    CHECK(asked == 1);
    CHECK(std::filesystem::exists(marker));  // następny start znowu sprawdzi
    std::ostringstream left;
    left << std::ifstream(db, std::ios::binary).rdbuf();
    CHECK(left.str() == junk);  // bez zgody nic nie zmienione

    agree = true;
    const auto restored = Server::start(config_for(dir), o);
    REQUIRE(restored.has_value());
    CHECK(asked == 2);
    CHECK((*restored)->server_id() == id);
}

TEST_CASE("Serwer 5d-25: dziennik bazy przenoszony do pliku w tle, gdy serwer dziala", "[fast][server]") {
    const Dir dir;
    auto o = fast();
    o.checkpoint_every = std::chrono::milliseconds(20);
    auto s = Server::start(config_for(dir), o);
    REQUIRE(s.has_value());
    // Sam plik bazy, bez `-wal`: `server.id` zapisany po migracjach jest w nim tylko po przeniesieniu.
    const std::string id = (*s)->server_id();
    bool found = false;
    for (int i = 0; i < 250 && !found; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        std::ifstream f(dir.path / "server.sqlite", std::ios::binary);
        std::ostringstream all;
        all << f.rdbuf();
        found = all.str().find(id) != std::string::npos;
    }
    CHECK(found);
}

TEST_CASE("Serwer: przerwane zadanie wraca do kolejki, watek w tle wykonuje gc i konczy sie przy stop",
          "[fast][server]") {
    const Dir dir;
    std::filesystem::create_directories(dir.path);
    {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        REQUIRE(infra::migrate(db, infra::server_migrations()).has_value());
        infra::JobStore jobs(db);
        const auto id = jobs.enqueue(es::api::ServerJobKind::gc, "", 0, 0, 0).value();
        REQUIRE(jobs.claim_due(0).value().has_value());  // „awaria” w trakcie: zostaje running
        CHECK(jobs.find(id).value()->state == es::api::ServerJobState::running);
    }
    auto s = Server::start(config_for(dir), fast());
    REQUIRE(s.has_value());
    // 60 s: pętla kończy się przy pierwszym kroku; pod ASan na obciążonym runnerze 10 s nie wystarczało (PR
    // #24).
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while ((*s)->job_steps() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    CHECK((*s)->job_steps() >= 1);
    (*s)->stop();
    (*s)->stop();  // idempotentne

    auto db = infra::Database::open(dir.path / "server.sqlite").value();
    // Przy pierwszym skanie folderów sprzątanie czeka na jego koniec (8-102): wtedy ma nowy termin.
    auto st = db.prepare(
        "SELECT COUNT(*) FROM jobs WHERE kind = 'gc' AND (state = 'completed' OR next_run_at > 0)");
    REQUIRE(st.has_value());
    REQUIRE(st->step().value());
    CHECK(st->column_int(0) >= 1);
}

TEST_CASE("Serwer 6b-19: skan ROM-ow po zmianie regul rozpoznawania", "[fast][server]") {
    const Dir dir;
    const auto count = [&dir](es::db::Sql sql) {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        return db.query_text(sql).value();
    };
    const auto start_and_stop = [&dir] {
        auto s = Server::start(config_for(dir), fast());
        REQUIRE(s.has_value());
        (*s)->stop();
    };
    constexpr es::db::Sql rules{"SELECT value FROM settings WHERE key = 'roms.rules_rev'"};
    start_and_stop();
    const auto current = count(rules);
    CHECK(current.has_value());
    CHECK(count("SELECT count(*) > 0 FROM jobs WHERE kind = 'rom_index'") == std::optional<std::string>("1"));
    {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        // Skan zakończony przed chwilą: sam termin dobowy nic by nie dodał.
        REQUIRE(
            db.execute(
                  "UPDATE jobs SET state = 'completed', updated_at = 9000000000000 WHERE kind = 'rom_index'")
                .has_value());
    }
    // Bez jutrzejszego wpisu harmonogramu, który pojawia się zależnie od chwili zatrzymania.
    constexpr es::db::Sql due{
        "SELECT count(*) FROM jobs WHERE kind = 'rom_index' AND next_run_at < 8000000000000"};
    const auto before = count(due);
    start_and_stop();
    CHECK(count(due) == before);
    {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        REQUIRE(db.execute("UPDATE settings SET value = '0' WHERE key = 'roms.rules_rev'").has_value());
        // Zwykły stan działającego serwera: jutrzejszy skan już czeka w kolejce.
        REQUIRE(infra::JobStore(db)
                    .enqueue(es::api::ServerJobKind::rom_index, "", 0, 9000000000000, 9000000000000)
                    .has_value());
    }
    start_and_stop();
    CHECK(count(due) != before);
    CHECK(count(rules) == current);
}

TEST_CASE("Serwer 8-74: skan z nowa platforma od razu zleca pobranie emulatora", "[fast][server]") {
    const Dir dir;
    const auto run = [&dir](bool scanned) {
        auto s = Server::start(config_for(dir), fast());
        REQUIRE(s.has_value());
        // Koniec skanu zleca liczenie sum, a emulatory zaraz po nim.
        for (int i = 0; scanned && i < 200; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            auto db = infra::Database::open(dir.path / "server.sqlite").value();
            const auto done = db.query_text(
                "SELECT 1 FROM jobs WHERE kind = 'rom_index' AND target = '' AND state = 'completed' AND "
                "updated_at < 8000000000000");
            if (done && *done) {
                break;
            }
        }
        (*s)->stop();
    };
    run(false);
    // Bez jutrzejszego wpisu harmonogramu.
    const auto checks = [&dir] {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        return db
            .query_text(
                "SELECT count(*) FROM jobs WHERE kind = 'emu_check' AND updated_at < 8000000000000 AND "
                "next_run_at <= updated_at")
            .value();
    };
    // 8-83: nowa wersja serwera sprawdza emulatory raz i od początku listy.
    const auto checked_by = [&dir] {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        return db.query_text("SELECT value FROM settings WHERE key = 'emu.checked_by'").value().value_or("");
    };
    CHECK(checked_by() == es::common::kVersion);
    {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        REQUIRE(db.execute("UPDATE settings SET value = 'stara' WHERE key = 'emu.checked_by'").has_value());
        REQUIRE(
            db.execute("INSERT OR REPLACE INTO job_checkpoints(job_id, key, value) SELECT id, 'item', '7' "
                       "FROM jobs WHERE kind = 'emu_check' AND target = '' LIMIT 1")
                .has_value());
    }
    run(false);
    CHECK(checked_by() == es::common::kVersion);
    {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        CHECK(db.query_text("SELECT count(*) FROM job_checkpoints WHERE value = '7'").value() == "0");
    }
    const auto rescan = [&dir](bool with_game) {
        auto db = infra::Database::open(dir.path / "server.sqlite").value();
        REQUIRE(db.execute("UPDATE jobs SET state = 'completed', updated_at = 9000000000000").has_value());
        REQUIRE(db.execute("UPDATE settings SET value = '0' WHERE key = 'roms.rules_rev'").has_value());
        if (with_game) {
            // Obok programu testowego nie ma katalogu systemów, więc gra wchodzi wprost do bazy.
            REQUIRE(db.execute("INSERT INTO systems(id, name) VALUES('nes', 'NES')").has_value());
            REQUIRE(db.execute("INSERT INTO system_defaults(system_id, choice_key, priority) "
                               "VALUES('nes', 'core:nestopia', 1)")
                        .has_value());
            REQUIRE(db.execute("INSERT INTO games(id, source, system_id, title, sort_title, rev, updated_at) "
                               "VALUES(1, 'emu', 'nes', 'A', 'a', 1, 1)")
                        .has_value());
            REQUIRE(
                db.execute("INSERT INTO rom_variants(id, game_id, system_id, name) VALUES(1, 1, 'nes', 'A')")
                    .has_value());
        }
    };
    rescan(false);
    run(true);
    CHECK(checks() == std::optional<std::string>("0"));  // pusta biblioteka: nic do pobrania
    rescan(true);
    run(true);
    CHECK(checks() == std::optional<std::string>("1"));
}

TEST_CASE("Serwer 5d-20: baza wczytana przed zadaniami i panelem - komunikat w oknie serwera",
          "[fast][server]") {
    const Dir dir;
    std::ostringstream captured;
    std::streambuf* old = std::cerr.rdbuf(captured.rdbuf());
    auto s = Server::start(config_for(dir), fast());
    std::cerr.rdbuf(old);
    REQUIRE(s.has_value());
    (*s)->stop();
    const std::string out = captured.str();
    const auto loading = out.find("wczytuje baze danych");
    const auto loaded = out.find("baza danych wczytana");
    REQUIRE(loading != std::string::npos);
    REQUIRE(loaded != std::string::npos);
    CHECK(loading < loaded);
    CHECK(out.find("panel administratora") != std::string::npos);
}

TEST_CASE("Serwer 5d-23: db_dir - istniejaca baza przeniesiona, dane i server_id zostaja", "[fast][server]") {
    const Dir dir;
    std::string id;
    {
        auto s = Server::start(config_for(dir), fast());
        REQUIRE(s.has_value());
        id = (*s)->server_id();
        (*s)->stop();
    }
    REQUIRE(std::filesystem::exists(dir.path / "server.sqlite"));
    auto c = config_for(dir);
    c.db_dir = dir.path / "osobna_macierz";
    {
        auto s = Server::start(c, fast());
        REQUIRE(s.has_value());
        CHECK((*s)->server_id() == id);  // ta sama baza
        (*s)->stop();
    }
    CHECK(std::filesystem::exists(dir.path / "osobna_macierz" / "server.sqlite"));
    CHECK_FALSE(std::filesystem::exists(dir.path / "server.sqlite"));
    for (const auto& e : std::filesystem::directory_iterator(dir.path / "osobna_macierz")) {
        CHECK(e.path().string().find(".przenoszenie") == std::string::npos);
    }
    auto again = Server::start(c, fast());  // drugi start: bez przenoszenia, ta sama baza
    REQUIRE(again.has_value());
    CHECK((*again)->server_id() == id);
}

TEST_CASE("Serwer 5d-23: przerwane przenoszenie bazy - nastepny start przenosi od nowa", "[fast][server]") {
    const Dir dir;
    std::string id;
    {
        auto s = Server::start(config_for(dir), fast());
        REQUIRE(s.has_value());
        id = (*s)->server_id();
        (*s)->stop();
    }
    auto c = config_for(dir);
    c.db_dir = dir.path / "osobna_macierz";
    std::filesystem::create_directories(*c.db_dir);
    // Stan po przerwaniu: obcy dziennik już pod nazwą docelową, baza jeszcze tymczasowa (ucięta).
    std::ofstream(*c.db_dir / "server.sqlite-wal", std::ios::binary) << "resztka";
    std::ofstream(*c.db_dir / "server.sqlite.przenoszenie", std::ios::binary) << "uciete";
    auto s = Server::start(c, fast());
    REQUIRE(s.has_value());
    CHECK((*s)->server_id() == id);
    CHECK_FALSE(std::filesystem::exists(dir.path / "server.sqlite"));
    CHECK_FALSE(std::filesystem::exists(*c.db_dir / "server.sqlite.przenoszenie"));
}

TEST_CASE("Serwer: zly katalog danych to blad startu, nie wyjatek", "[fast][server]") {
    const Dir dir;
    std::filesystem::create_directories(dir.path);
    {
        std::ofstream(dir.path / "plik") << "x";
    }
    ServerConfig c = config_for(dir);
    c.data_dir = dir.path / "plik";  // plik zamiast katalogu
    const auto s = Server::start(c, fast());
    REQUIRE_FALSE(s.has_value());
    CHECK_FALSE(s.error().empty());
}

TEST_CASE("Serwer: panel lokalny przez named pipe tworzy pierwsze konto administratora (T-08)",
          "[fast][server]") {
    namespace ipc = es::srv::admin_ipc;
    const Dir dir;
    ServerOptions o = fast();
    o.admin_pipe = LR"(\\.\pipe\es-server-admin-test-)" + std::to_wstring(std::random_device{}());
    o.admin_console_session = ipc::current_process_session;
    auto s = Server::start(config_for(dir), o);
    REQUIRE(s.has_value());

    auto client =
        ipc::PipeClient::connect(*o.admin_pipe, ipc::current_process_image(), std::chrono::seconds(5));
    REQUIRE(client.has_value());
    ipc::Request create{bhttp::verb::post, "/api/v1/admin/users", 11};
    create.set(bhttp::field::content_type, "application/json");
    create.body() =
        R"({"login":"root","password":"bardzo-dlugie-haslo","role":"admin"})";  // skipcq: SCT-A000
    create.prepare_payload();
    const auto created = client->send(create);
    REQUIRE(created.has_value());
    CHECK(created->result() == bhttp::status::created);
    CHECK(es::api::parse_admin_user(created->body()).value().login == "root");

    ipc::Request list{bhttp::verb::get, "/api/v1/admin/users", 11};
    const auto users = client->send(list);
    REQUIRE(users.has_value());
    CHECK(es::api::parse_admin_user_page(users->body()).value().items.size() == 1);
    ipc::Request unknown{bhttp::verb::get, "/api/v1/admin/nieznane", 11};
    CHECK(client->send(unknown).value().result() == bhttp::status::not_found);
}

TEST_CASE("Serwer 7-15: zmiana portu z panelu dziala od razu, zajety port zostawia stary nasluch",
          "[fast][server]") {
    namespace ipc = es::srv::admin_ipc;
    const Dir dir;
    std::filesystem::create_directories(dir.path);
    const auto free_port = [] {
        asio::io_context io;
        return asio::ip::tcp::acceptor(io, {asio::ip::make_address("127.0.0.1"), 0}).local_endpoint().port();
    };
    const std::string first = std::to_string(free_port());
    const auto file = dir.path / "es-server.json";
    {
        std::ofstream(file) << R"({"data_dir":")" << dir.path.generic_string()
                            << R"(","hosts":["127.0.0.1"],"private":[{"address":"127.0.0.1","port":)" << first
                            << "}]}";
    }
    ServerOptions o = fast();
    o.config_path = file;
    o.admin_pipe = LR"(\\.\pipe\es-server-admin-test-)" + std::to_wstring(std::random_device{}());
    o.admin_console_session = ipc::current_process_session;
    auto s = Server::start(load_config(file).value(), o);
    REQUIRE(s.has_value());
    auto client =
        ipc::PipeClient::connect(*o.admin_pipe, ipc::current_process_image(), std::chrono::seconds(5));
    REQUIRE(client.has_value());
    const auto put = [&](std::uint16_t port) {
        ipc::Request r{bhttp::verb::put, "/api/v1/admin/server/listen", 11};
        r.set(bhttp::field::content_type, "application/json");
        r.body() = R"({"address":"127.0.0.1","port":)" + std::to_string(port) + "}";
        r.prepare_payload();
        return client->send(r).value();
    };

    asio::io_context io;
    asio::ip::tcp::acceptor busy(io);
    busy.open(asio::ip::tcp::v4());
    busy.set_option(asio::detail::socket_option::boolean<SOL_SOCKET, SO_EXCLUSIVEADDRUSE>(true));
    busy.bind({asio::ip::make_address("127.0.0.1"), 0});
    busy.listen();
    CHECK(put(busy.local_endpoint().port()).result() == bhttp::status::unprocessable_entity);
    CHECK(std::to_string(load_config(file).value().private_listeners.front().port) == first);
    CHECK_FALSE(get_info({asio::ip::make_address("127.0.0.1"), static_cast<std::uint16_t>(std::stoi(first))})
                    .empty());

    const std::uint16_t next = free_port();
    const auto ok = put(next);
    REQUIRE(ok.result() == bhttp::status::ok);
    const auto info = es::api::parse_server_listen(ok.body()).value();
    CHECK(info.port == next);
    CHECK(info.local_only);
    CHECK_FALSE(get_info({asio::ip::make_address("127.0.0.1"), next}).empty());
    CHECK(load_config(file).value().private_listeners.front().port == next);

    // 8-114: przeładowanie stosuje też nazwę, nie tylko adresy.
    std::ofstream(file) << R"({"name":"Nowa nazwa","data_dir":")" << dir.path.generic_string()
                        << R"(","hosts":["127.0.0.1"],"private":[{"address":"127.0.0.1","port":)" << next
                        << "}]}";
    ipc::Request reload{bhttp::verb::post, "/api/v1/admin/server/reload", 11};
    reload.prepare_payload();
    CHECK(client->send(reload).value().result() == bhttp::status::ok);
    CHECK(get_info({asio::ip::make_address("127.0.0.1"), next}).find("Nowa nazwa") != std::string::npos);
}
