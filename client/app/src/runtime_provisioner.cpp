#include "es/cli/app/runtime_provisioner.hpp"

#include <boost/beast/http/verb.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

namespace es::cli::app {

namespace {

namespace json = boost::json;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

std::unexpected<ClientError> db_fail(const char* what) {
    return fail(ClientErrc::storage, std::string("baza klienta: ") + what);
}

ClientResult<net::Response> get(Session& session, std::string target) {
    return session.send(net::Request{boost::beast::http::verb::get, std::move(target), {}, std::nullopt});
}

// Powód odmowy serwera (`detail`), a bez niego kod odpowiedzi.
std::unexpected<ClientError> refused(const net::Response& res, const std::string& what) {
    const auto p = api::parse_problem(res.body());
    return fail(
        ClientErrc::protocol,
        what + ": " +
            (p && p->detail ? *p->detail : "serwer odpowiedział " + std::to_string(res.result_int())));
}

bool runtime_kind(std::string_view package_id) {
    return !runtime_dir(package_id).empty();
}

}  // namespace

std::string runtime_dir(std::string_view package_id) {
    const auto kind = api::package_kind_of(package_id);
    const std::size_t first = package_id.find(':');
    const std::size_t last = package_id.rfind(':');
    if (kind == api::PackageKind::bios_set) {
        return "bios/" + std::string(package_id.substr(first + 1));
    }
    if ((kind != api::PackageKind::emulator && kind != api::PackageKind::emu_core) || first == last) {
        return {};
    }
    const std::string name(package_id.substr(first + 1, last - first - 1));
    const std::string channel(package_id.substr(last + 1));
    if (kind == api::PackageKind::emulator) {
        return "emulators/" + name + "/" + channel;
    }
    // Biblioteka obrazów .ipf (Amiga): rdzeń szuka jej w folderze systemowym RetroArcha, czyli przy BIOS-ach.
    return name == "capsimg" ? "bios/all" : "cores/" + channel;
}

std::string rom_dir(const std::string& base, const api::RuntimeResolution& runtime) {
    return base + "/" + runtime.system_id + "/" + runtime.game_id.substr(runtime.game_id.rfind(':') + 1) +
           "/" + std::to_string(runtime.variant_id);
}

ClientResult<std::vector<api::RuntimePackage>> RuntimeProvisioner::missing() {
    auto res = get(*session_, "/api/v1/runtime/packages");
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return refused(*res, "lista emulatorów");
    }
    auto set = api::parse_runtime_set(res->body());
    if (!set) {
        return fail(ClientErrc::protocol, "lista emulatorów: odpowiedź spoza kontraktu");
    }
    std::vector<api::RuntimePackage> out;
    for (api::RuntimePackage& p : set->items) {
        const auto state = installer_->state_of(p.package);
        if (!state) {
            return std::unexpected(state.error());
        }
        if (*state != std::optional<std::string>("installed") && runtime_kind(p.package)) {
            out.push_back(std::move(p));
        }
    }
    return out;
}

ClientResult<void> RuntimeProvisioner::fetch(const std::string& package_id, const std::string& rel_dir,
                                             const InstallOptions& options) {
    const auto state = installer_->state_of(package_id);
    if (!state) {
        return std::unexpected(state.error());
    }
    if (*state == std::optional<std::string>("installed")) {
        return {};
    }
    return installer_->install(package_id, rel_dir, {}, options);
}

ClientResult<void> RuntimeProvisioner::install(const std::string& package_id, const InstallOptions& options) {
    const std::string dir = runtime_dir(package_id);
    if (dir.empty()) {
        return fail(ClientErrc::protocol, "nieznany pakiet emulatora " + package_id);
    }
    return fetch(package_id, dir, options);
}

ClientResult<std::size_t> RuntimeProvisioner::prune(const std::vector<std::string>& gone) {
    std::size_t removed = 0;
    ClientResult<void> first;  // zajęty plik jednego pakietu nie wstrzymuje pozostałych
    for (const std::string& id : gone) {
        if (!runtime_kind(id)) {
            continue;
        }
        auto used = db_->prepare(
            "SELECT 1 FROM runtime_bindings WHERE emulator_pkg = ?1 OR core_pkg = ?1 OR ?1 IN "
            "(SELECT value FROM json_each(COALESCE(bios_pkgs_json, '[]'))) LIMIT 1");
        if (!used || !used->bind_text(1, id)) {
            return db_fail("pakiety gier");
        }
        const auto row = used->step();
        if (!row) {
            return db_fail("pakiety gier");
        }
        if (*row) {
            continue;
        }
        if (auto r = installer_->uninstall(id); r) {
            ++removed;
        } else if (first) {
            first = std::move(r);
        }
    }
    if (!first) {
        return std::unexpected(std::move(first.error()));
    }
    return removed;
}

