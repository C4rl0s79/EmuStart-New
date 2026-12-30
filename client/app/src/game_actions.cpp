#include "es/cli/app/game_actions.hpp"

#include "es/cli/app/account_prefs.hpp"
#include "es/cli/app/runtime_provisioner.hpp"
#include "es/cli/infra/process.hpp"
#include "es/common/path.hpp"
#include "es/manifest/plan.hpp"

#include <boost/beast/http/verb.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace es::cli::app {

namespace {

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

ClientResult<std::string> need_package(const GameView& game) {
    if (!game.package) {
        return fail(ClientErrc::protocol, "ta gra nie ma pakietu do instalacji w tej wersji klienta");
    }
    return *game.package;
}

namespace json = boost::json;

}  // namespace

// Języki gracza z indeksu (pierwszy = główny) z domyślnymi DLC; bez trafień = wybór domyślny.
manifest::Selection chosen_languages(const manifest::EsIndex& index,
                                     const std::vector<std::string>& languages);

manifest::Selection default_selection(const manifest::EsIndex& index,
                                      const std::vector<std::string>& player) {
    std::set<std::string> langs;
    for (const manifest::IndexUnit& u : index.units) {
        langs.insert(u.languages.begin(), u.languages.end());
    }
    manifest::Selection s;
    // Angielski za językami gracza, reszta w kolejności indeksu.
    const auto rank = [&](const std::string& l) {
        return language_rank(player, l).value_or(player.size() + (language_rank({"en"}, l) ? 0 : 1));
    };
    if (!langs.empty()) {
        s.primary_language = *std::ranges::min_element(langs, {}, rank);
    }
    if (!s.primary_language.empty()) {
        s.languages = {s.primary_language};
    }
    for (const DlcView& d : index_dlcs(index)) {
        s.dlcs.push_back(d.product_id);
    }
    return s;
}

std::vector<DlcView> index_dlcs(const manifest::EsIndex& index) {
    const std::string base = manifest::base_product(index);
    if (base.empty()) {
        return {};
    }
    const json::object* names = nullptr;
    if (const auto* n = index.source_fields.if_contains("dlc_names"); n != nullptr && n->is_object()) {
        names = &n->as_object();
    }
    // Rozmiar w domyślnym języku (jak przy instalacji bez wyboru), tylko Windows.
    std::set<std::string> langs;
    for (const manifest::IndexUnit& u : index.units) {
        langs.insert(u.languages.begin(), u.languages.end());
    }
    const auto en =
        std::ranges::find_if(langs, [](const std::string& l) { return l == "en" || l.starts_with("en-"); });
    const std::string lang = en != langs.end() ? *en : langs.empty() ? std::string{} : *langs.begin();
    std::map<std::string, DlcView> by_id;
    for (const manifest::IndexUnit& u : index.units) {
        if (!u.product_id || *u.product_id == base) {
            continue;
        }
        DlcView& d = by_id[*u.product_id];
        if (d.product_id.empty()) {
            d.product_id = *u.product_id;
            const json::value* name = names != nullptr ? names->if_contains(*u.product_id) : nullptr;
            d.title = name != nullptr && name->is_string() ? std::string(name->as_string()) : *u.product_id;
        }
        if ((!u.os || *u.os == "windows") &&
            (u.languages.empty() || std::ranges::find(u.languages, lang) != u.languages.end())) {
            d.size += u.size;
        }
    }
    std::vector<DlcView> out;
    out.reserve(by_id.size());
    for (auto& [id, d] : by_id) {
        out.push_back(std::move(d));
    }
    std::ranges::sort(out, [](const DlcView& a, const DlcView& b) { return a.title < b.title; });
    return out;
}

bool single_language(const manifest::EsIndex& index) {
    const auto* v = index.source_fields.if_contains("single_language");
    return v != nullptr && v->is_bool() && v->get_bool();
}

std::vector<std::string> index_languages(const manifest::EsIndex& index,
                                         const std::vector<std::string>& player) {
    std::set<std::string> langs;
    for (const manifest::IndexUnit& u : index.units) {
        langs.insert(u.languages.begin(), u.languages.end());
    }
    const std::string first = default_selection(index, player).primary_language;
    std::vector<std::string> out;
    if (!first.empty()) {
        out.push_back(first);
    }
    for (const std::string& l : langs) {
        if (l != first) {
            out.push_back(l);
        }
    }
    return out;
}

