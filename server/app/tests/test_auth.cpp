// Uwierzytelnianie (ADR 0006): R3-06, R3-07, przepływy rejestracji, limity.
#include "es/srv/app/auth.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <functional>
#include <string>

using namespace es::srv::app;
using namespace es::srv::infra;
using es::api::EnrollState;
using es::api::ErrorCode;
using es::api::NetworkZone;
using es::api::UserRole;

namespace {

// Hasła testowe z fikstury, nie dane logowania.
const std::string kHasloTestowe = "bardzo-dlugie-haslo";  // skipcq: SCT-A000
const std::string kHasloAdmina = "haslo-administratora";  // skipcq: SCT-A000
const std::string kZleHaslo = "zle-haslo-zle-haslo";      // skipcq: SCT-A000

// Szybka atrapa (argon2id testuje test_password.cpp); liczy weryfikacje, żeby sprawdzić atrapę dla nieznanego
// loginu.
class FakeHasher final : public PasswordHasher {
public:
    int verifies = 0;
    std::function<void()> during_verify;  // np. zmiana konta w trakcie weryfikacji bez blokady bazy
    std::string hash(std::string_view p) override { return "h:" + std::string(p); }
    bool verify(std::string_view stored, std::string_view p) override {
        ++verifies;
        if (during_verify) {
            during_verify();
        }
        return stored == "h:" + std::string(p);
    }
};

struct Fixture {
    Database db;
    AccountStore store;
    FakeHasher hasher;
    UnixMs clock = 1'000'000;
    AuthService auth;
    Id alice = 0;
    Id admin = 0;

    static Database migrated() {
        auto db = Database::open_memory();
        REQUIRE(db.has_value());
        REQUIRE(migrate(*db, server_migrations()).has_value());
        return std::move(*db);
    }

    Fixture()
        : db(migrated()),
          store(db),
          auth(store, hasher, AuthConfig{std::string(32, 'a')}, [this] { return clock; }) {
        alice = auth.create_user("alice", kHasloTestowe, UserRole::user).value();
        admin = auth.create_user("admin", kHasloAdmina, UserRole::admin).value();
    }

    static es::api::EnrollRequest request(std::string password = kHasloTestowe,
                                          std::optional<std::string> code = std::nullopt,
                                          std::string login = "alice") {
        return es::api::EnrollRequest{std::move(login), std::move(password), "Laptop", std::move(code)};
    }
};

template <class T>
ErrorCode code_of(const AuthResult<T>& r) {
    REQUIRE_FALSE(r.has_value());
    return r.error();
}

const Peer kHome{NetworkZone::private_, "192.168.1.10"};

}  // namespace

TEST_CASE("Auth: kod rejestracji daje aktywne urzadzenie i token, a token dostepu dziala", "[fast][auth]") {
    Fixture f;
    const EnrollCode code = f.auth.create_enroll_code(f.alice, "local:S-1-5-21-1").value();
    CHECK(code.code.size() == 13);
    const auto res = f.auth.enroll(Fixture::request(kHasloTestowe, code.code), kHome);
    REQUIRE(res.has_value());
    CHECK(res->state == EnrollState::approved);
    REQUIRE(res->device_token.has_value());
    CHECK(res->device_token->starts_with("esd_"));
    CHECK(res->device_token->size() == 47);

    const auto token = f.auth.issue_access_token(*res->device_token, kHome);
    REQUIRE(token.has_value());
    CHECK(token->access_token.starts_with("esa_"));
    CHECK(token->user.login == "alice");
    const auto who = f.auth.authenticate(token->access_token);
    REQUIRE(who.has_value());
    CHECK(who->device.id == *res->device_id);
    REQUIRE(f.auth.logout(token->access_token).has_value());
    CHECK(code_of(f.auth.authenticate(token->access_token)) == ErrorCode::unauthorized);
}

