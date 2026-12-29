// Panel lokalny (ADR 0019, admin-local.yaml): konta, ostatni administrator, kody, zgłoszenia, urządzenia,
// sekrety.
#include "es/srv/app/admin.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <functional>
#include <random>
#include <string>

using namespace es::srv::app;
using namespace es::srv::infra;
using es::api::ErrorCode;
using es::api::NetworkZone;
using es::api::UserRole;

namespace {

std::string link_of(std::string_view code) {
    return "esn-enroll:?host=emustart.lan&port=8443&code=" + std::string(code);
}

// Hasła testowe z fikstury, nie dane logowania.
const std::string kHaslo = "bardzo-dlugie-haslo";  // skipcq: SCT-A000
const std::string kActor = "local:S-1-5-21-1";
const std::string kSekret = "wartosc-sekretu-github";  // skipcq: SCT-A000

class FakeHasher final : public PasswordHasher {
public:
    std::function<void()> during_hash;  // zmiana innego konta w trakcie haszowania bez blokady bazy
    std::string hash(std::string_view p) override {
        if (during_hash) {
            during_hash();
        }
        return "h:" + std::string(p);
    }
    bool verify(std::string_view stored, std::string_view p) override {
        return stored == "h:" + std::string(p);
    }
};

struct Dir {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("es_admin_test_" + std::to_string(std::random_device{}()));
    Dir() { std::filesystem::create_directories(path); }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

Database migrated() {
    auto db = Database::open_memory();
    REQUIRE(db.has_value());
    REQUIRE(migrate(*db, server_migrations()).has_value());
    return std::move(*db);
}

struct Fixture {
    Dir dir;
    Database db = migrated();
    AccountStore store{db};
    FakeHasher hasher;
    UnixMs clock = 1'000'000;
    AuthService auth{store, hasher, AuthConfig{std::string(32, 'a')}, [this] { return clock; }};
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    JobStore jobs{db};
    AdminService admin{store,
                       auth,
                       secrets,
                       jobs,
                       AdminConfig{std::string(32, 'a'),
                                   std::string(64, 'b'),
                                   link_of,
                                   {es::api::ServerJobKind::gc},
                                   dir.path / "data"},
                       [this] { return clock; }};

    Id add(const std::string& login, UserRole role) {
        return admin.create_user(es::api::AdminUserCreate{login, kHaslo, role, std::nullopt}, kActor)
            .value()
            .id;
    }

