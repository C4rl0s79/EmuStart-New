// Kanał zdarzeń bez sieci: kolejka połączenia (events.md §5) i hub (§4.3 delty, §4.9 i R3-07 kontrola
// uprawnień).
#include "es/srv/http/events.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::srv;
using namespace es::srv::http;
namespace api = es::api;

namespace {

const std::string kHasloTestowe = "bardzo-dlugie-haslo";  // skipcq: SCT-A000

QueuedFrame frame(api::EventType type, std::size_t size = 10) {
    return QueuedFrame{type, std::make_shared<const std::string>(std::string(size, 'x'))};
}

class FakeHasher final : public app::PasswordHasher {
public:
    std::string hash(std::string_view p) override { return "h:" + std::string(p); }
    bool verify(std::string_view stored, std::string_view p) override {
        return stored == "h:" + std::string(p);
    }
};

struct Sink final : EventSink {
    std::vector<QueuedFrame> frames;
    std::optional<std::uint16_t> closed;
    std::optional<QueuedFrame> last;
    void deliver(QueuedFrame f, std::int64_t /*rev*/) override { frames.push_back(std::move(f)); }
    void close(std::uint16_t code, std::optional<QueuedFrame> l) override {
        closed = code;
        last = std::move(l);
    }
};

struct Hub {
    infra::Database db;
    infra::AccountStore accounts;
    infra::LibraryStore library;
    FakeHasher hasher;
    app::UnixMs clock = 1'000'000;
    app::AuthService auth;
    EventHub hub;