TEST_CASE("Auth R3-06: kod nie dziala po uzyciu ani po 10 min", "[fast][auth]") {
    Fixture f;
    const EnrollCode used = f.auth.create_enroll_code(f.alice, "local:x").value();
    REQUIRE(f.auth.enroll(Fixture::request(kHasloTestowe, used.code), kHome).has_value());
    CHECK(code_of(f.auth.enroll(Fixture::request(kHasloTestowe, used.code), kHome)) ==
          ErrorCode::unauthorized);

    const EnrollCode late = f.auth.create_enroll_code(f.alice, "local:x").value();
    f.clock += 10 * 60 * 1000;
    CHECK(code_of(f.auth.enroll(Fixture::request(kHasloTestowe, late.code), kHome)) ==
          ErrorCode::unauthorized);

    // Kod innego konta też nie działa.
    const EnrollCode admins = f.auth.create_enroll_code(f.admin, "local:x").value();
    CHECK(code_of(f.auth.enroll(Fixture::request(kHasloTestowe, admins.code), kHome)) ==
          ErrorCode::unauthorized);
}

TEST_CASE("Auth R3-06: 21. proba z jednego adresu w 10 min jest blokowana", "[fast][auth]") {
    Fixture f;
    for (int i = 0; i < 20; ++i) {
        CHECK(code_of(f.auth.enroll(Fixture::request(kZleHaslo), kHome)) == ErrorCode::unauthorized);
    }
    // Teraz nawet poprawne hasło: blokada przed haszowaniem.
    const int before = f.hasher.verifies;
    CHECK(code_of(f.auth.enroll(Fixture::request(), kHome)) == ErrorCode::rate_limited);
    CHECK(f.hasher.verifies == before);
    // Po 30 min blokada mija.
    f.clock += 30 * 60 * 1000 + 1;
    CHECK(f.auth.enroll(Fixture::request(), kHome).has_value());
}

TEST_CASE("Auth R3-06: 21 prob z roznych adresow na jeden kod blokuje kod", "[fast][auth]") {
    Fixture f;
    const std::string guess = "0000000000000";
    for (int i = 0; i < 20; ++i) {
        const Peer p{NetworkZone::private_, "10.0.0." + std::to_string(i)};
        CHECK(code_of(f.auth.enroll(Fixture::request(kHasloTestowe, guess), p)) == ErrorCode::unauthorized);
    }
    const Peer fresh{NetworkZone::private_, "10.0.1.1"};
    CHECK(code_of(f.auth.enroll(Fixture::request(kHasloTestowe, guess), fresh)) == ErrorCode::rate_limited);
}

TEST_CASE("Auth: nieznany login weryfikuje atrape i daje to samo unauthorized", "[fast][auth]") {
    Fixture f;
    const int before = f.hasher.verifies;
    CHECK(code_of(f.auth.enroll(Fixture::request(kHasloTestowe, std::nullopt, "nikt"), kHome)) ==
          ErrorCode::unauthorized);
    CHECK(f.hasher.verifies == before + 1);
}

TEST_CASE("Auth R3-06: zgloszenie bez kodu, zatwierdzenie i token wydany raz", "[fast][auth]") {
    Fixture f;
    const auto pending = f.auth.enroll(Fixture::request(), kHome);
    REQUIRE(pending.has_value());
    CHECK(pending->state == EnrollState::pending);
    REQUIRE(pending->poll_secret.has_value());
    const es::api::EnrollPollRequest poll{*pending->enroll_id, *pending->poll_secret};

    // Zły albo pusty sekret: brak tokenu.
    CHECK(code_of(f.auth.poll({*pending->enroll_id, std::string(43, 'A')}, kHome)) ==
          ErrorCode::unauthorized);
    CHECK(code_of(f.auth.poll({*pending->enroll_id, ""}, kHome)) == ErrorCode::unauthorized);
    CHECK(f.auth.poll(poll, kHome)->state == EnrollState::pending);

    REQUIRE(f.auth.list_pending()->size() == 1);
    REQUIRE(f.auth.decide(*pending->enroll_id, true, "local:x").has_value());
    CHECK(code_of(f.auth.decide(*pending->enroll_id, false, "local:x")) == ErrorCode::conflict);

    const auto first = f.auth.poll(poll, kHome);
    REQUIRE(first.has_value());
    CHECK(first->state == EnrollState::approved);
    REQUIRE(first->device_token.has_value());
    CHECK(f.auth.issue_access_token(*first->device_token, kHome).has_value());
    const auto second = f.auth.poll(poll, kHome);
    REQUIRE(second.has_value());
    CHECK(second->state == EnrollState::approved);
    CHECK_FALSE(second->device_token.has_value());
}

