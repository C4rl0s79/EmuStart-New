// Ramki kanału zdarzeń (docs/api/events.md §3–4): round-trip, koperta z gotowego `data`, odrzucenia.
#include "es/api/events.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace es::api;

namespace {

LibraryItem item() {
    LibraryItem it;
    it.id = "gog:501";
    it.source = GameSource::gog;
    it.title = "Gra";
    it.sort_title = "gra";
    it.flags = {GameFlag::has_dlc};
    it.rev = 18239;
    return it;
}

}  // namespace

TEST_CASE("Ramki zdarzen: round-trip kazdego typu i koperta z gotowego data", "[fast][events]") {
    const std::vector<EventData> all = {
        HelloEvent{std::string(32, 'a'), 18234, 7, 3, UserRole::admin, NetworkZone::public_, 1764072000000},
        AuthEvent{"esa_" + std::string(43, 'A')},
        PingEvent{1764068400000},
        PongEvent{0},
        LibraryDeltaEvent{18234, 18240, {item()}, {"gog:77"}},
        ResyncHintEvent{20511, ResyncReason::queue_overflow},
        DeviceRevokedEvent{7},
        JobProgressEvent{88, ServerJobKind::gc, ServerJobState::running, 1048576, 73400320, "delete",
                         "gog:1207664663", 1764068400000},
        JobProgressEvent{90, ServerJobKind::client_release_check, ServerJobState::completed, 5, 5,
                         "wersja 0.1.956", std::nullopt},
        JobProgressEvent{89, ServerJobKind::gc, ServerJobState::completed, 5, 5, std::nullopt, std::nullopt},
        EnrollRequestedEvent{12, "ania", "Laptop", 1764069000000}};
    std::int64_t seq = 1;
    for (const EventData& d : all) {
        const EventFrame frame{seq++, d};
        const std::string json = to_json(frame);
        INFO(json);
        CHECK(json == wrap_event(type_of(d), frame.seq, event_data(d)));
        const auto parsed = parse_event_frame(json, kMaxServerFrame);
        REQUIRE(parsed.has_value());
        CHECK(*parsed == frame);
    }
    CHECK(to_json(EventFrame{9, LibraryDeltaEvent{1, 2, {}, {}}})
              .starts_with(R"({"type":"library.delta","seq":9,)"));
}

TEST_CASE("Ramki zdarzen: job.progress i device.enroll_requested - przyklady z events.md i odrzucenia",
          "[fast][events]") {
    const auto job = parse_event_frame(
        R"({"type":"job.progress","seq":13,"data":{"job_id":88,"kind":"gc","state":"running","done":1048576,"total":73400320,"phase":"chunks","target":null,"next_run_at":1764068400000}})",
        kMaxServerFrame);
    REQUIRE(job.has_value());
    CHECK(std::get<JobProgressEvent>(job->data).done == 1048576);
    CHECK(std::get<JobProgressEvent>(job->data).phase == "chunks");
    CHECK(std::get<JobProgressEvent>(job->data).next_run_at == 1764068400000);
    const auto enroll = parse_event_frame(
        R"({"type":"device.enroll_requested","seq":17,"data":{"request_id":12,"login":"ania","device_name":"Laptop","expires_at":1764069000000}})",
        kMaxServerFrame);
    REQUIRE(enroll.has_value());
    CHECK(std::get<EnrollRequestedEvent>(enroll->data).login == "ania");
    // Brak `target`/`phase` (muszą być obecne, choćby null), zła faza, zły login, nieznany stan.
    CHECK_FALSE(parse_event_frame(
        R"({"type":"job.progress","seq":1,"data":{"job_id":1,"kind":"gc","state":"running","done":0,"total":0,"phase":null,"next_run_at":0}})",
        kMaxServerFrame));
    CHECK_FALSE(parse_event_frame(
        R"({"type":"job.progress","seq":1,"data":{"job_id":1,"kind":"gc","state":"running","done":0,"total":0,"target":null,"next_run_at":0}})",
        kMaxServerFrame));
    CHECK_FALSE(parse_event_frame(
        R"({"type":"job.progress","seq":1,"data":{"job_id":1,"kind":"gc","state":"running","done":0,"total":0,"phase":"Usuwanie","target":null,"next_run_at":0}})",
        kMaxServerFrame));
    CHECK_FALSE(parse_event_frame(
        R"({"type":"device.enroll_requested","seq":1,"data":{"request_id":1,"login":"A B","device_name":"x","expires_at":1}})",
        kMaxServerFrame));
    CHECK_FALSE(parse_event_frame(
        R"({"type":"job.progress","seq":1,"data":{"job_id":1,"kind":"gc","state":"nowy","done":0,"total":0,"phase":null,"target":null}})",
        kMaxServerFrame));
}

TEST_CASE("Ramki zdarzen: odrzucenia - zly JSON, nieznany typ, zakresy, rozmiar", "[fast][events]") {
    CHECK(parse_event_frame("{", kMaxClientFrame).error().code == ErrorCode::bad_request);
    const auto unknown = parse_event_frame(R"({"type":"cos.innego","seq":1,"data":{}})", kMaxClientFrame);
    CHECK(unknown.error().code == ErrorCode::validation_failed);
    CHECK(unknown.error().pointer == "/type");
    // Znany typ bez obsługi w tej wersji (`game.changed`) → odrzucony na `/type`.
    CHECK(
        parse_event_frame(R"({"type":"game.changed","seq":1,"data":{}})", kMaxClientFrame).error().pointer ==
        "/type");
    // `gog.auth_required` (5a-2): przykład z events.md §4.8, `detail` wymagane (może być null).
    const auto gog = parse_event_frame(
        R"({"type":"gog.auth_required","seq":14,"data":{"since":1764068400000,"detail":"refresh token rejected"}})",
        kMaxClientFrame);
    REQUIRE(gog.has_value());
    CHECK(std::get<GogAuthRequiredEvent>(gog->data) ==
          GogAuthRequiredEvent{1764068400000, "refresh token rejected"});
    CHECK_FALSE(
        parse_event_frame(R"({"type":"gog.auth_required","seq":1,"data":{"since":1}})", kMaxClientFrame)
            .has_value());
    CHECK_FALSE(parse_event_frame(R"({"type":"ping","seq":0,"data":{"t":1}})", kMaxClientFrame).has_value());
    CHECK_FALSE(
        parse_event_frame(R"({"type":"ping","seq":1,"data":{"t":1,"x":2}})", kMaxClientFrame).has_value());
    CHECK_FALSE(
        parse_event_frame(R"({"type":"auth","seq":1,"data":{"access_token":"esa_x"}})", kMaxClientFrame)
            .has_value());
    CHECK_FALSE(
        parse_event_frame(
            R"({"type":"library.delta","seq":1,"data":{"from_rev":5,"rev":5,"upserts":[],"deletes":[]}})",
            kMaxServerFrame)
            .has_value());
    const std::string big = R"({"type":"ping","seq":1,"data":{"t":1}})" + std::string(kMaxClientFrame, ' ');
    CHECK(parse_event_frame(big, kMaxClientFrame).error().code == ErrorCode::limit_exceeded);
}