    std::int64_t audit_count(const std::string& action) {
        auto s = db.prepare("SELECT COUNT(*) FROM audit_log WHERE action = ?1 AND actor = ?2");
        REQUIRE(s.has_value());
        REQUIRE(s->bind_text(1, action).has_value());
        REQUIRE(s->bind_text(2, kActor).has_value());
        REQUIRE(s->step().value());
        return s->column_int(0);
    }
};

template <class T>
ErrorCode code_of(const AdminResult<T>& r) {
    REQUIRE_FALSE(r.has_value());
    return r.error();
}

const Peer kHome{NetworkZone::private_, "192.168.1.10"};

}  // namespace

TEST_CASE("Panel: pierwsze konto administratora i ochrona ostatniego administratora", "[fast][admin]") {
    Fixture f;
    CHECK(f.admin.users().value().items.empty());
    const Id root = f.add("root", UserRole::admin);  // T-08: pierwszy administrator z panelu
    CHECK(f.audit_count("user.create") == 1);

    CHECK(code_of(f.admin.patch_user(root, {UserRole::user, {}, {}, {}}, kActor)) == ErrorCode::conflict);
    CHECK(code_of(f.admin.patch_user(root, {{}, {}, {}, true}, kActor)) == ErrorCode::conflict);
    CHECK(code_of(f.admin.delete_user(root, kActor)) == ErrorCode::conflict);
    CHECK(code_of(f.admin.patch_user(999, {{}, {}, {}, true}, kActor)) == ErrorCode::not_found);

    const Id second = f.add("drugi", UserRole::admin);
    const auto disabled = f.admin.patch_user(root, {{}, {}, {}, true}, kActor).value();
    CHECK(disabled.disabled_at.has_value());
    CHECK(code_of(f.admin.delete_user(second, kActor)) == ErrorCode::conflict);  // jedyny aktywny
    CHECK(code_of(f.admin.create_user({"root", kHaslo, UserRole::user, std::nullopt}, kActor)) ==
          ErrorCode::conflict);
}

TEST_CASE("8-100: zmiana konta nie zostawia serwera bez administratora i zapisuje sie w calosci",
          "[fast][admin]") {
    Fixture f;
    const Id root = f.add("root", UserRole::admin);
    const Id second = f.add("drugi", UserRole::admin);
    const std::string other = "inne-dlugie-haslo";  // skipcq: SCT-A000
    f.hasher.during_hash = [&] {
        REQUIRE(f.admin.patch_user(second, {UserRole::user, {}, {}, {}}, kActor).has_value());
    };
    CHECK(code_of(f.admin.patch_user(root, {UserRole::user, other, {}, {}}, kActor)) == ErrorCode::conflict);
    f.hasher.during_hash = nullptr;
    CHECK(f.store.count_active_admins().value() == 1);
    CHECK(f.store.find_user_by_login("root").value()->second == "h:" + kHaslo);

    // Zajęte konto Steam cofa też hasło z tego samego żądania.
    const std::string steam = "76561198000000001";
    REQUIRE(f.admin.patch_user(second, {{}, {}, std::optional<std::string>(steam), {}}, kActor).has_value());
    CHECK(code_of(f.admin.patch_user(root, {{}, other, std::optional<std::string>(steam), {}}, kActor)) ==
          ErrorCode::conflict);
    CHECK(f.store.find_user_by_login("root").value()->second == "h:" + kHaslo);
    CHECK(f.audit_count("user.password") == 0);
}

TEST_CASE("8-85: numer usunietego konta nie wraca do nowego", "[fast][admin]") {
    Fixture f;
    f.add("root", UserRole::admin);
    const Id gone = f.add("alice", UserRole::user);
    REQUIRE(f.admin.delete_user(gone, kActor).has_value());
    f.clock += 5000;
    CHECK(f.add("bob", UserRole::user) > gone);
}

TEST_CASE("Panel: steam_id64 unikalny, zmiana roli i hasla", "[fast][admin]") {
    Fixture f;
    f.add("root", UserRole::admin);
    const Id alice =
        f.admin.create_user({"alice", kHaslo, UserRole::user, "76561198000000001"}, kActor).value().id;
    CHECK(code_of(f.admin.create_user({"bob", kHaslo, UserRole::user, "76561198000000001"}, kActor)) ==
          ErrorCode::conflict);
    CHECK_FALSE(f.store.find_user_by_login("bob").value().has_value());  // konto nie zostało

    const auto patched =
        f.admin
            .patch_user(alice, {UserRole::admin, "nowe-dlugie-haslo", std::optional<std::string>{}, {}},
                        kActor)
            .value();
    CHECK(patched.role == UserRole::admin);
    CHECK_FALSE(patched.steam_id64.has_value());
    CHECK(f.store.find_user_by_login("alice").value()->second == "h:nowe-dlugie-haslo");
    CHECK(f.admin.users().value().items.size() == 2);
}

TEST_CASE("Panel: kod rejestracji pokazany raz, enroll_uri, uniewaznienie", "[fast][admin]") {
    Fixture f;
    f.add("root", UserRole::admin);
    const Id alice = f.add("alice", UserRole::user);
    const auto code = f.admin.create_enroll_code({alice, 120}, kActor).value();
    CHECK(code.expires_at == f.clock + 120'000);
    CHECK(code.enroll_uri == link_of(code.code));
    const auto list = f.admin.enroll_codes().value();
    REQUIRE(list.items.size() == 1);
    CHECK(list.items[0].id == code.id);

    REQUIRE(f.admin.revoke_enroll_code(code.id, kActor).has_value());
    CHECK(f.admin.enroll_codes().value().items.empty());
    CHECK(code_of(f.admin.revoke_enroll_code(code.id, kActor)) == ErrorCode::not_found);
    const auto enrolled = f.auth.enroll(es::api::EnrollRequest{"alice", kHaslo, "PC", code.code}, kHome);
    REQUIRE_FALSE(enrolled.has_value());
    CHECK(enrolled.error() == ErrorCode::unauthorized);
    CHECK(code_of(f.admin.create_enroll_code({999, 600}, kActor)) == ErrorCode::not_found);
}

TEST_CASE("Panel: zgloszenie zatwierdzone w panelu, urzadzenie uniewaznione", "[fast][admin]") {
    Fixture f;
    f.add("root", UserRole::admin);
    const Id alice = f.add("alice", UserRole::user);
    REQUIRE(
        f.auth.enroll(es::api::EnrollRequest{"alice", kHaslo, "Laptop", std::nullopt}, kHome).has_value());
    const auto requests = f.admin.enroll_requests().value();
    REQUIRE(requests.items.size() == 1);
    REQUIRE(f.admin.decide(requests.items[0].id, true, kActor).has_value());
    CHECK(code_of(f.admin.decide(requests.items[0].id, true, kActor)) == ErrorCode::conflict);

    const auto devices = f.admin.devices(alice, std::nullopt).value();
    REQUIRE(devices.items.size() == 1);
    CHECK(devices.items[0].login == "alice");
    CHECK(devices.items[0].name == "Laptop");
    REQUIRE(f.admin.revoke_device(devices.items[0].id, kActor).has_value());
    CHECK(f.admin.devices(std::nullopt, es::api::DeviceState::revoked).value().items.size() == 1);
    CHECK(f.admin.devices(std::nullopt, es::api::DeviceState::active).value().items.empty());
    CHECK(f.audit_count("device.revoke") == 1);
}

TEST_CASE("Panel: sekret zapisany bez zwracania wartosci, dziennik bez wartosci", "[fast][admin]") {
    Fixture f;
    CHECK_FALSE(f.admin.secrets().value().items.empty());
    REQUIRE(f.admin.put_secret(es::api::SecretName::github_token, kSekret, kActor).has_value());
    bool github_set = false;
    for (const auto& s : f.admin.secrets().value().items) {
        if (s.name == es::api::SecretName::github_token) {
            github_set = s.set;
        }
    }
    CHECK(github_set);
    CHECK(f.secrets.get("github_token").has_value());

    auto s = f.db.prepare("SELECT COUNT(*) FROM audit_log WHERE detail LIKE ?1 OR action LIKE ?1");
    REQUIRE(s.has_value());
    REQUIRE(s->bind_text(1, "%" + kSekret + "%").has_value());
    REQUIRE(s->step().value());
    CHECK(s->column_int(0) == 0);
    CHECK(f.audit_count("secret.put") == 1);

    REQUIRE(f.admin.delete_secret(es::api::SecretName::github_token, kActor).has_value());
    CHECK(code_of(f.admin.delete_secret(es::api::SecretName::github_token, kActor)) == ErrorCode::not_found);
}

TEST_CASE("8-56: komplet klucza IGDB od razu uruchamia rozpoznawanie", "[fast][admin]") {
    Fixture f;
    const auto active = [&] {
        return f.jobs.active(es::api::ServerJobKind::description_resolve, "igdb").value();
    };
    REQUIRE(f.admin.put_secret(es::api::SecretName::igdb_client_id, "syntetyczny-id", kActor).has_value());
    CHECK_FALSE(active().has_value());
    REQUIRE(f.admin.put_secret(es::api::SecretName::igdb_client_secret, kSekret, kActor).has_value());
    CHECK(active().has_value());
}

TEST_CASE("Panel: zadania - uruchomienie gc, rodzaj bez obslugi, akcje i 409", "[fast][admin]") {
    Fixture f;
    const auto started = f.admin.start_job({es::api::ServerJobKind::gc, std::nullopt}, kActor).value();
    CHECK(started.created);
    CHECK(started.job.state == es::api::ServerJobState::queued);
    const auto same = f.admin.start_job({es::api::ServerJobKind::gc, std::nullopt}, kActor).value();
    CHECK_FALSE(same.created);
    CHECK(same.job.id == started.job.id);
    // Zaplanowane na później (jak dobowy przegląd) → ręczne zlecenie przesuwa na teraz; termin w przeszłości
    // bez zmian.
    REQUIRE(f.db.execute("UPDATE jobs SET next_run_at = 9000000 WHERE kind = 'gc'").has_value());
    f.clock = 2'000'000;
    CHECK(f.admin.start_job({es::api::ServerJobKind::gc, std::nullopt}, kActor).value().job.next_run_at ==
          2'000'000);
    f.clock = 3'000'000;
    CHECK(f.admin.start_job({es::api::ServerJobKind::gc, std::nullopt}, kActor).value().job.next_run_at ==
          2'000'000);
    // 8-103: wstrzymane rusza.
    REQUIRE(f.db.execute("UPDATE jobs SET state = 'paused' WHERE kind = 'gc'").has_value());
    CHECK(f.admin.start_job({es::api::ServerJobKind::gc, std::nullopt}, kActor).value().job.state ==
          es::api::ServerJobState::queued);
    CHECK(code_of(f.admin.start_job({es::api::ServerJobKind::emu_check, std::nullopt}, kActor)) ==
          ErrorCode::validation_failed);  // brak obsługi w tej wersji
    CHECK(code_of(f.admin.start_job({es::api::ServerJobKind::gc, "1"}, kActor)) ==
          ErrorCode::validation_failed);
    CHECK(code_of(f.admin.start_job({es::api::ServerJobKind::gog_ingest, std::nullopt}, kActor)) ==
          ErrorCode::validation_failed);

    const Id id = started.job.id;
    CHECK(code_of(f.admin.job_action(id, es::api::ServerJobAction::resume, kActor)) == ErrorCode::conflict);
    CHECK(f.admin.job_action(id, es::api::ServerJobAction::pause, kActor).value().state ==
          es::api::ServerJobState::paused);
    CHECK(f.admin.job_action(id, es::api::ServerJobAction::resume, kActor).value().state ==
          es::api::ServerJobState::queued);
    // 8-83: zadanie zaplanowane na później rusza od razu; bez terminu w przyszłości nie ma czego
    // przyspieszać.
    REQUIRE(f.db.execute("UPDATE jobs SET next_run_at = 9000000 WHERE kind = 'gc'").has_value());
    CHECK(f.admin.job_action(id, es::api::ServerJobAction::start, kActor).value().next_run_at == f.clock);
    CHECK(code_of(f.admin.job_action(id, es::api::ServerJobAction::start, kActor)) == ErrorCode::conflict);
    // GC w trakcie usuwania (punkt kontrolny listy) nie daje się wstrzymać.
    // Checkpoints are only persisted for running jobs, not queued jobs.
    const auto running = f.jobs.claim_due(f.clock);
    REQUIRE(running.has_value());
    REQUIRE(running->has_value());
    REQUIRE((*running)->id == id);
    REQUIRE(f.jobs.set_checkpoint(id, "gc", "1 1 0 0").has_value());
    REQUIRE(f.jobs.checkpoint(id, "gc").value() == "1 1 0 0");
    CHECK(code_of(f.admin.job_action(id, es::api::ServerJobAction::pause, kActor)) == ErrorCode::conflict);
    CHECK(f.admin.job_action(id, es::api::ServerJobAction::cancel, kActor).value().state ==
          es::api::ServerJobState::cancelled);
    CHECK(code_of(f.admin.job_action(999, es::api::ServerJobAction::cancel, kActor)) == ErrorCode::not_found);
    CHECK(f.admin.jobs(std::nullopt, std::nullopt).value().items.size() == 1);
    CHECK(f.audit_count("job.cancel") == 1);
}

TEST_CASE("Panel: ustawienia - domyslne, zmiana i dziennik", "[fast][admin]") {
    Fixture f;
    const auto view = f.admin.settings().value();
    CHECK(view.values == view.defaults);
    es::api::SettingsPatch patch;
    patch.changes["gog.check_interval"] = 3;
    const auto changed = f.admin.patch_settings(patch, kActor).value();
    CHECK(changed.values.at("gog.check_interval") == 3);
    CHECK(changed.defaults.at("gog.check_interval") == 7);
    CHECK(f.audit_count("settings.set") == 1);
    patch.changes["gog.check_interval"] = std::nullopt;
    CHECK(f.admin.patch_settings(patch, kActor).value().values.at("gog.check_interval") == 7);
}

TEST_CASE("Panel: korzenie biblioteki - walidacja sciezki, jeden gog, zagniezdzenie, usuniecie",
          "[fast][admin]") {
    Fixture f;
    namespace fs = std::filesystem;
    for (const char* d : {"data/x", "lib/roms/sub", "gog", "gog2"}) {
        fs::create_directories(f.dir.path / d);
    }
    const auto make = [&](es::api::LibraryRootKind kind, const fs::path& p) {
        es::api::LibraryRootCreate req;
        req.kind = kind;
        const std::u8string u = p.u8string();
        req.path.assign(u.begin(), u.end());
        return f.admin.create_library_root(req, kActor);
    };
    using es::api::LibraryRootKind;
    const auto roms = make(LibraryRootKind::roms, f.dir.path / "lib" / "roms");
    REQUIRE(roms.has_value());
    CHECK(roms->files == 0);
    CHECK(roms->scan_interval_h == 24);
    CHECK(code_of(make(LibraryRootKind::roms, f.dir.path / "lib" / "roms" / "sub")) == ErrorCode::conflict);
    CHECK(code_of(make(LibraryRootKind::roms, f.dir.path / "lib")) ==
          ErrorCode::conflict);  // zawiera inny korzeń
    CHECK(code_of(make(LibraryRootKind::roms, f.dir.path / "data" / "x")) == ErrorCode::invalid_path);
    CHECK(code_of(make(LibraryRootKind::roms, f.dir.path / "brak")) == ErrorCode::invalid_path);
    CHECK(code_of(make(LibraryRootKind::roms, fs::path(R"(\\host\share\roms)"))) == ErrorCode::invalid_path);
    CHECK(code_of(make(LibraryRootKind::roms, fs::path("C:/Windows/System32"))) == ErrorCode::invalid_path);

    const auto gog = make(LibraryRootKind::gog, f.dir.path / "gog");
    REQUIRE(gog.has_value());
    CHECK(code_of(make(LibraryRootKind::gog, f.dir.path / "gog2")) == ErrorCode::conflict);
    CHECK(f.admin.library_roots().value().items.size() == 2);
    CHECK(f.audit_count("library_root.create") == 2);

    // 8-49: skan całego folderu na żądanie; drugi raz to samo zadanie, folder GOG nie jest skanowany.
    const auto scan = f.admin.scan_library_root(roms->id, kActor);
    REQUIRE(scan.has_value());
    REQUIRE(f.db.execute("UPDATE jobs SET state = 'paused' WHERE kind = 'rom_index'").has_value());
    CHECK(f.admin.scan_library_root(roms->id, kActor).value() == *scan);
    CHECK(f.db.query_text("SELECT state FROM jobs WHERE kind = 'rom_index' AND target = CAST((SELECT id FROM "
                          "library_roots WHERE kind = 'roms') AS TEXT)")
              .value() == std::optional<std::string>("queued"));
    CHECK(code_of(f.admin.scan_library_root(gog->id, kActor)) == ErrorCode::validation_failed);
    CHECK(code_of(f.admin.scan_library_root(999, kActor)) == ErrorCode::not_found);
    // 8-98: usuwanie brakujących gier z listy to osobne zadanie z własnym wpisem w dzienniku.
    const auto forget = f.admin.scan_library_root(roms->id, kActor, true);
    REQUIRE(forget.has_value());
    CHECK(*forget != *scan);
    CHECK(f.audit_count("library_root.forget_missing") == 1);

    // Korzeń bez zaindeksowanych plików znika z panelu.
    CHECK(f.admin.delete_library_root(roms->id, kActor).has_value());
    CHECK(code_of(f.admin.delete_library_root(roms->id, kActor)) == ErrorCode::not_found);
    CHECK(f.audit_count("library_root.delete") == 1);
}

TEST_CASE("Panel 5c-12: extras GOG - czekajace najpierw, POBIERZ/POMIN na stale, ingest tylko pobranej gry",
          "[fast][admin]") {
    Fixture f;
    REQUIRE(f.db.execute("INSERT INTO gog_products(product_id, kind, owned, title, current_build_id) VALUES "
                         "('10', 'game', 1, 'Gra', '400'), ('11', 'game', 1, 'Abc', NULL)")
                .has_value());
    REQUIRE(
        f.db.execute("INSERT INTO gog_extras(product_id, extra_id, name, type, size, class, decision) VALUES "
                     "('10', '1', 'Manual', 'manuals', 5, 'manual', 'include'), "
                     "('10', '2', 'Gra Legacy 1.63', 'game add-ons', 9, 'goodies', 'pending'), "
                     "('11', '3', 'Classic', 'goodies', 7, 'game_version', 'pending')")
            .has_value());
    const auto list = f.admin.gog_extras().value().items;
    REQUIRE(list.size() == 3);
    CHECK(list[0].extra_id == "3");  // czekające najpierw, potem tytuł gry
    CHECK(list[1].extra_id == "2");
    CHECK(list[1].title == "Gra");
    CHECK(list[2].decision == es::api::ExtrasDecision::include);

    const auto ingests = [&] {
        return f.jobs.list(std::nullopt, es::api::ServerJobKind::gog_ingest, 100).value().size();
    };
    REQUIRE(f.admin.set_gog_extra_decision("10", "2", es::api::GogExtraDecision{true}, kActor).has_value());
    CHECK(ingests() == 1);
    REQUIRE(f.admin.set_gog_extra_decision("11", "3", es::api::GogExtraDecision{false}, kActor).has_value());
    CHECK(ingests() == 1);  // gra niepobrana: bez pobierania
    CHECK(code_of(f.admin.set_gog_extra_decision("10", "99", es::api::GogExtraDecision{true}, kActor)) ==
          ErrorCode::not_found);
    const auto after = f.admin.gog_extras().value().items;
    CHECK(std::ranges::none_of(after,
                               [](const auto& x) { return x.decision == es::api::ExtrasDecision::pending; }));
    CHECK(f.audit_count("gog.extra_decision") == 2);
}

TEST_CASE("Panel: folder extras GOG - walidacja, korzen biblioteki, wyczyszczenie, audyt", "[fast][admin]") {
    Fixture f;
    namespace fs = std::filesystem;
    for (const char* d : {"data/x", "extras", "lib/roms"}) {
        fs::create_directories(f.dir.path / d);
    }
    const auto set = [&](std::optional<fs::path> p) {
        es::api::GogExtrasFolder req;
        if (p) {
            const std::u8string u = p->u8string();
            req.path = std::string(u.begin(), u.end());
        }
        return f.admin.set_gog_extras_folder(req, kActor);
    };
    CHECK_FALSE(f.admin.gog_extras_folder().value().path.has_value());
    es::api::LibraryRootCreate root;
    root.kind = es::api::LibraryRootKind::roms;
    const std::u8string lib = (f.dir.path / "lib" / "roms").u8string();
    root.path.assign(lib.begin(), lib.end());
    REQUIRE(f.admin.create_library_root(root, kActor).has_value());

    CHECK(code_of(set(f.dir.path / "data" / "x")) == ErrorCode::invalid_path);
    CHECK(code_of(set(f.dir.path / "brak")) == ErrorCode::invalid_path);
    CHECK(code_of(set(f.dir.path / "lib")) == ErrorCode::conflict);  // zawiera korzeń biblioteki
    const auto ok = set(f.dir.path / "extras");
    REQUIRE(ok.has_value());
    REQUIRE(ok->path.has_value());
    CHECK(f.admin.gog_extras_folder().value() == *ok);
    CHECK(set(std::nullopt).value().path == std::nullopt);
    CHECK_FALSE(f.admin.gog_extras_folder().value().path.has_value());
    CHECK(f.audit_count("gog.extras_folder") == 2);
}

TEST_CASE("Panel: rom_index dopuszcza wszystkie korzenie lub cel liczbowy", "[fast][admin]") {
    Fixture f;
    AdminService rom_admin{f.store,
                           f.auth,
                           f.secrets,
                           f.jobs,
                           AdminConfig{std::string(32, 'a'),
                                       std::string(64, 'b'),
                                       link_of,
                                       {es::api::ServerJobKind::gc, es::api::ServerJobKind::rom_index},
                                       f.dir.path / "data"},
                           [&f] { return f.clock; }};
    // The documented API permits an omitted target: scan all ROM roots.
    const auto all = rom_admin.start_job({es::api::ServerJobKind::rom_index, std::nullopt}, kActor);
    REQUIRE(all.has_value());
    CHECK(all->job.kind == es::api::ServerJobKind::rom_index);
    CHECK(code_of(rom_admin.start_job({es::api::ServerJobKind::rom_index, std::string("")}, kActor)) ==
          ErrorCode::validation_failed);
    CHECK(code_of(rom_admin.start_job({es::api::ServerJobKind::rom_index, std::string("abc")}, kActor)) ==
          ErrorCode::validation_failed);
    const auto ok = rom_admin.start_job({es::api::ServerJobKind::rom_index, std::string("1")}, kActor);
    REQUIRE(ok.has_value());
    CHECK(ok->job.kind == es::api::ServerJobKind::rom_index);
    CHECK(ok->job.target == "1");
}