TEST_CASE("Auth: odrzucone i wygasle zgloszenie nie daje urzadzenia", "[fast][auth]") {
    Fixture f;
    const auto a = f.auth.enroll(Fixture::request(), kHome).value();
    REQUIRE(f.auth.decide(*a.enroll_id, false, "local:x").has_value());
    CHECK(f.auth.poll({*a.enroll_id, *a.poll_secret}, kHome)->state == EnrollState::denied);
    const auto b = f.auth.enroll(Fixture::request(), kHome).value();
    f.clock += 10 * 60 * 1000;
    CHECK(f.auth.poll({*b.enroll_id, *b.poll_secret}, kHome)->state == EnrollState::expired);
    CHECK(code_of(f.auth.decide(*b.enroll_id, true, "local:x")) == ErrorCode::conflict);
}

TEST_CASE("Auth R3-07: uniewaznienie urzadzenia i wylaczenie konta dzialaja w nastepnym zadaniu",
          "[fast][auth]") {
    Fixture f;
    const auto enroll = [&] {
        const EnrollCode c = f.auth.create_enroll_code(f.alice, "local:x").value();
        const auto r = f.auth.enroll(Fixture::request(kHasloTestowe, c.code), kHome).value();
        return std::pair(*r.device_id,
                         f.auth.issue_access_token(*r.device_token, kHome).value().access_token);
    };
    const auto [device, access] = enroll();
    REQUIRE(f.auth.authenticate(access).has_value());
    REQUIRE(f.auth.revoke_device(device).has_value());
    CHECK(code_of(f.auth.authenticate(access)) == ErrorCode::unauthorized);

    const auto [device2, access2] = enroll();
    REQUIRE(f.auth.authenticate(access2).has_value());
    REQUIRE(f.auth.set_disabled(f.alice, true).has_value());
    CHECK(code_of(f.auth.authenticate(access2)) == ErrorCode::unauthorized);
    CHECK(code_of(f.auth.enroll(Fixture::request(), kHome)) == ErrorCode::unauthorized);
}

TEST_CASE("Auth: token dostepu wygasa po godzinie", "[fast][auth]") {
    Fixture f;
    const EnrollCode c = f.auth.create_enroll_code(f.alice, "local:x").value();
    const auto r = f.auth.enroll(Fixture::request(kHasloTestowe, c.code), kHome).value();
    const auto t = f.auth.issue_access_token(*r.device_token, kHome).value();
    f.clock += 60 * 60 * 1000 - 1;
    CHECK(f.auth.authenticate(t.access_token).has_value());
    f.clock += 1;
    CHECK(code_of(f.auth.authenticate(t.access_token)) == ErrorCode::unauthorized);
}

TEST_CASE("Auth: limity zgloszen, strefa publiczna i zle tokeny", "[fast][auth]") {
    Fixture f;
    for (int i = 0; i < 8; ++i) {
        REQUIRE(f.auth.enroll(Fixture::request(), kHome).has_value());
    }
    CHECK(code_of(f.auth.enroll(Fixture::request(), kHome)) == ErrorCode::rate_limited);

    const Peer outside{NetworkZone::public_, "8.8.8.8"};
    CHECK(code_of(f.auth.enroll(Fixture::request(), outside)) == ErrorCode::forbidden);

    CHECK(code_of(f.auth.issue_access_token("esd_" + std::string(43, 'x'), kHome)) ==
          ErrorCode::unauthorized);
    CHECK(code_of(f.auth.issue_access_token("zly", kHome)) == ErrorCode::unauthorized);
    CHECK(code_of(f.auth.authenticate("esa_" + std::string(43, 'x'))) == ErrorCode::unauthorized);
}