ClientResult<api::RuntimeResolution> RuntimeProvisioner::resolve(const std::string& game_id) {
    auto rt = ask_runtime(game_id, std::nullopt);
    if (!rt || rt->variant_source != api::VariantChoiceSource::default_) {
        return rt;
    }
    const auto bound = binding(game_id);
    if (!bound) {
        return std::unexpected(bound.error());
    }
    if (!*bound || (*bound)->variant_id == rt->variant_id) {
        return rt;
    }
    const auto state = installer_->state_of((*bound)->rom);
    if (!state) {
        return std::unexpected(state.error());
    }
    if (*state != std::optional<std::string>("installed")) {
        return rt;
    }
    auto kept = ask_runtime(game_id, (*bound)->variant_id);
    // Odmowa = serwer nie ma już tej wersji: zostaje domyślna.
    return kept || kept.error().code != ClientErrc::protocol ? kept : rt;
}

ClientResult<api::RuntimeResolution> RuntimeProvisioner::ask_runtime(const std::string& game_id,
                                                                     std::optional<std::int64_t> variant) {
    auto res = get(*session_, "/api/v1/games/" + game_id + "/runtime" +
                                  (variant ? "?variant=" + std::to_string(*variant) : ""));
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return refused(*res, "uruchomienie gry");
    }
    auto rt = api::parse_runtime_resolution(res->body());
    if (!rt || rt->game_id != game_id) {
        return fail(ClientErrc::protocol, "uruchomienie gry: odpowiedź spoza kontraktu");
    }
    return std::move(*rt);
}

ClientResult<void> RuntimeProvisioner::choose_variant(const std::string& game_id,
                                                      std::optional<std::int64_t> variant) {
    const json::object body{{"variant_id", variant ? json::value(*variant) : json::value()}};
    return put_choice("/api/v1/me/games/" + game_id + "/variant", json::serialize(body), "wybór wersji gry");
}

ClientResult<void> RuntimeProvisioner::choose_game_emulator(
    const std::string& game_id, const std::optional<api::EmulatorChoice>& choice) {
    return put_choice("/api/v1/me/games/" + game_id + "/emulator",
                      api::to_json(api::EmulatorChoiceRequest{choice}), "wybór emulatora");
}

ClientResult<api::SystemEmulatorList> RuntimeProvisioner::system_emulators() {
    auto res = get(*session_, "/api/v1/me/systems/emulators");
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return refused(*res, "emulatory platform");
    }
    auto list = api::parse_system_emulator_list(res->body());
    if (!list) {
        return fail(ClientErrc::protocol, "emulatory platform: odpowiedź spoza kontraktu");
    }
    return std::move(*list);
}

ClientResult<void> RuntimeProvisioner::choose_system_emulator(
    const std::string& system_id, const std::optional<api::EmulatorChoice>& choice) {
    return put_choice("/api/v1/me/systems/" + system_id + "/emulator",
                      api::to_json(api::EmulatorChoiceRequest{choice}), "wybór emulatora");
}

