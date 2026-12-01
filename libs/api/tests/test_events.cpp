// Ramki kanału zdarzeń (docs/api/events.md §3–4): round-trip, koperta z gotowego `data`, odrzucenia.
#include "es/api/events.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace es::api;

namespace {

LibraryItem item() {
    LibraryItem it;
    it.id = 501;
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
        LibraryDeltaEvent{18234, 18240, {item()}, {77}},
        ResyncHintEvent{20511, ResyncReason::queue_overflow},
        DeviceRevokedEvent{7}};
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

TEST_CASE("Ramki zdarzen: odrzucenia - zly JSON, nieznany typ, zakresy, rozmiar", "[fast][events]") {
    CHECK(parse_event_frame("{", kMaxClientFrame).error().code == ErrorCode::bad_request);
    const auto unknown = parse_event_frame(R"({"type":"cos.innego","seq":1,"data":{}})", kMaxClientFrame);
    CHECK(unknown.error().code == ErrorCode::validation_failed);
    CHECK(unknown.error().pointer == "/type");
    // Znany typ spoza kanału klienta nadal jest parsowany przez nadawcę, ale `job.progress` nie istnieje tu.
    CHECK(
        parse_event_frame(R"({"type":"job.progress","seq":1,"data":{}})", kMaxClientFrame).error().pointer ==
        "/type");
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
