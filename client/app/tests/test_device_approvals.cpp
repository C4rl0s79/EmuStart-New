// Zatwierdzanie urządzeń z klienta konta admin przeciw prawdziwemu es-server w procesie testu (§6.8 pkt 3).
#include "server_fixture.hpp"

#include "es/cli/app/device_approvals.hpp"

using namespace es::cli;
using namespace es_cli_test;

TEST_CASE("DeviceApprovals: admin zatwierdza zgloszenie z klienta, zwykle konto dostaje nullopt",
          "[fast][client]") {
    Fixture f;
    REQUIRE(f.call(bhttp::verb::post, "users",
                   R"({"login":"szef","password":")" + kHaslo + R"(","role":"admin"})")
                .result() == bhttp::status::created);
    // Urządzenie admina: kod dla konta 2 (szef).
    auto code =
        api::parse_enroll_code_created(f.call(bhttp::verb::post, "enroll-codes", R"({"user_id":2})").body())
            .value();
    auto admin_target = app::parse_enroll_uri(code.enroll_uri).value();
    admin_target.endpoints.front().port = f.port();
    app::EnrollOptions o;
    o.http = quick();
    app::Session admin(app::enroll(admin_target, {"szef", kHaslo, "Salon"}, o).value(), quick());
    app::DeviceApprovals approvals(admin);
    REQUIRE(approvals.list().value().value().empty());

    // Zwykłe konto: brak uprawnień → nullopt, bez błędu.
    app::Session user(enrolled(f), quick());
    CHECK_FALSE(app::DeviceApprovals(user).list().value().has_value());

    // Zgłoszenie bez kodu: admin zatwierdza je z klienta, gdy nowe urządzenie czeka.
    auto target = admin_target;
    target.code.reset();
    o.sleep = [&](std::chrono::seconds) {
        const auto pending = approvals.list().value().value();
        if (!pending.empty()) {
            CHECK(pending[0].login == "alice");
            CHECK(pending[0].device_name == "Telewizor");
            REQUIRE(approvals.decide(pending[0].id, true).has_value());
        }
    };
    CHECK(app::enroll(target, {"alice", kHaslo, "Telewizor"}, o).has_value());
    CHECK(approvals.decide(999, true).error().code == app::ClientErrc::expired);
}