manifest::Selection chosen_selection(const manifest::EsIndex& index,
                                     const std::vector<std::string>& languages,
                                     const std::optional<std::vector<std::string>>& dlcs) {
    manifest::Selection s = chosen_languages(index, languages);
    if (dlcs) {
        s.dlcs.clear();
        for (const DlcView& d : index_dlcs(index)) {
            if (std::ranges::find(*dlcs, d.product_id) != dlcs->end()) {
                s.dlcs.push_back(d.product_id);
            }
        }
    }
    return s;
}

manifest::Selection chosen_languages(const manifest::EsIndex& index,
                                     const std::vector<std::string>& languages) {
    const std::vector<std::string> known = index_languages(index);
    manifest::Selection s;
    for (const std::string& l : languages) {
        if (std::ranges::find(known, l) != known.end() &&
            std::ranges::find(s.languages, l) == s.languages.end()) {
            s.languages.push_back(l);
        }
    }
    if (s.languages.empty()) {
        return default_selection(index);
    }
    if (single_language(index)) {
        s.languages.resize(1);  // 5c-16: pliki języków się wykluczają
    }
    s.primary_language = s.languages.front();
    s.dlcs = default_selection(index).dlcs;
    return s;
}

std::string plain_description(const api::GameDescription& description) {
    std::string out;
    for (const api::DescriptionBlock& block : description.blocks) {
        if (!out.empty()) {
            out += "\n\n";
        }
        if (block.type == api::DescriptionBlockType::list_item) {
            out += "• ";
        }
        for (const api::DescriptionSpan& span : block.spans) {
            out += span.t;
        }
    }
    return out;
}

