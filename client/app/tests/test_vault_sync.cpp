// 8-65: klucze na dwóch komputerach przeciw prawdziwemu es-server. Wyłącznie zmyślone klucze.
#include "server_fixture.hpp"

#include "es/cli/app/achievements.hpp"
#include "es/cli/app/vault_sync.hpp"

#include <algorithm>
#include <string>

using namespace es::cli;
using namespace es_cli_test;
using es::storage::SecretStore;
using es::storage::SecretValue;

namespace {

app::VaultRecords records(std::initializer_list<std::pair<const char*, const char*>> list) {
    app::VaultRecords out;
    for (const auto& [name, value] : list) {
        out.emplace(name, SecretValue(value));
    }
    return out;
}

struct Pc {
    SecretStore keys;
    app::Session& session;
    app::VaultOwner owner;

    Pc(const std::filesystem::path& file, app::Session& s)
        : keys(SecretStore::open(file).value()), session(s) {
        REQUIRE(session.access_token().has_value());
        owner = {session.identity().server_id, session.user_id()};
    }
    void set(const char* name, const char* value) { REQUIRE(keys.set(name, SecretValue(value))); }
    [[nodiscard]] std::string get(const char* name) const {
        const auto v = keys.get(name);
        return v ? std::string(v->reveal()) : "-";
    }
    [[nodiscard]] app::VaultState state() const { return app::load_vault(keys, owner); }
    app::VaultStatus take(const app::ClientResult<app::VaultSync>& r, const app::VaultState& before) {
        REQUIRE(r.has_value());
        REQUIRE(app::apply_vault(keys, before, *r).has_value());
        return r->status;
    }
    app::VaultStatus sync(const app::VaultChoices& choices = {}) {
        const auto before = state();
        return take(app::sync_vault(session, before, choices), before);
    }
    app::VaultStatus join(std::string_view code) {
        const auto before = state();
        return take(app::join_vault(session, before, code), before);
    }
    std::string start() {
        const auto code = app::make_recovery_code().value();
        REQUIRE(app::save_vault(keys, app::start_vault(state(), code.reveal()).value()));
        return std::string(code.reveal());
    }
};

}  // namespace

TEST_CASE("8-65: laczenie trzech wersji kluczy", "[fast][vault]") {
    const auto text = [](const app::VaultMerge& m, const char* name) {
        return std::string(m.records.at(name).reveal());
    };
    const auto base = records({{"art.iidb", "1"}, {"art.thegamesdb", "1"}, {"art.steamgriddb", "1"}});
    // Różne klucze zmienione w dwóch miejscach, jeden usunięty tutaj.
    auto m =
        app::merge_vault(&base, records({{"art.iidb", "2"}, {"art.thegamesdb", "1"}}),
                         records({{"art.iidb", "1"}, {"art.thegamesdb", "3"}, {"art.steamgriddb", "1"}}));
    CHECK(m.conflicts.empty());
    CHECK(text(m, "art.iidb") == "2");
    CHECK(text(m, "art.thegamesdb") == "3");
    CHECK(text(m, "art.steamgriddb").empty());

    // Ten sam klucz: dwie wartości albo zmiana i usunięcie.
    const auto one = records({{"art.iidb", "1"}});
    CHECK(app::merge_vault(&one, records({{"art.iidb", "2"}}), records({{"art.iidb", "3"}})).conflicts ==
          std::vector<std::string>{"art.iidb"});
    CHECK(app::merge_vault(&one, records({}), records({{"art.iidb", "3"}})).conflicts.size() == 1);
    CHECK(
        app::merge_vault(&one, records({{"art.iidb", "2"}}), records({{"art.iidb", ""}})).conflicts.size() ==
        1);
    m = app::merge_vault(&one, records({{"art.iidb", "2"}}), records({{"art.iidb", "3"}}),
                         {{"art.iidb", true}});
    CHECK((m.conflicts.empty() && text(m, "art.iidb") == "2"));
    m = app::merge_vault(&one, records({{"art.iidb", "2"}}), records({{"art.iidb", "3"}}),
                         {{"art.iidb", false}});
    CHECK((m.conflicts.empty() && text(m, "art.iidb") == "3"));
    CHECK(
        app::merge_vault(&one, records({{"art.iidb", "2"}}), records({{"art.iidb", "2"}})).conflicts.empty());

    // Pierwsze spotkanie bez wspólnej wersji: usunięty gdzie indziej nie wraca po cichu.
    CHECK(app::merge_vault(nullptr, records({{"art.iidb", "2"}}), records({{"art.iidb", ""}}))
              .conflicts.size() == 1);
    m = app::merge_vault(nullptr, records({{"art.iidb", "2"}}), records({{"art.thegamesdb", "3"}}));
    CHECK((m.conflicts.empty() && text(m, "art.iidb") == "2" && text(m, "art.thegamesdb") == "3"));
}