    static infra::Database migrated() {
        auto db = infra::Database::open_memory();
        REQUIRE(db.has_value());
        REQUIRE(infra::migrate(*db, infra::server_migrations()).has_value());
        return std::move(*db);
    }
    Hub()
        : db(migrated()),
          accounts(db),
          library(db),
          auth(accounts, hasher, app::AuthConfig{std::string(32, 'a')}, [this] { return clock; }),
          hub(auth, library, EventHubOptions{2, 3, 1, std::chrono::milliseconds(60'000)},
              [this] { return clock; }) {}

    // (principal, access_token) nowego urządzenia konta `login`.
    std::pair<app::Principal, std::string> device(const std::string& login) {
        const auto user = accounts.find_user_by_login(login).value();
        const app::Id user_id =
            user ? user->first.id : auth.create_user(login, kHasloTestowe, api::UserRole::user).value();
        const auto code = auth.create_enroll_code(user_id, "local:x").value();
        const app::Peer peer{api::NetworkZone::private_, "192.168.1.5"};
        const auto enrolled =
            auth.enroll(api::EnrollRequest{login, kHasloTestowe, "PC", code.code}, peer).value();
        const auto token = auth.issue_access_token(*enrolled.device_token, peer).value();
        return {auth.authenticate(token.access_token).value(), token.access_token};
    }

    domain::Game add(const std::string& title) {
        domain::Game g;
        g.title = title;
        g.sort_title = title;
        return library.save_game(g, std::to_string(next_pid++)).value();
    }
    int next_pid = 100;
};

api::EventFrame parse(const QueuedFrame& f) {
    return api::parse_event_frame(api::wrap_event(f.type, 1, *f.data), api::kMaxServerFrame).value();
}

}  // namespace

TEST_CASE("FrameQueue: przepelnienie zastepuje zmiany biblioteki jedna podpowiedzia z biezacym rev",
          "[fast][events]") {
    FrameQueue q(4, std::size_t{1} << 20U);
    REQUIRE(q.push(frame(api::EventType::library_delta), 10) == FrameQueue::Push::queued);
    REQUIRE(q.push(frame(api::EventType::ping), 10) == FrameQueue::Push::queued);
    REQUIRE(q.push(frame(api::EventType::library_delta), 11) == FrameQueue::Push::queued);
    REQUIRE(q.push(frame(api::EventType::pong), 11) == FrameQueue::Push::queued);
    // Pełna: delty znikają, zostaje ping, pong i jedna podpowiedź; nowa delta odrzucona.
    CHECK(q.push(frame(api::EventType::library_delta), 12) == FrameQueue::Push::dropped);
    CHECK(q.size() == 3);
    // Kolejne delty tylko odświeżają `rev` podpowiedzi.
    CHECK(q.push(frame(api::EventType::library_delta), 15) == FrameQueue::Push::dropped);
    CHECK(q.size() == 3);
    CHECK(q.pop()->type == api::EventType::ping);
    CHECK(q.pop()->type == api::EventType::pong);
    const auto hint = q.pop();
    REQUIRE(hint.has_value());
    const auto parsed = std::get<api::ResyncHintEvent>(parse(*hint).data);
    CHECK(parsed.rev == 15);
    CHECK(parsed.reason == api::ResyncReason::queue_overflow);
    // Po wysłaniu podpowiedzi delty znów trafiają do kolejki.
    CHECK(q.push(frame(api::EventType::library_delta), 16) == FrameQueue::Push::queued);
}

TEST_CASE("FrameQueue 8-23: przed hello nic nie wchodzi do kolejki polaczenia", "[fast][events]") {
    FrameQueue q;
    q.start_with_hello();
    CHECK(q.push(frame(api::EventType::library_delta), 5) == FrameQueue::Push::dropped);
    CHECK(q.empty());
    REQUIRE(q.push(frame(api::EventType::hello), 6) == FrameQueue::Push::queued);
    REQUIRE(q.push(frame(api::EventType::library_delta), 7) == FrameQueue::Push::queued);
    CHECK(q.pop()->type == api::EventType::hello);
    CHECK(q.pop()->type == api::EventType::library_delta);
}

TEST_CASE("FrameQueue: kolejka pelna ramek spoza biblioteki to wolny odbiorca, limit bajtow",
          "[fast][events]") {
    FrameQueue q(2, std::size_t{1} << 20U);
    REQUIRE(q.push(frame(api::EventType::ping), 1) == FrameQueue::Push::queued);
    REQUIRE(q.push(frame(api::EventType::pong), 1) == FrameQueue::Push::queued);
    CHECK(q.push(frame(api::EventType::ping), 1) == FrameQueue::Push::slow_consumer);

    FrameQueue bytes(64, 100);
    REQUIRE(bytes.push(frame(api::EventType::ping, 60), 1) == FrameQueue::Push::queued);
    CHECK(bytes.push(frame(api::EventType::pong, 60), 1) == FrameQueue::Push::slow_consumer);
    bytes.push_unbounded(frame(api::EventType::device_revoked, 500));
    CHECK(bytes.bytes() > 100);
    bytes.clear();
    CHECK(bytes.empty());
}

TEST_CASE("EventHub: jedna delta na takt, from_rev z poprzedniej, usuniecia, brak ramki bez zmian",
          "[fast][events]") {
    Hub h;
    h.add("Start");
    auto sink = std::make_shared<Sink>();
    const auto [who, token] = h.device("alice");
    REQUIRE(h.hub.join(sink, who, token));
    h.hub.tick();  // pierwszy takt tylko zapamiętuje `rev`
    CHECK(sink->frames.empty());

    const auto a = h.add("A");
    const auto b = h.add("B");
    REQUIRE(h.library.delete_game(a.id).value());
    h.hub.tick();
    REQUIRE(sink->frames.size() == 1);
    const auto delta = std::get<api::LibraryDeltaEvent>(parse(sink->frames[0]).data);
    CHECK(delta.from_rev == a.rev - 1);
    CHECK(delta.rev == h.library.server_rev().value());
    REQUIRE(delta.upserts.size() == 1);
    CHECK(delta.upserts[0].id == b.key);
    CHECK(delta.deletes == std::vector<std::string>{a.key});

    h.hub.tick();
    CHECK(sink->frames.size() == 1);
    h.add("C");
    h.hub.tick();
    REQUIRE(sink->frames.size() == 2);
    CHECK(std::get<api::LibraryDeltaEvent>(parse(sink->frames[1]).data).from_rev == delta.rev);
}

TEST_CASE("EventHub: ponad 500 zmian to resync_hint delta_too_large", "[fast][events]") {
    Hub h;
    auto sink = std::make_shared<Sink>();
    const auto [who, token] = h.device("alice");
    REQUIRE(h.hub.join(sink, who, token));
    h.hub.tick();
    for (int i = 0; i < 501; ++i) {
        h.add("G" + std::to_string(i));
    }
    h.hub.tick();
    REQUIRE(sink->frames.size() == 1);
    const auto hint = std::get<api::ResyncHintEvent>(parse(sink->frames[0]).data);
    CHECK(hint.reason == api::ResyncReason::delta_too_large);
    CHECK(hint.rev == h.library.server_rev().value());
}

TEST_CASE("EventHub: limity polaczen na urzadzenie, lacznie i nieuwierzytelnionych", "[fast][events]") {
    Hub h;  // ≤ 2 na urządzenie, ≤ 3 łącznie, ≤ 1 nieuwierzytelnione na adres
    const auto [who, token] = h.device("alice");
    const auto [other, other_token] = h.device("bob");
    std::vector<std::shared_ptr<Sink>> sinks;
    for (int i = 0; i < 5; ++i) {
        sinks.push_back(std::make_shared<Sink>());
    }
    CHECK(h.hub.join(sinks[0], who, token));
    CHECK(h.hub.join(sinks[1], who, token));
    CHECK_FALSE(h.hub.join(sinks[2], who, token));
    CHECK(h.hub.join(sinks[3], other, other_token));
    CHECK_FALSE(h.hub.join(sinks[4], other, other_token));
    h.hub.leave(sinks[0].get());
    CHECK(h.hub.join(sinks[4], other, other_token));
    CHECK(h.hub.connections() == 3);

    CHECK(h.hub.enter_unauthenticated("10.0.0.1"));
    CHECK_FALSE(h.hub.enter_unauthenticated("10.0.0.1"));
    CHECK(h.hub.enter_unauthenticated("10.0.0.2"));
    h.hub.leave_unauthenticated("10.0.0.1");
    CHECK(h.hub.enter_unauthenticated("10.0.0.1"));
}

TEST_CASE("EventHub: kontrola uprawnien - uniewaznienie 4004, wylogowanie 4001, okres laski tokenu",
          "[fast][events]") {
    Hub h;
    const auto [revoked, revoked_token] = h.device("alice");
    const auto [logged_out, logged_out_token] = h.device("bob");
    const auto [expiring, expiring_token] = h.device("carol");
    auto s1 = std::make_shared<Sink>();
    auto s2 = std::make_shared<Sink>();
    auto s3 = std::make_shared<Sink>();
    REQUIRE(h.hub.join(s1, revoked, revoked_token));
    REQUIRE(h.hub.join(s2, logged_out, logged_out_token));
    REQUIRE(h.hub.join(s3, expiring, expiring_token));

    h.hub.revalidate();
    CHECK_FALSE(s1->closed);

    REQUIRE(h.auth.revoke_device(revoked.device.id).has_value());
    REQUIRE(h.auth.logout(logged_out_token).has_value());
    h.hub.revalidate();
    CHECK(s1->closed == api::ws_close::device_revoked);
    REQUIRE(s1->last.has_value());
    CHECK(std::get<api::DeviceRevokedEvent>(parse(*s1->last).data).device_id == revoked.device.id);
    CHECK(s2->closed == api::ws_close::unauthorized);  // wylogowanie przed wygaśnięciem: od razu
    CHECK_FALSE(s2->last.has_value());

    h.clock = expiring.token_expires_at + 1'000;  // token wygasł, ale okres łaski trwa
    h.hub.revalidate();
    CHECK_FALSE(s3->closed);

    h.clock = expiring.token_expires_at + 60'000;
    h.hub.revalidate();
    CHECK(s3->closed == api::ws_close::unauthorized);
    CHECK(h.hub.connections() == 0);
}

TEST_CASE("EventHub: gog.auth_required tylko do panelu - przy przejsciu stanu i po polaczeniu panelu",
          "[fast][events]") {
    Hub h;
    std::optional<api::GogAuthRequiredEvent> state;
    h.hub.set_gog([&state] { return state; });
    auto panel = std::make_shared<Sink>();
    h.hub.join_panel(panel);
    h.hub.tick();
    CHECK(panel->frames.empty());

    state = api::GogAuthRequiredEvent{1'000, "refresh token rejected"};
    h.hub.tick();
    h.hub.tick();  // raz na przejście
    REQUIRE(panel->frames.size() == 1);
    CHECK(panel->frames[0].type == api::EventType::gog_auth_required);
    CHECK(std::get<api::GogAuthRequiredEvent>(parse(panel->frames[0]).data) == *state);

    auto late = std::make_shared<Sink>();
    h.hub.join_panel(late);  // stan trwa: ramka od razu
    CHECK(late->frames.size() == 1);

    state.reset();
    h.hub.tick();
    state = api::GogAuthRequiredEvent{2'000, std::nullopt};  // nowe przejście
    h.hub.tick();
    CHECK(panel->frames.size() == 2);
    CHECK(late->frames.size() == 2);
}

TEST_CASE("EventHub: jobs_tick usuwa z sent_jobs_ zadania usuniete przez purge_finished", "[fast][events]") {
    Hub h;
    infra::JobStore jobs(h.db);
    h.hub.set_jobs(&jobs);
    auto panel = std::make_shared<Sink>();
    h.hub.join_panel(panel);

    // Zadanie z celem: czyszczenie zostawia tylko ostatnie zadanie okresowe bez celu (5d-7).
    const auto id = jobs.enqueue(api::ServerJobKind::gog_check, "1", 0, 100, 100).value();
    h.hub.tick();  // track the queued job before it is cancelled and purged
    const std::size_t before = panel->frames.size();
    REQUIRE(before >= 1);

    REQUIRE(jobs.cancel(id, 110).value());
    REQUIRE(jobs.purge_finished().value() == 1);
    h.hub.tick();  // usuwa id z sent_jobs_

    // A reused id with identical active state must emit again after purge.
    auto ins = h.db.prepare(
        "INSERT INTO jobs(id, kind, target, state, priority, next_run_at, attempts, progress_done, "
        "progress_total, created_at, updated_at) VALUES(?1, 'gc', '', 'queued', 0, 200, 0, 0, 0, 200, 200)");
    REQUIRE(ins.has_value());
    REQUIRE(ins->bind_int(1, id).has_value());
    REQUIRE(ins->step().has_value());
    h.hub.tick();
    CHECK(panel->frames.size() > before);
}