ClientResult<void> RuntimeProvisioner::put_choice(const std::string& path, std::string body,
                                                  const char* what) {
    auto res =
        session_->send(net::Request{boost::beast::http::verb::put, path, std::move(body), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    // 409 = wybór zapisany, ale serwer nie ma jeszcze emulatora tej gry (powód pokaże widok gry).
    if (res->result_int() / 100 != 2 && res->result_int() != 409) {
        return refused(*res, what);
    }
    return {};
}

ClientResult<void> RuntimeProvisioner::wait_ready(const std::string& package_id,
                                                  const InstallOptions& options) {
    bool announced = false;
    while (true) {
        auto res = get(*session_, "/api/v1/packages/" + package_id + "/index");
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() == 200) {
            return {};
        }
        if (res->result_int() != 202) {
            return refused(*res, "pliki gry");
        }
        if (options.stage && !announced) {
            options.stage("Serwer przygotowuje pliki gry");
            announced = true;
        }
        for (int i = 0; i < 10; ++i) {  // sekunda przerwy, anulowanie od razu
            if (options.cancel && options.cancel()) {
                return fail(ClientErrc::cancelled, "przerwane na żądanie");
            }
            if (options.pause && options.pause()) {
                return fail(ClientErrc::paused, "wstrzymane");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

ClientResult<void> RuntimeProvisioner::install_game(const api::RuntimeResolution& runtime,
                                                    const InstallOptions& options) {
    std::vector<std::string> parts = runtime.bios;
    parts.push_back(runtime.emulator);
    if (runtime.core) {
        parts.push_back(*runtime.core);
    }
    for (const std::string& id : parts) {
        if (auto r = install(id, options); !r) {
            return r;
        }
    }
    const auto state = installer_->state_of(runtime.rom);
    if (!state) {
        return std::unexpected(state.error());
    }
    if (*state != std::optional<std::string>("installed")) {
        if (auto r = wait_ready(runtime.rom, options); !r) {
            return r;
        }
        if (options.stage) {
            options.stage("Instalacja");
        }
        if (auto r = fetch(runtime.rom, rom_dir(installer_->base_dir(kRomsDirKey, "roms"), runtime), options);
            !r) {
            return r;
        }
    }
    const json::value whole = json::parse(api::to_json(runtime));
    auto st = db_->prepare(
        "INSERT OR REPLACE INTO runtime_bindings(game_id, variant_id, rom_pkg, emulator_pkg, core_pkg, "
        "bios_pkgs_json, launch_profile_json, updated_at) "
        "VALUES(?1, ?2, ?3, ?4, NULLIF(?5, ''), ?6, ?7, ?8)");
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch())
                         .count();
    if (!st || !st->bind_text(1, runtime.game_id) || !st->bind_int(2, runtime.variant_id) ||
        !st->bind_text(3, runtime.rom) || !st->bind_text(4, runtime.emulator) ||
        !st->bind_text(5, runtime.core.value_or("")) ||
        !st->bind_text(6, json::serialize(json::value_from(runtime.bios))) ||
        !st->bind_text(7, json::serialize(whole.at("launch_profile"))) || !st->bind_int(8, now) ||
        !st->step()) {
        return db_fail("zestaw gry");
    }
    return {};
}

ClientResult<std::optional<RuntimeBinding>> RuntimeProvisioner::binding(const std::string& game_id) {
    auto st = db_->prepare(
        "SELECT rom_pkg, emulator_pkg, core_pkg, variant_id FROM runtime_bindings b WHERE game_id = ?1 OR "
        "game_id IN (SELECT r.game_id FROM releases r WHERE r.main_id = ?1) ORDER BY EXISTS (SELECT 1 FROM "
        "packages_installed p WHERE p.package_id = b.rom_pkg AND p.state = 'installed') DESC, game_id = ?1 "
        "DESC, updated_at DESC LIMIT 1");
    if (!st || !st->bind_text(1, game_id)) {
        return db_fail("zestaw gry");
    }
    const auto row = st->step();
    if (!row) {
        return db_fail("zestaw gry");
    }
    if (!*row) {
        return std::nullopt;
    }
    RuntimeBinding b{st->column_int(3), st->column_text(0), st->column_text(1), std::nullopt};
    if (!st->column_is_null(2)) {
        b.core = st->column_text(2);
    }
    return b;
}

ClientResult<void> RuntimeProvisioner::uninstall_game(const std::string& game_id,
                                                      const std::string& rom_pkg) {
    // Dołączone wydania (8-11) zainstalowane, gdy stały na liście same, leżą we własnych folderach.
    std::vector<std::string> bases{rom_pkg};
    auto joined = db_->prepare(
        "SELECT DISTINCT b.rom_pkg FROM runtime_bindings b JOIN packages_installed p ON p.package_id = "
        "b.rom_pkg "
        "WHERE b.rom_pkg <> ?2 AND (b.game_id = ?1 OR b.game_id IN (SELECT game_id FROM releases WHERE "
        "main_id "
        "= ?1))");
    if (!joined || !joined->bind_text(1, game_id) || !joined->bind_text(2, rom_pkg)) {
        return db_fail("wydania gry");
    }
    while (true) {
        const auto row = joined->step();
        if (!row) {
            return db_fail("wydania gry");
        }
        if (!*row) {
            break;
        }
        bases.push_back(joined->column_text(0));
    }
    std::vector<std::string> roms;
    for (const std::string& base : bases) {
        auto current = installer_->installed(base);
        if (!current) {
            continue;
        }
        // `roms/<system>/<skrót gry>/`: obok leżą inne wersje tej samej gry.
        const std::string& dir = current->first.rel_dir;
        const std::string game_dir = dir.substr(0, dir.rfind('/') + 1);
        auto st = db_->prepare(
            "SELECT package_id FROM packages_installed WHERE substr(rel_dir, 1, length(?1)) = ?1 AND "
            "package_id LIKE 'rom:%' AND package_id <> ?2");
        if (!st || !st->bind_text(1, game_dir) || !st->bind_text(2, base)) {
            return db_fail("wersje gry");
        }
        while (true) {
            const auto row = st->step();
            if (!row) {
                return db_fail("wersje gry");
            }
            if (!*row) {
                break;
            }
            roms.push_back(st->column_text(0));
        }
    }
    roms.insert(roms.end(), bases.begin(), bases.end());
    std::ranges::sort(roms);
    const auto twice = std::ranges::unique(roms);
    roms.erase(twice.begin(), twice.end());
    for (const std::string& id : roms) {
        if (auto r = installer_->uninstall(id); !r) {
            return r;
        }
    }
    auto st = db_->prepare(
        "DELETE FROM runtime_bindings WHERE game_id = ?1 OR rom_pkg = ?2 OR game_id IN (SELECT game_id FROM "
        "releases WHERE main_id = ?1)");
    if (!st || !st->bind_text(1, game_id) || !st->bind_text(2, rom_pkg) || !st->step()) {
        return db_fail("zestaw gry");
    }
    return {};
}

}  // namespace es::cli::app