TEST_CASE("8-65: klucze przechodza na drugi komputer i zmieniaja sie razem", "[fast][client][vault]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Pc a(f.dir.path / "a.bin", session);
    Pc b(f.dir.path / "b.bin", session);
    a.set("art.iidb", "iidb-1");
    a.set("art.thegamesdb", "id:sekret");
    a.set("pin", "1234");
    CHECK(a.sync() == app::VaultStatus::off);

    const std::string code = a.start();
    CHECK(a.sync() == app::VaultStatus::on);
    CHECK_FALSE(a.state().fresh);
    CHECK(a.sync() == app::VaultStatus::on);
    CHECK(a.state().base->revision == 1);  // bez zmian nie powstaje nowa wersja

    b.set("art.steamgriddb", "sgdb-b");
    CHECK(b.sync() == app::VaultStatus::locked);
    CHECK(b.join("0000-0000-0000-0000-0000-0000-0000-0000") == app::VaultStatus::bad_code);
    CHECK(b.get("art.iidb") == "-");
    CHECK(b.join(code) == app::VaultStatus::on);
    CHECK(b.get("art.iidb") == "iidb-1");
    CHECK(b.get("art.thegamesdb") == "id:sekret");
    CHECK(b.get("pin") == "-");
    {
        const auto reopened = SecretStore::open(f.dir.path / "b.bin").value();  // restart: bez kodu
        CHECK(app::load_vault(reopened, b.owner).key.has_value());
        CHECK_FALSE(app::load_vault(reopened, {b.owner.server_id, b.owner.user_id + 1}).key.has_value());
        CHECK_FALSE(app::load_vault(reopened, {std::string(32, 'f'), b.owner.user_id}).key.has_value());
    }

    // Zmiany bez połączenia: różne klucze łączą się, usunięcie nie wraca.
    a.set("art.thegamesdb", "tgdb-a");
    REQUIRE(b.keys.erase("art.iidb"));
    CHECK(a.sync() == app::VaultStatus::on);
    CHECK(a.get("art.steamgriddb") == "sgdb-b");
    CHECK(b.sync() == app::VaultStatus::on);
    CHECK(b.get("art.thegamesdb") == "tgdb-a");
    CHECK(a.sync() == app::VaultStatus::on);
    CHECK(a.get("art.iidb") == "-");
    CHECK(b.sync() == app::VaultStatus::on);
    CHECK(b.get("art.iidb") == "-");

    // Ten sam klucz w dwóch miejscach: do wyboru nic się nie zmienia.
    a.set("art.thegamesdb", "id:a");
    b.set("art.thegamesdb", "id:b");
    CHECK(a.sync() == app::VaultStatus::on);
    CHECK(b.sync() == app::VaultStatus::conflict);
    CHECK(b.sync() == app::VaultStatus::conflict);
    CHECK(b.get("art.thegamesdb") == "id:b");
    CHECK(b.sync({{"art.thegamesdb", true}}) == app::VaultStatus::on);
    CHECK(a.sync() == app::VaultStatus::on);
    CHECK(a.get("art.thegamesdb") == "id:b");
}

