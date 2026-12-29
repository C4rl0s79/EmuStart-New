// Zatwierdzanie urządzeń z klienta konta admin przeciw prawdziwemu es-server w procesie testu (§6.8 pkt 3).
#include "server_fixture.hpp"

#include "es/cli/app/device_approvals.hpp"

using namespace es::cli;
using namespace es_cli_test;

TEST_CASE("DeviceApprovals: admin zatwierdza zgloszenie z klienta, zwykle konto dostaje nullopt",
          "[fast][client]") {
    Fixture f;
    const auto boss = f.call(bhttp::verb::post, "users",
                             R"({"login":"szef","password":")" + kHaslo + R"(","role":"admin"})");
    REQUIRE(boss.result() == bhttp::status::created);
    const auto boss_id = std::to_string(api::parse_admin_user(boss.body()).value().id);
    // Urządzenie admina: kod dla konta szefa.
    auto code = api::parse_enroll_code_created(
                    f.call(bhttp::verb::post, "enroll-codes", R"({"user_id":)" + boss_id + "}").body())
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

    // 8-70: poprawka opisu tylko dla administratora; gra spoza biblioteki = błąd.
    const std::string game = "emu:snes:0123456789abcdef";
    CHECK(app::DeviceApprovals(user).find_description(game, "").error().message.contains("403"));
    CHECK(app::DeviceApprovals(user).set_description(game, {"Gra", {}}).error().message.contains("403"));
    CHECK(approvals.find_description(game, "").error().message.contains("404"));
    CHECK(approvals.set_description(game, {"Gra", {}}).error().message.contains("404"));
    CHECK(app::DeviceApprovals(user).set_release(game, {}).error().message.contains("403"));
    CHECK(approvals.set_release(game, {}).error().message.contains("404"));
}
