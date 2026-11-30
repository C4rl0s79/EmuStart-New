#include "es/srv/domain/account.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::srv::domain;
namespace api = es::api;

namespace {

User make_user(api::UserRole role = api::UserRole::user) {
    User u;
    u.id = 4;
    u.login = "jan";
    u.role = role;
    return u;
}

DeviceRecord make_device(api::DeviceState state = api::DeviceState::active) {
    DeviceRecord d;
    d.id = 9;
    d.user_id = 4;
    d.name = "Salon";
    d.state = state;
    d.created_at = 1000;
    return d;
}

EnrollPending make_pending() {
    EnrollPending p;
    p.id = 3;
    p.user_id = 4;
    p.device_name = "Laptop";
    p.created_at = 1000;
    p.expires_at = 1000 + 600000;
    return p;
}

}  // namespace

TEST_CASE("Domena: stan zgloszenia rejestracji wynika z kolumn i czasu", "[fast][domain]") {
    EnrollPending p = make_pending();
    CHECK(enroll_state(p, 1000) == api::EnrollState::pending);
    CHECK(enroll_state(p, p.expires_at - 1) == api::EnrollState::pending);
    CHECK(enroll_state(p, p.expires_at) == api::EnrollState::expired);
    CHECK(enroll_state(p, p.expires_at + 5) == api::EnrollState::expired);

    p.decided_at = 2000;
    p.allowed = true;
    CHECK(enroll_state(p, p.expires_at + 5) == api::EnrollState::approved);  // decyzja przeżywa wygaśnięcie
    p.allowed = false;
    CHECK(enroll_state(p, 2001) == api::EnrollState::denied);
    p.allowed = std::nullopt;
    CHECK(enroll_state(p, 2001) == api::EnrollState::denied);  // brak `allowed` przy decyzji = odmowa
}

TEST_CASE("Domena: decyzje tylko dla oczekujacych", "[fast][domain]") {
    EnrollPending p = make_pending();
    CHECK(can_decide(p, 1500));
    CHECK_FALSE(can_decide(p, p.expires_at));
    p.decided_at = 1600;
    p.allowed = true;
    CHECK_FALSE(can_decide(p, 1700));
}

TEST_CASE("Domena: token dostepu tylko dla aktywnego urzadzenia aktywnego konta", "[fast][domain]") {
    const User owner = make_user();
    CHECK(can_issue_access_token(make_device(), owner));
    CHECK_FALSE(can_issue_access_token(make_device(api::DeviceState::pending), owner));
    CHECK_FALSE(can_issue_access_token(make_device(api::DeviceState::revoked), owner));

    User disabled = owner;
    disabled.disabled_at = 5;
    CHECK_FALSE(can_issue_access_token(make_device(), disabled));

    User other = owner;
    other.id = 5;
    CHECK_FALSE(can_issue_access_token(make_device(), other));  // urzadzenie cudzego konta

    // Ta sama regula co trigger devices_revoke_tokens: ustawione revoked_at wystarcza.
    DeviceRecord revoked_active = make_device();
    revoked_active.revoked_at = 9;
    CHECK_FALSE(can_issue_access_token(revoked_active, owner));
}

TEST_CASE("Domena: zatwierdzanie urzadzen tylko dla aktywnego admina", "[fast][domain]") {
    CHECK(can_manage_enrollments(make_user(api::UserRole::admin)));
    CHECK_FALSE(can_manage_enrollments(make_user(api::UserRole::user)));
    User off = make_user(api::UserRole::admin);
    off.disabled_at = 1;
    CHECK_FALSE(can_manage_enrollments(off));
}

TEST_CASE("Domena: odwzorowanie na DTO przechodzi parsery es_api", "[fast][domain]") {
    DeviceRecord d = make_device(api::DeviceState::revoked);
    d.last_seen = 1200;
    d.revoked_at = 1300;
    api::DeviceList list;
    list.items.push_back(to_dto(d, 9));
    list.items.push_back(to_dto(make_device(), 1));
    CHECK(list.items[0].current);
    CHECK_FALSE(list.items[1].current);
    const auto parsed = api::parse_device_list(api::to_json(list));
    REQUIRE(parsed.has_value());
    CHECK(*parsed == list);

    api::EnrollRequestList requests;
    requests.items.push_back(to_dto(make_pending(), make_user(), 1500));
    CHECK(requests.items[0].login == "jan");
    CHECK(requests.items[0].state == api::EnrollState::pending);
    const auto parsed_requests = api::parse_enroll_request_list(api::to_json(requests));
    REQUIRE(parsed_requests.has_value());
    CHECK(*parsed_requests == requests);

    const api::UserSelf self = to_dto(make_user(api::UserRole::admin));
    CHECK(self.role == api::UserRole::admin);
}