TEST_CASE("8-65: nowy kod, usuniecie z serwera i stary stan", "[fast][client][vault]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Pc a(f.dir.path / "a.bin", session);
    Pc b(f.dir.path / "b.bin", session);
    a.set("art.iidb", "iidb-1");
    a.set("art.thegamesdb", "tgdb-1");
    const std::string first = a.start();
    CHECK(a.sync() == app::VaultStatus::on);
    CHECK(b.join(first) == app::VaultStatus::on);

    const auto code = app::make_recovery_code().value();
    const auto before = a.state();
    CHECK(a.take(app::renew_vault_code(session, before, code.reveal()), before) == app::VaultStatus::on);
    CHECK(b.sync() == app::VaultStatus::on);  // zna już klucz paczki, więc nowego kodu nie potrzebuje
    Pc c(f.dir.path / "c.bin", session);
    CHECK(c.join(first) == app::VaultStatus::bad_code);
    CHECK(c.join(code.reveal()) == app::VaultStatus::on);

    // Serwer oddaje wersję starszą niż znana: nic się nie zmienia.
    auto ahead = b.state();
    ahead.base = app::update_vault(b.owner, *ahead.base, *ahead.key, ahead.local).value();
    REQUIRE(app::save_vault(b.keys, ahead));
    CHECK(b.sync() == app::VaultStatus::suspicious);
    CHECK(b.get("art.iidb") == "iidb-1");

    // Klucz zmieniony w czasie rozmowy z serwerem nie ginie.
    c.set("art.steamgriddb", "id:c");
    CHECK(c.sync() == app::VaultStatus::on);
    const auto old = a.state();
    const auto answer = app::sync_vault(session, old);
    a.set("art.steamgriddb", "id:wlasnie-wpisany");
    CHECK(a.take(answer, old) == app::VaultStatus::on);
    CHECK(a.get("art.steamgriddb") == "id:wlasnie-wpisany");
    CHECK(a.sync() == app::VaultStatus::on);
    CHECK(c.sync() == app::VaultStatus::on);
    CHECK(c.get("art.steamgriddb") == "id:wlasnie-wpisany");

    CHECK(app::delete_vault(session, "zle-haslo-konta").value() == app::VaultStatus::bad_password);
    CHECK(app::delete_vault(session, "krotkie").value() == app::VaultStatus::bad_password);
    CHECK(app::delete_vault(session, kHaslo).value() == app::VaultStatus::off);
    CHECK(app::delete_vault(session, kHaslo).value() == app::VaultStatus::off);
    CHECK(a.sync() == app::VaultStatus::missing);  // sama nie wraca na serwer
    CHECK(a.get("art.iidb") == "iidb-1");
    const auto lost = *a.state().base;
    REQUIRE(c.keys.erase("art.thegamesdb"));  // usunięty, zanim powstała nowa paczka
    const std::string again = c.start();
    CHECK(c.sync() == app::VaultStatus::on);
    CHECK(a.sync() == app::VaultStatus::locked);         // inna paczka: potrzebny jej kod
    CHECK(a.join(again) == app::VaultStatus::conflict);  // usunięty tam klucz nie wraca po cichu
    CHECK(a.sync() == app::VaultStatus::conflict);
    CHECK(app::delete_vault(session, kHaslo).value() == app::VaultStatus::off);
    c.start();
    CHECK(c.sync() == app::VaultStatus::on);
    CHECK(a.sync() == app::VaultStatus::locked);  // nie „uszkodzona”: nikt jej tu jeszcze nie otworzył

    // Serwer odtworzony z kopii oddaje paczkę, którą ten komputer pamięta jako zastąpioną.
    {
        auto db = open_server_db(f);
        auto s = db.prepare("UPDATE user_secret_vaults SET vault_id = ?1, revision = ?2, envelope = ?3");
        REQUIRE(s.has_value());
        REQUIRE(s->bind_text(1, lost.vault_id).has_value());
        REQUIRE(s->bind_int(2, lost.revision).has_value());
        const std::string text = es::api::to_json(lost);
        REQUIRE(s->bind_text(3, text).has_value());
        REQUIRE(s->step().has_value());
    }
    CHECK(a.sync() == app::VaultStatus::suspicious);
    CHECK(a.join(code.reveal()) == app::VaultStatus::suspicious);
    CHECK_FALSE(a.state().key.has_value());
    CHECK(a.get("art.iidb") == "iidb-1");
}