TEST_CASE("Auth: zakladanie kont waliduje login i haslo, duplikat to conflict", "[fast][auth]") {
    Fixture f;
    CHECK(code_of(f.auth.create_user("Al", kHasloTestowe, UserRole::user)) == ErrorCode::validation_failed);
    CHECK(code_of(f.auth.create_user("bob", "krotkie", UserRole::user)) == ErrorCode::validation_failed);
    CHECK(code_of(f.auth.create_user("alice", kHasloTestowe, UserRole::user)) == ErrorCode::conflict);
    CHECK(generate_enroll_code().find_first_not_of("0123456789ABCDEFGHJKMNPQRSTVWXYZ") == std::string::npos);
}

TEST_CASE("Auth: w strefie publicznej kolejne blokady sa dluzsze, najwyzej 24 h", "[fast][auth]") {
    Fixture f;
    AuthConfig cfg{std::string(32, 'a')};
    cfg.allow_public_enroll = true;
    AuthService pub(f.store, f.hasher, cfg, [&f] { return f.clock; });
    const Peer outside{NetworkZone::public_, "8.8.8.8"};
    const auto block_once = [&] {
        for (int i = 0; i < 20; ++i) {
            CHECK(code_of(pub.enroll(Fixture::request(kZleHaslo), outside)) == ErrorCode::unauthorized);
        }
        CHECK(code_of(pub.enroll(Fixture::request(), outside)) == ErrorCode::rate_limited);
    };
    UnixMs expected = 30 * 60 * 1000;
    for (int level = 0; level < 8; ++level) {
        block_once();
        f.clock += expected - 1;  // tuż przed końcem blokady: nadal zablokowane
        CHECK(code_of(pub.enroll(Fixture::request(), outside)) == ErrorCode::rate_limited);
        f.clock += 1;
        expected = std::min<UnixMs>(expected * 2, 24LL * 60 * 60 * 1000);
    }
}

TEST_CASE("Auth audyt 2026-12-01: sprzatanie usuwa wygasle tokeny i stare limity prob", "[fast][auth]") {
    Fixture f;
    const auto count = [&f](es::srv::infra::Sql sql) {
        auto s = f.db.prepare(sql);
        REQUIRE(s.has_value());
        REQUIRE(s->step().value());
        return s->column_int(0);
    };
    const EnrollCode code = f.auth.create_enroll_code(f.alice, "local:x").value();
    const auto dev = f.auth.enroll(Fixture::request(kHasloTestowe, code.code), kHome).value();
    REQUIRE(f.auth.issue_access_token(*dev.device_token, kHome).has_value());
    CHECK(f.auth.enroll(Fixture::request(kZleHaslo), kHome).has_value() == false);
    CHECK(count("SELECT COUNT(*) FROM access_tokens") == 1);
    REQUIRE(count("SELECT COUNT(*) FROM auth_throttle") > 0);

    REQUIRE(f.auth.purge_expired().has_value());  // nic jeszcze nie wygasło
    CHECK(count("SELECT COUNT(*) FROM access_tokens") == 1);
    REQUIRE(count("SELECT COUNT(*) FROM auth_throttle") > 0);

    f.clock += 60LL * 60 * 1000;  // token dostępu wygasa po 1 h, limity zostają (eskalacja do 24 h)
    REQUIRE(f.auth.purge_expired().has_value());
    CHECK(count("SELECT COUNT(*) FROM access_tokens") == 0);
    REQUIRE(count("SELECT COUNT(*) FROM auth_throttle") > 0);

    f.clock += 24LL * 60 * 60 * 1000;
    REQUIRE(f.auth.purge_expired().has_value());
    CHECK(count("SELECT COUNT(*) FROM auth_throttle") == 0);
}

TEST_CASE("Auth: konto wylaczone w trakcie weryfikacji hasla nie dostaje urzadzenia (audyt pkt 2)",
          "[fast][auth]") {
    Fixture f;
    const EnrollCode code = f.auth.create_enroll_code(f.alice, "local:x").value();
    f.hasher.during_verify = [&] { REQUIRE(f.auth.set_disabled(f.alice, true).has_value()); };
    CHECK(code_of(f.auth.enroll(Fixture::request(kHasloTestowe, code.code), kHome)) ==
          ErrorCode::unauthorized);
    f.hasher.during_verify = nullptr;
    REQUIRE(f.auth.set_disabled(f.alice, false).has_value());
    CHECK(f.auth.enroll(Fixture::request(kHasloTestowe, code.code), kHome).has_value());  // kod nie zużyty
}

