#include "es/api/routes.hpp"

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <string>

using namespace es::api;

TEST_CASE("Tabela tras: indeks wiersza rowna sie RouteId i operationId", "[fast][routes]") {
    REQUIRE(kRouteCount > 0);
    for (std::size_t i = 0; i < kRouteCount; ++i) {
        const RouteSpec& spec = kRoutes[i];
        CHECK(static_cast<std::size_t>(spec.id) == i);
        CHECK(&route(spec.id) == &spec);
        CHECK(find_route(spec.operation_id) == spec.id);
    }
}

TEST_CASE("Tabela tras: metoda i sciezka sa unikalne, sciezki zaczynaja sie od /", "[fast][routes]") {
    std::set<std::string> seen;
    for (const RouteSpec& spec : kRoutes) {
        REQUIRE(!spec.path.empty());
        CHECK(spec.path.front() == '/');
        CHECK(spec.path.find("/admin") != 0);  // /admin/* nie istnieje w API sieciowym (ADR 0019)
        const std::string key = std::string(to_string(spec.method)) + " " + std::string(spec.path);
        CHECK(seen.insert(key).second);
    }
}

TEST_CASE("Tabela tras: trasy z kontraktu maja oczekiwane wymagania", "[fast][routes]") {
    const RouteSpec& info = route(RouteId::getInfo);
    CHECK(info.auth == AuthRequirement::none);
    CHECK(info.method == HttpMethod::get);
    CHECK(info.max_body == kDefaultMaxBodyNoContent);

    const RouteSpec& enroll = route(RouteId::enrollDevice);
    CHECK(enroll.auth == AuthRequirement::none);
    CHECK(enroll.max_body == 4096);

    CHECK(route(RouteId::logout).max_body == 0);

    for (const RouteId id :
         {RouteId::listPendingDevices, RouteId::decidePendingDevice, RouteId::findDescription,
          RouteId::setDescriptionMatch, RouteId::setReleaseFix}) {
        CHECK(route(id).auth == AuthRequirement::bearer);
        CHECK(route(id).role == RoleRequirement::admin);
        CHECK(route(id).network == NetworkRequirement::private_);
    }
    CHECK(route(RouteId::getLibrary).role == RoleRequirement::any_role);
    CHECK(route(RouteId::getLibrary).network == NetworkRequirement::any_network);
}

TEST_CASE("Tabela tras: trasy niezalogowane to tylko rejestracja, token i info", "[fast][routes]") {
    std::set<std::string> open;
    for (const RouteSpec& spec : kRoutes) {
        if (spec.auth == AuthRequirement::none) {
            open.insert(std::string(spec.operation_id));
        }
    }
    CHECK(open == std::set<std::string>{"getInfo", "enrollDevice", "pollEnrollment", "issueAccessToken"});
}

TEST_CASE("Tabela tras: pelna lista tras administratora, tylko w sieci prywatnej", "[fast][routes]") {
    std::set<std::string> admin;
    for (const RouteSpec& spec : kRoutes) {
        const bool closed = spec.role == RoleRequirement::admin;
        CHECK(closed == (spec.network == NetworkRequirement::private_));
        if (closed) {
            admin.insert(std::string(spec.operation_id));
        }
    }
    CHECK(admin == std::set<std::string>{"listPendingDevices", "decidePendingDevice", "findDescription",
                                         "setDescriptionMatch", "setReleaseFix"});
}

TEST_CASE("find_route: nieznany operationId daje nullopt", "[fast][routes]") {
    CHECK_FALSE(find_route("").has_value());
    CHECK_FALSE(find_route("getinfo").has_value());
    CHECK_FALSE(find_route("adminCreateUser").has_value());
}

TEST_CASE("to_string(HttpMethod)", "[fast][routes]") {
    CHECK(to_string(HttpMethod::get) == "GET");
    CHECK(to_string(HttpMethod::post) == "POST");
    CHECK(to_string(HttpMethod::put) == "PUT");
    CHECK(to_string(HttpMethod::delete_) == "DELETE");
}