TEST_CASE("8-65: klucze poprzedniej osoby nie przechodza na inne konto", "[fast][vault]") {
    const Dir dir;
    auto keys = SecretStore::open(dir.path / "keys.bin").value();
    const app::VaultOwner ola{std::string(32, 'a'), 7};
    const app::VaultOwner jan{std::string(32, 'a'), 8};
    REQUIRE(keys.set("art.iidb", SecretValue("oli")));
    REQUIRE(keys.set("player.pin", SecretValue("1234")));
    REQUIRE(keys.set(app::kRaKey, SecretValue("Ola:token")));
    CHECK(app::claim_keys(keys, ola) == false);  // klucze sprzed 8-65 należą do obecnego konta
    const auto code = app::make_recovery_code().value();
    REQUIRE(app::save_vault(keys, app::start_vault(app::load_vault(keys, ola), code.reveal()).value()));

    CHECK(app::claim_keys(keys, jan) == true);
    CHECK(app::load_vault(keys, jan).local.empty());
    CHECK_FALSE(app::has_vault(keys));
    CHECK(keys.contains("player.pin"));
    CHECK_FALSE(app::ra_account(keys));
    REQUIRE(keys.set("art.steamgriddb", SecretValue("jana")));
    CHECK(app::claim_keys(keys, jan) == false);

    CHECK(app::claim_keys(keys, ola) == true);  // wraca: własne klucze i otwarta paczka
    const auto back = app::load_vault(keys, ola);
    CHECK(back.local.size() == 1);
    CHECK(back.local.at("art.iidb").reveal() == "oli");
    CHECK(back.key.has_value());
    CHECK(app::ra_account(keys).value().user == "Ola");

    // Inny serwer to inne konto, także z tym samym numerem; powrót przywraca wszystko.
    const app::VaultOwner other_server{std::string(32, 'b'), 7};
    CHECK(app::claim_keys(keys, other_server) == true);
    CHECK(app::keys_owner(keys) == other_server);
    CHECK_FALSE(keys.contains("art.iidb"));
    CHECK_FALSE(app::ra_account(keys));
    CHECK(app::claim_keys(keys, ola) == true);
    CHECK(keys.contains("art.iidb"));
    CHECK(app::ra_account(keys).has_value());
}

TEST_CASE("8-65: dobra paczka przywrocona przed wyslaniem nowej nie jest uznana za cofnieta",
          "[fast][client][vault]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Pc a(f.dir.path / "a.bin", session);
    a.set("art.iidb", "iidb-1");
    const std::string code = a.start();
    CHECK(a.sync() == app::VaultStatus::on);
    const auto envelope = [&](es::db::Sql sql) {
        auto db = open_server_db(f);
        REQUIRE(db.execute(sql).has_value());
    };
    envelope(es::db::Sql("ALTER TABLE user_secret_vaults ADD COLUMN kopia TEXT"));
    envelope(es::db::Sql("UPDATE user_secret_vaults SET kopia = envelope"));
    envelope(es::db::Sql("UPDATE user_secret_vaults SET envelope = NULL"));
    CHECK(a.sync() == app::VaultStatus::missing);
    a.start();
    CHECK_FALSE(a.state().replaces.empty());
    envelope(es::db::Sql("UPDATE user_secret_vaults SET envelope = kopia"));  // administrator odtworzył kopię
    CHECK(a.sync() == app::VaultStatus::locked);
    CHECK(a.join(code) == app::VaultStatus::on);
    CHECK(a.get("art.iidb") == "iidb-1");
}

TEST_CASE("8-84: klucz IGDB znika z komputera i z paczki, takze zalozonej w starszej wersji",
          "[fast][client][vault]") {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    Pc a(f.dir.path / "a.bin", session);
    Pc b(f.dir.path / "b.bin", session);
    a.set("art.iidb", "iidb-1");
    a.set("art.igdb", "id:sekret");
    REQUIRE(a.keys.set("kept:serwer:1:art.igdb", SecretValue("id:innego")));
    const std::string code = a.start();  // paczka z kluczem, jak ze starszej wersji
    const auto old = a.state();
    CHECK(app::open_vault(old.owner, *old.base, *old.key).value().at("art.igdb").reveal() == "id:sekret");

    CHECK(app::drop_unused_keys(a.keys));
    CHECK(a.get("art.igdb") == "-");
    CHECK(a.get("kept:serwer:1:art.igdb") == "-");
    CHECK(a.get("art.iidb") == "iidb-1");
    CHECK(a.sync() == app::VaultStatus::on);
    const auto now = a.state();
    CHECK(app::open_vault(now.owner, *now.base, *now.key).value().at("art.igdb").empty());
    const auto revision = now.base->revision;
    b.set("art.igdb", "id:drugi");  // drugi komputer jeszcze go ma: bez pytania o wybór
    CHECK(b.join(code) == app::VaultStatus::on);
    CHECK(b.get("art.igdb") == "-");
    CHECK(b.get("art.iidb") == "iidb-1");
    CHECK(a.sync() == app::VaultStatus::on);
    CHECK(a.state().base->revision == revision);
}