TEST_CASE("Auth: zmiana hasla w trakcie weryfikacji odrzuca rejestracje starym haslem (AUTH-001)",
          "[fast][auth]") {
    Fixture f;
    const EnrollCode code = f.auth.create_enroll_code(f.alice, "local:x").value();
    f.hasher.during_verify = [&] { REQUIRE(f.auth.set_password(f.alice, kZleHaslo).has_value()); };
    CHECK(code_of(f.auth.enroll(Fixture::request(kHasloTestowe, code.code), kHome)) ==
          ErrorCode::unauthorized);
    f.hasher.during_verify = nullptr;
    CHECK(f.auth.enroll(Fixture::request(kZleHaslo, code.code), kHome)
              .has_value());  // nowe hasło, kod nie zużyty
}

TEST_CASE("8-100: potwierdzenie haslem sprawdza konto po weryfikacji", "[fast][auth]") {
    Fixture f;
    const Principal who{*f.store.find_user(f.alice).value(), {}, 0};
    CHECK(f.auth.confirm_password(who, kHasloTestowe, kHome).has_value());
    f.hasher.during_verify = [&] { REQUIRE(f.auth.set_password(f.alice, kZleHaslo).has_value()); };
    CHECK(code_of(f.auth.confirm_password(who, kHasloTestowe, kHome)) == ErrorCode::forbidden);
}

TEST_CASE("Auth: sam kod loguje na swoje konto raz, bez loginu i hasla", "[fast][auth]") {
    Fixture f;
    const auto only = [](const std::string& code) { return es::api::EnrollRequest{"", "", "Telefon", code}; };
    const EnrollCode code = f.auth.create_enroll_code(f.alice, "local:x").value();
    const auto res = f.auth.enroll(only(code.code), kHome);
    REQUIRE(res.has_value());
    CHECK(res->state == EnrollState::approved);
    CHECK(f.store.find_device(*res->device_id).value()->user_id == f.alice);
    CHECK(f.hasher.verifies == 0);
    CHECK(code_of(f.auth.enroll(only(code.code), kHome)) == ErrorCode::unauthorized);  // drugi raz

    const EnrollCode late = f.auth.create_enroll_code(f.alice, "local:x", 1000).value();
    f.clock += 1001;
    CHECK(code_of(f.auth.enroll(only(late.code), kHome)) == ErrorCode::unauthorized);

    const EnrollCode off = f.auth.create_enroll_code(f.alice, "local:x").value();
    REQUIRE(f.auth.set_disabled(f.alice, true).has_value());
    CHECK(code_of(f.auth.enroll(only(off.code), kHome)) == ErrorCode::unauthorized);
    // Bez kodu puste dane nie przechodzą, a login bez hasła nie korzysta ze ścieżki samego kodu.
    CHECK(code_of(f.auth.enroll({"", "", "X", std::nullopt}, kHome)) == ErrorCode::unauthorized);
    const EnrollCode adm = f.auth.create_enroll_code(f.admin, "local:x").value();
    CHECK(code_of(f.auth.enroll({"admin", "", "X", adm.code}, kHome)) == ErrorCode::unauthorized);
}

TEST_CASE("Auth: zgadywanie samych kodow blokuje adres", "[fast][auth]") {
    Fixture f;
    const EnrollCode good = f.auth.create_enroll_code(f.alice, "local:x").value();
    ErrorCode last = ErrorCode::unauthorized;
    for (int i = 0; i < 100 && last == ErrorCode::unauthorized; ++i) {
        last = code_of(f.auth.enroll({"", "", "X", generate_enroll_code()}, kHome));
    }
    CHECK(last == ErrorCode::rate_limited);
    CHECK(code_of(f.auth.enroll({"", "", "X", good.code}, kHome)) == ErrorCode::rate_limited);
}
