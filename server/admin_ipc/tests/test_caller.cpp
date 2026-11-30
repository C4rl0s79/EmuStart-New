// Reguły kontroli wywołującego panel lokalny (ADR 0019) i DACL pipe.
#include "es/srv/admin_ipc/caller.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace es::srv::admin_ipc;

namespace {

const std::string kServer = "S-1-5-21-1000-2000-3000-1001";
const std::string kOther = "S-1-5-21-1000-2000-3000-1002";

CallerPolicy policy(std::uint32_t console = 1) {
    return CallerPolicy{kServer, {}, console};
}

}  // namespace

TEST_CASE("Kontrola wywolujacego: konto serwera w sesji konsoli przechodzi", "[fast][admin_ipc]") {
    CHECK_FALSE(check_caller(CallerInfo{kServer, 1}, policy()).has_value());
}

TEST_CASE("Kontrola wywolujacego: obcy SID jest odrzucony", "[fast][admin_ipc]") {
    CHECK(check_caller(CallerInfo{kOther, 1}, policy()) == CallerReject::foreign_sid);
    CHECK(check_caller(CallerInfo{"S-1-5-32-544", 1}, policy()) ==
          CallerReject::foreign_sid);                                                       // Administrators
    CHECK(check_caller(CallerInfo{"S-1-5-18", 1}, policy()) == CallerReject::foreign_sid);  // SYSTEM
}

TEST_CASE("Kontrola wywolujacego: sesja inna niz konsola (RDP) jest odrzucona", "[fast][admin_ipc]") {
    CHECK(check_caller(CallerInfo{kServer, 2}, policy(1)) == CallerReject::not_console_session);
    CHECK(check_caller(CallerInfo{kServer, 0}, policy(1)) == CallerReject::not_console_session);
    // Nikt nie jest zalogowany na konsoli: nikt nie przechodzi.
    CHECK(check_caller(CallerInfo{kServer, kNoConsoleSession}, policy(kNoConsoleSession)) ==
          CallerReject::not_console_session);
}

TEST_CASE("Kontrola wywolujacego: brak tozsamosci i SID dodatkowy z konfiguracji", "[fast][admin_ipc]") {
    CHECK(check_caller(std::nullopt, policy()) == CallerReject::no_identity);
    CHECK(check_caller(CallerInfo{"", 1}, policy()) == CallerReject::no_identity);
    CallerPolicy p = policy();
    p.server_sid.clear();
    CHECK(check_caller(CallerInfo{kServer, 1}, p) == CallerReject::no_identity);
    CallerPolicy extra = policy();
    extra.extra_sids = {kOther};
    CHECK_FALSE(check_caller(CallerInfo{kOther, 1}, extra).has_value());
}

TEST_CASE("DACL pipe: tylko konto serwera, SID-y dodatkowe i SYSTEM, bez dziedziczenia",
          "[fast][admin_ipc]") {
    CHECK(pipe_sddl(kServer, {}) == "D:P(A;;GA;;;" + kServer + ")(A;;GA;;;SY)");
    CHECK(pipe_sddl(kServer, {kOther}) == "D:P(A;;GA;;;" + kServer + ")(A;;GA;;;" + kOther + ")(A;;GA;;;SY)");
    // Wstrzyknięcie SDDL z konfiguracji (np. "BA" albo dodatkowy wpis) jest pomijane.
    CHECK(pipe_sddl(kServer, {"BA", "S-1-5-21-1)(A;;GA;;;WD"}) == "D:P(A;;GA;;;" + kServer + ")(A;;GA;;;SY)");
    CHECK(pipe_sddl(kServer, {kServer}) == "D:P(A;;GA;;;" + kServer + ")(A;;GA;;;SY)");
    // Serwer działający jako SYSTEM: jeden wpis, bez duplikatu.
    CHECK(pipe_sddl("S-1-5-18", {"S-1-5-18"}) == "D:P(A;;GA;;;SY)");
}
