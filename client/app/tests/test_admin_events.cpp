// Zdarzenia panelu (events.md §4.7, §4.10) przeciw prawdziwemu es-server w procesie testu: kanał
// `/admin/events` po named pipe, WebSocket klienta konta admin i zwykłego konta.
#include "server_fixture.hpp"

#include "es/api/events.hpp"
#include "es/net/events_client.hpp"

#include <functional>

using namespace es::cli;
using namespace es_cli_test;

namespace {

using Clock = std::chrono::steady_clock;

// Ramki kanału panelu do spełnienia `done` albo do końca limitu.
bool read_panel_until(ipc::PipeClient::Events& events,
                      const std::function<bool(const api::EventFrame&)>& done,
                      std::chrono::seconds limit = std::chrono::seconds(15)) {
    const auto deadline = Clock::now() + limit;
    while (Clock::now() < deadline) {
        auto text = events.read(std::chrono::milliseconds(200));
        REQUIRE(text.has_value());
        if (!*text) {
            continue;
        }
        const auto frame = api::parse_event_frame(**text, api::kMaxServerFrame);
        REQUIRE(frame.has_value());
        if (done(*frame)) {
            return true;
        }
    }
    return false;
}

// Ramki WebSocket klienta (z odpowiedzią na ping) przez `limit`; true = któraś spełniła `match`.
bool client_saw(net::EventsClient& ws, const std::function<bool(const api::EventFrame&)>& match,
                std::chrono::milliseconds limit) {
    const auto deadline = Clock::now() + limit;
    while (Clock::now() < deadline) {
        auto text = ws.read(std::chrono::milliseconds(100));
        REQUIRE(text.has_value());
        if (!*text) {
            continue;
        }
        const auto frame = api::parse_event_frame(**text, api::kMaxServerFrame);
        REQUIRE(frame.has_value());
        if (match(*frame)) {
            return true;
        }
    }
    return false;
}

net::EventsClient connect_events(app::Session& session) {
    const auto& id = session.identity();
    std::vector<net::Endpoint> eps;
    for (const auto& e : id.endpoints) {
        eps.push_back({e.host, e.port});
    }
    net::EventsClient ws(std::move(eps), id.spki_sha256, id.host);
    REQUIRE(ws.connect(session.access_token().value()).has_value());
    return ws;
}

bool is_enroll(const api::EventFrame& f) {
    return std::holds_alternative<api::EnrollRequestedEvent>(f.data);
}

}  // namespace

TEST_CASE("Zdarzenia panelu: device.enroll_requested do panelu i admina, nie do zwyklego konta; job.progress",
          "[fast][client]") {
    Fixture f;
    const auto boss = f.call(bhttp::verb::post, "users",
                             R"({"login":"szef","password":")" + kHaslo + R"(","role":"admin"})");
    REQUIRE(boss.result() == bhttp::status::created);
    const auto boss_id = std::to_string(api::parse_admin_user(boss.body()).value().id);
    auto panel_client =
        ipc::PipeClient::connect(f.pipe, ipc::current_process_image(), std::chrono::seconds(5));
    REQUIRE(panel_client.has_value());
    auto panel = panel_client->open_events();
    INFO((panel ? std::string("ok") : panel.error().message));
    REQUIRE(panel.has_value());

    // Urządzenie admina (kod dla konta szefa) i zwykłe urządzenie alice.
    auto code = api::parse_enroll_code_created(
                    f.call(bhttp::verb::post, "enroll-codes", R"({"user_id":)" + boss_id + "}").body())
                    .value();
    auto target = app::parse_enroll_uri(code.enroll_uri).value();
    target.endpoints.front().port = f.port();
    app::EnrollOptions o;
    o.http = quick();
    app::Session admin(app::enroll(target, {"szef", kHaslo, "Salon"}, o).value(), quick());
    app::Session user(enrolled(f), quick());
    auto admin_ws = connect_events(admin);
    auto user_ws = connect_events(user);
    const auto hello = [](const api::EventFrame& fr) {
        return std::holds_alternative<api::HelloEvent>(fr.data);
    };
    REQUIRE(client_saw(admin_ws, hello, std::chrono::seconds(5)));
    REQUIRE(client_saw(user_ws, hello, std::chrono::seconds(5)));

    // Zgłoszenie bez kodu: panel i admin dostają zdarzenie, panel zatwierdza, gdy nowe urządzenie czeka.
    auto pending = target;
    pending.code.reset();
    bool panel_saw = false;
    bool admin_saw = false;
    o.sleep = [&](std::chrono::seconds) {
        if (panel_saw) {
            return;
        }
        api::EnrollRequestedEvent ev;
        panel_saw = read_panel_until(*panel, [&](const api::EventFrame& fr) {
            if (const auto* e = std::get_if<api::EnrollRequestedEvent>(&fr.data)) {
                ev = *e;
                return true;
            }
            return false;
        });
        REQUIRE(panel_saw);
        CHECK(ev.login == "alice");
        CHECK(ev.device_name == "Telewizor");
        admin_saw = client_saw(admin_ws, is_enroll, std::chrono::seconds(5));
        REQUIRE(f.call(bhttp::verb::post, "enroll-requests/" + std::to_string(ev.request_id) + "/decision",
                       R"({"allow":true})")
                    .result() == bhttp::status::no_content);
    };
    REQUIRE(app::enroll(pending, {"alice", kHaslo, "Telewizor"}, o).has_value());
    CHECK(panel_saw);
    CHECK(admin_saw);
    CHECK_FALSE(client_saw(user_ws, is_enroll, std::chrono::milliseconds(800)));

    // Zadanie gc (nowe: 202, to samo już w kolejce: 200): panel dostaje jego stan, a pauza z panelu
    // daje od razu ramkę z nowym stanem (zmiana stanu bez limitu 1 Hz).
    const auto created = f.call(bhttp::verb::post, "jobs", R"({"kind":"gc"})");
    REQUIRE((created.result() == bhttp::status::accepted || created.result() == bhttp::status::ok));
    const auto job = api::parse_job(created.body()).value();
    const auto state_of_job = [&](api::ServerJobState want) {
        return read_panel_until(*panel, [&](const api::EventFrame& fr) {
            const auto* j = std::get_if<api::JobProgressEvent>(&fr.data);
            return j != nullptr && j->job_id == job.id && j->state == want;
        });
    };
    // `start_job` uruchamia gc od razu; na pustym magazynie może się skończyć przed pauzą, wtedy pauza daje
    // 409, a panel dostaje stan końcowy `completed`.
    const auto paused = job.state == api::ServerJobState::paused
                            ? bhttp::status::accepted
                            : f.call(bhttp::verb::post, "jobs/" + std::to_string(job.id) + "/pause").result();
    if (paused == bhttp::status::conflict) {
        CHECK(state_of_job(api::ServerJobState::completed));
        return;
    }
    REQUIRE(paused == bhttp::status::accepted);
    CHECK(state_of_job(api::ServerJobState::paused));
    REQUIRE(f.call(bhttp::verb::post, "jobs/" + std::to_string(job.id) + "/cancel").result() ==
            bhttp::status::accepted);
    // Stan końcowy zawsze wychodzi, także gdy przychodzi w jednym takcie z ramką innego zadania (np. nowego
    // gc z harmonogramu): obie ramki trafiają do pipe razem.
    CHECK(state_of_job(api::ServerJobState::cancelled));
}