ClientResult<GameView> GameActions::view(const std::string& game_id) {
    if (!api::valid_game_key(game_id)) {
        return fail(ClientErrc::protocol, "szczegóły gry: niepoprawny klucz gry");
    }
    // Bez serwera: ostatnie dane tej gry, żeby zainstalowana dała się uruchomić (ADR 0018).
    std::optional<Launcher::RememberedGame> offline;
    const auto remembered = [&](const ClientError& e) {
        offline = e.code == ClientErrc::network ? launcher_->remembered(game_id) : std::nullopt;
        return offline.has_value();
    };
    ClientResult<net::Response> res = fail(ClientErrc::network, "serwer nie odpowiada");
    if (!session_->offline() || !remembered(res.error())) {
        res = session_->send(
            net::Request{boost::beast::http::verb::get, "/api/v1/games/" + game_id, {}, std::nullopt});
    }
    if (!res && !remembered(res.error())) {
        return std::unexpected(std::move(res.error()));
    }
    if (res && res->result_int() != 200) {
        return fail(ClientErrc::protocol,
                    "szczegóły gry: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    auto details = api::parse_game_details(offline ? offline->details : res->body());
    if (!details) {
        return fail(ClientErrc::protocol, "szczegóły gry: odpowiedź spoza kontraktu");
    }
    GameView v;
    v.details = std::move(*details);
    if (offline) {
        v.details.id = game_id;  // dane mogą być z dołączonego wydania (8-11)
    }
    if (v.details.description) {
        v.description = plain_description(*v.details.description);
    }
    if (!kWindows && v.details.source != api::GameSource::emu) {
        v.problem = "Ta gra działa tylko na komputerze z Windows.";
        return v;
    }
    if (v.details.source == api::GameSource::gog && v.details.ext && v.details.ext->gog_product_id) {
        v.package = "gog:" + *v.details.ext->gog_product_id;
    }
    if (v.details.source == api::GameSource::emu) {
        auto rt = offline ? ClientResult<api::RuntimeResolution>(std::unexpected(res.error()))
                          : provisioner_->resolve(game_id);
        if (!rt && !offline) {
            [[maybe_unused]] const bool found = remembered(rt.error());
        }
        if (!rt && offline && offline->runtime) {
            rt = *offline->runtime;
        }
        if (rt) {
            v.package = rt->rom;
            if (auto own = provisioner_->check_origin(rt->rom); own) {
                v.runtime = std::move(*rt);
            } else {
                v.problem = std::move(own.error().message);  // bez zestawu: nie uruchomi się cudza gra
            }
        } else if (rt.error().code != ClientErrc::protocol) {
            return std::unexpected(std::move(rt.error()));
        } else {
            v.problem = std::move(rt.error().message);
            // Emulatory wybranej wersji: ta z MAME ma inne niż gra z FBNeo.
            auto system = v.details.system_id;
            for (const api::RomVariant& r : v.details.variants) {
                if (r.system_id &&
                    (v.details.variant_choice ? r.id == *v.details.variant_choice : r.is_default)) {
                    system = r.system_id;
                }
            }
            if (!offline && system) {
                if (auto list = provisioner_->system_emulators()) {
                    for (auto& entry : list->items) {
                        if (entry.system_id == *system) {
                            v.pending_options = std::move(entry.options);
                            break;
                        }
                    }
                }
            }
            // Zainstalowaną grę da się usunąć także wtedy, gdy serwer nie ma już jej emulatora.
            if (auto b = provisioner_->binding(game_id); b && *b) {
                v.package = (*b)->rom;
            }
        }
    }
    if (!offline) {
        // Nieudany zapis odbiera tylko granie bez serwera; otwarta gra działa.
        [[maybe_unused]] const auto kept = launcher_->remember(game_id, {res->body(), v.runtime});
    }
    // Sam stan ze wpisu w bazie: manifest instalacji dużej gry (MB) czytają dopiero akcje, które go
    // potrzebują.
    if (v.package) {
        if (auto st = installer_->state_of(*v.package); st && *st) {
            v.state = **st == "installed"    ? PackageState::installed
                      : **st == "installing" ? PackageState::installing
                                             : PackageState::none;
        }
        if (v.state == PackageState::installed && v.details.source != api::GameSource::emu) {
            v.unfinished = finalizer_->unfinished(*v.package);
            if (auto tasks = launcher_->tasks(*v.package); tasks && !tasks->empty()) {
                v.launch_tasks = std::move(*tasks);
                const auto saved = launcher_->selected_task(game_id);
                const bool valid = saved && std::ranges::any_of(v.launch_tasks, [&](const LaunchTask& t) {
                                       return Launcher::task_key(t) == *saved;
                                   });
                v.selected_task = valid ? *saved : Launcher::task_key(v.launch_tasks.front());
            }
        }
    }
    if (v.details.source == api::GameSource::emu && v.runtime && v.state == PackageState::none) {
        for (const api::RomVariant& r : v.details.variants) {
            if (r.id == v.runtime->variant_id) {
                const auto size = static_cast<std::uint64_t>(std::max<std::int64_t>(r.size, 0));
                v.cost = {size, with_reserve(size),
                          disk_place(under(installer_->root_dir(),
                                           installer_->base_dir(kRomsDirKey, default_roms_dir())))};
            }
        }
    }
    if (v.details.source == api::GameSource::emu) {
        return v;  // bez pytania o indeks: samo otwarcie gry nie każe serwerowi czytać jej plików
    }
    // Wybór języków tylko przed instalacją; brak indeksu (serwer bez wersji) = bez wyboru, błąd pokaże
    // instalacja. DLC przed instalacją (wszystkie zaznaczone) i po niej (zaznaczone z zapisu).
    if (!offline && v.package &&
        (v.state == PackageState::none ||
         (v.state == PackageState::installed && v.package->starts_with("gog:")))) {
        if (auto index = installer_->index_of(*v.package); index) {
            if (auto langs = index_languages(*index, languages_);
                langs.size() > 1 && v.state == PackageState::none) {
                v.languages = std::move(langs);
                v.single_language = single_language(*index);
                if (const auto* b = index->source_fields.if_contains("build_id");
                    b != nullptr && b->is_string()) {
                    v.server_build = std::string(b->get_string());
                }
            }
            v.dlcs = index_dlcs(*index);
            if (v.state == PackageState::none) {
                v.cost = cost_of(*index, default_selection(*index, languages_), 0);
            }
            if (v.state == PackageState::installed) {
                const auto newer = installer_->check(*v.package);
                v.newer = newer && !newer->changed.empty();
                if (auto saved = installer_->selection(*v.package); saved && *saved) {
                    for (DlcView& d : v.dlcs) {
                        d.selected = std::ranges::find((*saved)->dlcs, d.product_id) != (*saved)->dlcs.end();
                    }
                }
            }
        }
    }
    // Extras: pakiet `gogx:<pid>` istnieje tylko dla extras pobranych przez serwer.
    if (v.package && v.package->starts_with("gog:")) {
        const std::string extras = "gogx:" + v.package->substr(4);
        std::set<std::string> on_disk;  // ścieżki plików extras, które naprawdę są na dysku (złożone)
        if (auto installed = installer_->installed(extras)) {
            const std::filesystem::path dir = installer_->dir_of(installed->first);
            for (const manifest::File& f : installed->second.files) {
                std::error_code ec;
                if (auto k = manifest::fold_path(f.path);
                    k && std::filesystem::exists(dir / common::path_of(f.path), ec)) {
                    on_disk.insert(*k);
                }
            }
            // Wszystkie pliki usunięte ręcznie (5c-17): klient zapomina wpis, extras znów do pobrania.
            if (on_disk.empty() && !installed->second.files.empty()) {
                if (auto r = installer_->uninstall(extras); !r) {
                    return std::unexpected(std::move(r.error()));
                }
            } else {
                v.extras = extras;
                v.extras_installed = true;
                v.extras_dir = dir / "extras";
            }
        }
        if (!v.extras_installed && !offline) {
            if (auto index = installer_->index_of(extras)) {
                v.extras = extras;
                for (const manifest::IndexUnit& u : index->units) {
                    v.extras_bytes += u.size;
                }
            }
        }
        if (v.extras && !offline) {
            if (auto files = installer_->available_files(extras)) {
                for (const manifest::File& f : *files) {
                    const auto k = manifest::fold_path(f.path);
                    v.extras_files.push_back(
                        {f.path, f.size, !v.extras_installed || (k && on_disk.contains(*k))});
                }
            }
        }
    }
    return v;
}

InstallCost GameActions::cost_of(const manifest::EsIndex& index, const manifest::Selection& selection,
                                 std::uint64_t extras_bytes) {
    InstallCost c{extras_bytes, extras_bytes,
                  disk_place(under(installer_->root_dir(), installer_->base_dir(kGamesDirKey, "games")))};
    for (const manifest::IndexUnit& u : manifest::select_units(index, selection)) {
        c.download += u.csize;
        c.disk += u.size;
    }
    c.disk = with_reserve(c.disk);
    return c;
}

ClientResult<InstallCost> GameActions::cost(const std::string& package,
                                            const std::vector<std::string>& languages,
                                            const std::optional<std::vector<std::string>>& dlcs,
                                            std::uint64_t extras_bytes) {
    auto index = installer_->index_of(package);
    if (!index) {
        return std::unexpected(std::move(index.error()));
    }
    return cost_of(
        *index,
        chosen_selection(
            *index, languages.empty() ? default_selection(*index, languages_).languages : languages, dlcs),
        extras_bytes);
}

ClientResult<void> GameActions::install_extras(const GameView& game, const InstallOptions& options,
                                               const std::vector<std::string>& skipped) {
    if (!game.extras || !game.package) {
        return fail(ClientErrc::protocol, "ta gra nie ma extras");
    }
    std::string rel_dir;
    if (auto installed = installer_->installed(*game.package)) {
        rel_dir = installed->first.rel_dir;
    } else {
        auto index = installer_->index_of(*game.extras);
        if (!index) {
            return std::unexpected(std::move(index.error()));
        }
        rel_dir = "extras/" + index->install_dir;
    }
    if (auto installed = installer_->installed(*game.extras)) {
        return installer_->relocate(*game.extras, rel_dir);
    }
    auto index = installer_->index_of(*game.extras);
    if (!index) {
        return std::unexpected(std::move(index.error()));
    }
    manifest::Selection selection = default_selection(*index);
    selection.skipped_files = skipped;
    return installer_->install(*game.extras, rel_dir, selection, options);
}

ClientResult<void> GameActions::choose_extras(const GameView& game, const std::vector<std::string>& skipped,
                                              const InstallOptions& options) {
    if (!game.extras || !game.extras_installed) {
        return fail(ClientErrc::protocol, "materiały dodatkowe nie są pobrane");
    }
    auto index = installer_->index_of(*game.extras);
    if (!index) {
        return std::unexpected(std::move(index.error()));
    }
    manifest::Selection selection = default_selection(*index);
    selection.skipped_files = skipped;
    return installer_->reselect(*game.extras, selection, options);
}

ClientResult<void> GameActions::remove(const GameView& game, bool remove_game,
                                       const std::vector<std::string>& extras_remove,
                                       const InstallOptions& options) {
    GameView after = game;
    if (game.extras && game.extras_installed && !extras_remove.empty()) {
        const std::set<std::string> drop(extras_remove.begin(), extras_remove.end());
        std::vector<std::string> skipped;  // nowy wybór: dotąd pominięte i usuwane
        bool remaining = false;
        for (const ExtrasFile& f : game.extras_files) {
            if (!f.selected || drop.contains(f.path)) {
                skipped.push_back(f.path);
            } else {
                remaining = true;
            }
        }
        auto r = remaining ? choose_extras(game, skipped, options) : remove_extras(game);
        if (!r) {
            return r;
        }
        after.extras_installed = remaining;
    }
    if (remove_game && after.state != PackageState::none) {
        return uninstall(after, true);
    }
    return {};
}

ClientResult<void> GameActions::remove_extras(const GameView& game) {
    if (!game.extras || !game.extras_installed) {
        return fail(ClientErrc::protocol, "materiały dodatkowe nie są pobrane");
    }
    return installer_->uninstall(*game.extras);
}

ClientResult<void> GameActions::place_extras(const GameView& game) {
    if (!game.extras || !game.package) {
        return {};
    }
    auto extras = installer_->installed(*game.extras);
    auto installed = installer_->installed(*game.package);
    if (!extras || !installed) {
        return {};
    }
    return installer_->relocate(*game.extras, installed->first.rel_dir);
}

ClientResult<GogInstallInfo> GameActions::gog_info(const std::string& package_id, const std::string& title) {
    auto installed = installer_->installed(package_id);
    if (!installed) {
        return std::unexpected(std::move(installed.error()));
    }
    GogInstallInfo info;
    info.product_id = package_id.substr(4);
    info.title = title;
    info.app = installer_->dir_of(installed->first);
    if (auto saved = installer_->selection(package_id); saved && *saved) {
        info.language = (*saved)->primary_language;
    }
    if (auto tasks = launcher_->tasks(package_id); tasks && !tasks->empty()) {
        const LaunchTask& t = tasks->front();  // 5c-42: ta sama reguła domyślna co GRAJ (5c-32)
        info.exe = t.path;
        info.arguments = t.arguments;
        info.working_dir = t.working_dir;
    }
    return info;
}

ClientResult<void> GameActions::fetch_requires(const std::vector<std::string>& deps,
                                               const InstallOptions& options) {
    for (const std::string& dep : deps) {
        auto state = installer_->state_of(dep);
        if (!state) {
            return std::unexpected(std::move(state.error()));
        }
        if (*state == std::optional<std::string>("installed")) {
            continue;
        }
        if (auto r = installer_->install(dep, "redist/" + dep.substr(dep.find(':') + 1), {}, options); !r) {
            return r;
        }
    }
    return {};
}

ClientResult<void> GameActions::before_update(const std::string& package_id, const InstallOptions& options) {
    if (!package_id.starts_with("gog:")) {
        return {};
    }
    auto index = installer_->index_of(package_id);
    if (!index) {
        return std::unexpected(std::move(index.error()));
    }
    if (auto r = fetch_requires(index->requires_, options); !r) {
        return r;
    }
    if (auto r = finalizer_->add_requires(package_id, index->requires_); !r) {
        return r;
    }
    auto info = gog_info(package_id, {});
    return info ? finalizer_->before_update(package_id, *info) : std::unexpected(std::move(info.error()));
}

void GameActions::after_update(const std::string& package_id) {
    if (!package_id.starts_with("gog:")) {
        return;
    }
    if (const auto info = gog_info(package_id, {})) {
        // Błąd jest w dzienniku gry, a krok czeka na GRAJ.
        [[maybe_unused]] const auto done = finalizer_->after_update(package_id, *info);
    }
}

ClientResult<void> GameActions::prepare(const std::string& package_id, const std::string& title,
                                        const InstallOptions& options) {
    const auto elevated = elevation_ ? elevation_() : nullptr;  // jedno UAC na wszystko
    auto index = installer_->index_of(package_id);
    if (!index) {
        return std::unexpected(std::move(index.error()));
    }
    if (auto r = run_redists(index->requires_, options); !r) {
        return r;
    }
    if (options.stage) {
        options.stage("Konfiguracja gry");
    }
    auto info = gog_info(package_id, title);
    if (!info) {
        return std::unexpected(std::move(info.error()));
    }
    auto done = finalizer_->finalize(package_id, *info);  // zakończona: tylko czekające kroki
    if (!done) {
        return std::unexpected(std::move(done.error()));
    }
    if (done->hklm_pending && options.notice) {
        options.notice("Nie było zgody w oknie Windows: przygotowanie gry nadal czeka.");
    }
    return {};
}

ClientResult<void> GameActions::run_redists(const std::vector<std::string>& deps,
                                            const InstallOptions& options) {
    for (const std::string& dep : deps) {
        auto dep_installed = installer_->installed(dep);
        if (!dep_installed) {
            return std::unexpected(std::move(dep_installed.error()));
        }
        const std::string id = dep.substr(dep.find(':') + 1);
        if (options.stage) {
            options.stage("Biblioteka " + id);
        }
        auto r = finalizer_->run_redist(dep, installer_->dir_of(dep_installed->first));
        if (!r) {
            return std::unexpected(std::move(r.error()));
        }
        if (r->pending && options.notice) {
            options.notice("Nie było zgody w oknie Windows: biblioteka " + id +
                           " zainstaluje się po wybraniu „Dokończ przygotowanie”.");
        }
        if (!r->failure.empty() && options.notice) {
            options.notice("Biblioteka " + id + " nie zainstalowała się: " + r->failure +
                           ". Gra może nie działać; „Sprawdź i napraw” spróbuje ponownie.");
        }
    }
    return {};
}

ClientResult<void> GameActions::choose_dlcs(const GameView& game, const std::vector<std::string>& dlcs,
                                            const InstallOptions& options) {
    auto pkg = need_package(game);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    if (game.state != PackageState::installed) {
        return fail(ClientErrc::protocol, "DLC: gra nie jest zainstalowana");
    }
    auto index = installer_->index_of(*pkg);
    if (!index) {
        return std::unexpected(std::move(index.error()));
    }
    auto saved = installer_->selection(*pkg);
    if (!saved) {
        return std::unexpected(std::move(saved.error()));
    }
    manifest::Selection selection = saved->value_or(default_selection(*index, languages_));
    selection.dlcs = chosen_selection(*index, {}, dlcs).dlcs;
    if (auto r = installer_->reselect(*pkg, selection, options); !r) {
        return r;
    }
    return finalizer_->unfinished(*pkg) ? prepare(*pkg, game.details.title, options) : ClientResult<void>{};
}

ClientResult<void> GameActions::install(const GameView& game, const InstallOptions& options,
                                        const std::vector<std::string>& languages, bool with_extras,
                                        const std::vector<std::string>& extras_skipped,
                                        const std::optional<std::vector<std::string>>& dlcs,
                                        const std::string& dir) {
    auto pkg = need_package(game);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    if (game.details.source == api::GameSource::emu) {
        if (!game.runtime) {
            return fail(ClientErrc::protocol, game.problem);
        }
        // Konto zapisów zapamiętane teraz: pierwsze uruchomienie może być już bez połączenia.
        if (auto account = launcher_->save_account(); !account) {
            return std::unexpected(std::move(account.error()));
        }
        return provisioner_->install_game(*game.runtime, options);
    }
    const bool gog = pkg->starts_with("gog:");
    const auto elevated = gog && elevation_ ? elevation_() : nullptr;  // jedno UAC na całą instalację
    auto index = installer_->index_of(*pkg);
    if (!index) {
        return std::unexpected(std::move(index.error()));
    }
    std::vector<std::string> langs =
        languages.empty() ? default_selection(*index, languages_).languages : languages;
    std::optional<std::vector<std::string>> parts = dlcs;
    if (game.state == PackageState::installing && languages.empty() &&
        !dlcs) {  // wznowienie: wybór z początku
        auto saved = installer_->selection(*pkg);
        if (!saved) {
            return std::unexpected(std::move(saved.error()));
        }
        if (*saved && (!(*saved)->languages.empty() || langs.empty())) {
            langs = (*saved)->languages;
            parts = (*saved)->dlcs;
        }
    }
    const manifest::Selection selection = chosen_selection(*index, langs, parts);
    std::vector<std::string> deps;
    if (gog) {
        deps = index->requires_;
        if (auto r = fetch_requires(deps, options); !r) {
            return r;
        }
    }
    if (auto r = installer_->install(*pkg, dir, selection, options); !r) {
        return r;
    }
    if (!gog) {
        return {};
    }
    if (auto r = finalizer_->add_requires(*pkg, deps); !r) {
        return r;
    }
    auto info = gog_info(*pkg, game.details.title);
    if (!info) {
        return std::unexpected(std::move(info.error()));
    }
    if (auto r = run_redists(deps, options); !r) {
        return r;
    }
    if (options.stage) {
        options.stage("Konfiguracja gry");
    }
    auto done = finalizer_->finalize(*pkg, *info);
    if (!done) {
        return std::unexpected(std::move(done.error()));
    }
    if (done->hklm_pending && options.notice) {
        options.notice(
            "Gra zainstalowana, ale nie było zgody w oknie Windows. Program zapyta o nią przy następnym "
            "uruchomieniu gry albo po wybraniu „Dokończ przygotowanie”.");
    }
    // Extras pobrane przed grą przechodzą do jej katalogu; nowe pobierane po grze (gra działa bez nich).
    if (auto r = place_extras(game); !r) {
        return r;
    }
    if (with_extras && game.extras && !game.extras_installed) {
        if (options.stage) {
            options.stage("Extras");
        }
        return install_extras(game, options, extras_skipped);
    }
    return {};
}

ClientResult<void> GameActions::repair(const GameView& game, const InstallOptions& options) {
    auto pkg = need_package(game);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    if (!pkg->starts_with("gog:") || game.state != PackageState::installed) {
        return fail(ClientErrc::protocol, "sprawdzić i naprawić można tylko zainstalowaną grę GOG");
    }
    if (auto r = prepare(*pkg, game.details.title, options); !r) {
        return r;
    }
    if (options.stage) {
        options.stage("Sprawdzanie plików");
    }
    auto bad = installer_->verify(*pkg, options);
    if (!bad) {
        return std::unexpected(std::move(bad.error()));
    }
    if (options.notice) {
        options.notice(bad->empty() ? "Gra sprawdzona: pliki w porządku."
                                    : "Uszkodzone pliki gry: " + std::to_string(bad->size()) +
                                          ". Odinstaluj grę i zainstaluj ją ponownie.");
    }
    return {};
}

ClientResult<void> GameActions::update(const GameView& game, const InstallOptions& options) {
    auto pkg = need_package(game);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    if (!pkg->starts_with("gog:") || game.state != PackageState::installed) {
        return fail(ClientErrc::protocol, "zaktualizować można tylko zainstalowaną grę GOG");
    }
    if (auto r = installer_->update(*pkg, options); !r) {
        return r;
    }
    return finalizer_->unfinished(*pkg) ? prepare(*pkg, game.details.title, options) : ClientResult<void>{};
}

ClientResult<void> GameActions::choose_task(const GameView& game, const std::string& key) {
    return launcher_->select_task(game.details.id, key);
}

std::string GameActions::emulator_key(const api::EmulatorChoice& choice) {
    return choice.emulator + "|" + choice.core.value_or("") + "|" +
           std::string(api::to_string(choice.channel));
}

ClientResult<void> GameActions::choose_emulator(const GameView& game, const std::string& key) {
    std::optional<api::EmulatorChoice> choice;
    if (!key.empty()) {
        if (!game.runtime && game.pending_options.empty()) {
            return fail(ClientErrc::protocol, game.problem);
        }
        const auto& options = game.runtime ? game.runtime->options : game.pending_options;
        const auto it = std::ranges::find_if(
            options, [&](const api::EmulatorOption& o) { return emulator_key(o.choice) == key; });
        if (it == options.end()) {
            return fail(ClientErrc::protocol, "tego emulatora nie ma już na liście serwera");
        }
        choice = it->choice;
    }
    return provisioner_->choose_game_emulator(game.details.id, choice);
}

ClientResult<PlayResult> GameActions::play(const GameView& game, const InstallOptions& options,
                                           SaveChoice saves, const std::string& state) {
    auto pkg = need_package(game);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    if (game.details.source == api::GameSource::emu) {
        if (!game.runtime) {
            return fail(ClientErrc::protocol, game.problem);
        }
        if (game.state != PackageState::installed) {
            return fail(ClientErrc::protocol, "gra nie jest zainstalowana");
        }
        if (auto r = provisioner_->install_game(*game.runtime, options); !r) {
            return std::unexpected(std::move(r.error()));
        }
        auto played = launcher_->play_rom(*game.runtime, options.stage, options.notice, saves, state);
        if (played && !played->save_conflict) {
            [[maybe_unused]] const auto uploaded = launcher_->upload_sessions();
        }
        return played;
    }
    // Wpisy HKLM czekające na zgodę UAC: ponowne okno przed startem; odmowa ani błąd nie blokują gry.
    if (pkg->starts_with("gog:")) {
        if (auto st = finalizer_->state(*pkg); st && *st == std::optional<bool>(true)) {
            const auto elevated = elevation_ ? elevation_() : nullptr;  // jedno UAC na ponowienie kroków
            if (const auto info = gog_info(*pkg, game.details.title)) {
                [[maybe_unused]] const auto retried = finalizer_->finalize(*pkg, *info);
            }
        }
    }
    auto tasks = launcher_->tasks(*pkg);
    if (!tasks) {
        return std::unexpected(std::move(tasks.error()));
    }
    if (tasks->empty()) {
        return fail(ClientErrc::protocol, "gra nie ma zadania startowego");
    }
    const LaunchTask* chosen = &tasks->front();
    if (const auto saved = launcher_->selected_task(game.details.id)) {
        const auto it = std::ranges::find_if(
            *tasks, [&](const LaunchTask& t) { return Launcher::task_key(t) == *saved; });
        if (it != tasks->end()) {
            chosen = &*it;
        }
    }
    auto played = launcher_->play(*pkg, game.details.id, *chosen, options.stage, options.notice, saves);
    if (played && !played->save_conflict) {
        // Niewysłane sesje zostają w bazie do następnej próby.
        [[maybe_unused]] const auto uploaded = launcher_->upload_sessions();
    }
    return played;
}

ClientResult<void> GameActions::adopt(const GameView& game, const FoundGame& found,
                                      const InstallOptions& options) {
    std::vector<std::string> languages;
    for (const std::string& have : found.languages) {  // `en` w pliku gry, `en-US` w pakiecie albo odwrotnie
        const auto same = [&](const std::string& l) { return l.substr(0, 2) == have.substr(0, 2); };
        if (const auto it = std::ranges::find_if(game.languages, same);
            it != game.languages.end() && std::ranges::find(languages, *it) == languages.end()) {
            languages.push_back(*it);
        }
    }
    std::vector<std::string> dlcs;
    for (const DlcView& d : game.dlcs) {
        if (std::ranges::find(found.dlcs, d.product_id) != found.dlcs.end()) {
            dlcs.push_back(d.product_id);
        }
    }
    return install(game, options, languages, false, {}, dlcs, found.dir);
}

ClientResult<void> GameActions::uninstall(const GameView& game, bool keep_extras) {
    auto pkg = need_package(game);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    auto installed = installer_->installed(*pkg);
    // Przed pierwszą zmianą: inaczej działająca gra zostałaby odinstalowana w połowie.
    if (installed && infra::running_under(installer_->dir_of(installed->first))) {
        return fail(ClientErrc::disk, std::string(kStillRunning));
    }
    if (game.extras && game.extras_installed) {
        // Katalog docelowy z lokalnego wpisu (`games/<Gra>` → `extras/<Gra>`): bez serwera extras nie giną.
        auto extras = installer_->installed(*game.extras);
        if (!extras) {
            return std::unexpected(std::move(extras.error()));
        }
        const std::string kept =
            "extras/" + common::utf8_of(common::path_of(extras->first.rel_dir).filename());
        auto r = keep_extras ? installer_->relocate(*game.extras, kept) : installer_->uninstall(*game.extras);
        if (!r) {
            return r;
        }
    }
    if (!pkg->starts_with("gog:")) {
        return provisioner_->uninstall_game(game.details.id, *pkg);
    }
    if (!installed) {
        return installer_->uninstall(*pkg);  // przerwana instalacja: bez finalizacji do cofnięcia
    }
    // Zapisy z gry uruchomionej poza programem; te z ostatniej gry są już w paczce gracza.
    if (auto r = launcher_->keep_gog_saves(*pkg); !r) {
        return r;
    }
    const auto elevated = elevation_ ? elevation_() : nullptr;  // jedno UAC na cofnięcie kroków
    auto deps = finalizer_->undo(*pkg, installer_->dir_of(installed->first));
    if (!deps) {
        return std::unexpected(std::move(deps.error()));
    }
    if (auto r = installer_->uninstall(*pkg); !r) {
        return r;
    }
    if (auto r = finalizer_->forget(*pkg); !r) {
        return r;
    }
    for (const std::string& dep : *deps) {
        auto users = finalizer_->users_of(dep, *pkg);
        if (users && *users == 0) {
            [[maybe_unused]] const auto removed =
                installer_->uninstall(dep);  // zostaje do następnej deinstalacji
        }
    }
    return {};
}

}  // namespace es::cli::app
