#include "es/cli/app/launcher.hpp"

#include "es/cli/app/console_files.hpp"
#include "es/cli/app/device_folders.hpp"
#include "es/cli/app/device_launch.hpp"
#include "es/cli/app/emu_launcher.hpp"
#include "es/cli/app/emu_session.hpp"
#include "es/cli/app/gog_finalizer.hpp"
#include "es/cli/app/gog_inno.hpp"
#include "es/cli/app/rom_prepare.hpp"
#include "es/cli/app/runtime_provisioner.hpp"
#include "es/cli/app/save_owner.hpp"
#include "es/cli/app/save_swap.hpp"
#include "es/cli/infra/process.hpp"
#include "es/common/file_ops.hpp"
#include "es/common/path.hpp"

#include <boost/beast/http/verb.hpp>
#include <boost/json.hpp>
#ifdef _WIN32
#include <windows.h>
// Po windows.h: shellapi korzysta z jego typów.
#include <shellapi.h>
#endif

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>

namespace es::cli::app {

namespace {

constexpr std::string_view kOtherSlot = "inne urządzenie zmieniło wybrany slot; otwórz zapisy jeszcze raz";

namespace fs = std::filesystem;
namespace mf = es::manifest;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

constexpr std::string_view kSavesWait =
    kWindows ? "Zapisy gry zostały na tym komputerze; wyślę je po powrocie połączenia."
             : "Zapisy gry zostały na tym urządzeniu; wyślę je po powrocie połączenia.";
constexpr std::string_view kSavesChanged =
    "Zapisy tej gry zmieniło też inne urządzenie; przy następnym uruchomieniu wybierzesz wersję.";

// Kilka `Launcher`ów (wątki klienta) pyta o ten sam folder. Gra trzyma go od startu do wysłania zapisów, więc
// w tym czasie nie wolno go przenieść.
std::mutex account_mu;
int playing = 0;

struct Playing {
    Playing() {
        const auto exchange = SaveSync::exclusive();  // trwająca wymiana kończy się przed grą
        const std::lock_guard lock(account_mu);
        ++playing;
    }
    Playing(const Playing&) = delete;
    Playing& operator=(const Playing&) = delete;
    ~Playing() {
        const std::lock_guard lock(account_mu);
        --playing;
    }
};

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// UTC ms najnowszego pliku; 0 = pusty folder.
std::int64_t newest_file(const fs::path& dir) {
    std::int64_t newest = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code bad;
        if (it->is_regular_file(bad)) {
            newest = std::max(newest, file_time(it->path()));
        }
    }
    return newest;
}

std::string slashes(std::string p) {
    std::ranges::replace(p, '\\', '/');
    while (p.starts_with("./")) {
        p.erase(0, 2);
    }
    return p;
}

std::wstring wide(const std::string& s) {
    return common::path_of(s).wstring();
}

// Ścieżka względna wewnątrz katalogu: bez `..`, `.`, korzenia i nazwy dysku.
bool safe_relative(const std::string& rel) {
    const fs::path p = common::path_of(rel);
    if (p.has_root_name() || p.has_root_directory()) {
        return false;
    }
    return std::ranges::none_of(p, [](const fs::path& seg) { return seg == ".." || seg == "."; });
}

// Każdy segment od `dir` (włącznie) do `target` istnieje i nie jest punktem ponownej analizy (T-71).
bool plain_path(const fs::path& dir, const fs::path& rel) {
    fs::path cur = dir;
    const auto check = [](const fs::path& p) { return common::link_state(p) == false; };
    if (!check(cur)) {
        return false;
    }
    for (const fs::path& seg : rel) {
        cur /= seg;
        if (!check(cur)) {
            return false;
        }
    }
    return true;
}

std::vector<std::wstring> split_args(const std::string& arguments) {
    if (arguments.empty()) {
        return {};
    }
    // Pierwszy token to nazwa programu (inne reguły cytowania), więc stała atrapa przed argumentami.
    const std::wstring line = L"x " + wide(arguments);
    std::vector<std::wstring> out;
#ifdef _WIN32
    int n = 0;
    LPWSTR* argv = CommandLineToArgvW(line.c_str(), &n);
    if (argv != nullptr) {
        out.assign(argv + 1, argv + n);
        LocalFree(static_cast<HLOCAL>(argv));
    }
#endif  // gdzie indziej gier dla Windows się nie uruchamia
    return out;
}

std::string text(const boost::json::object& o, const char* key) {
    const auto* v = o.if_contains(key);
    return v != nullptr && v->is_string() ? std::string(v->as_string()) : std::string();
}

bool flag(const boost::json::object& o, const char* key) {
    const auto* v = o.if_contains(key);
    return v != nullptr && v->is_bool() && v->as_bool();
}

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Kickstarty dla WHDLoad (Amiga): rdzeń PUAE szuka ich w folderze zapisów i sam kopiuje tylko część. Brak
// pliku nie blokuje gry — większość ich nie potrzebuje.
void install_kickstarts(const fs::path& bios_dir, const fs::path& save_dir) {
    const fs::path target = save_dir / "WHDLoad" / "Devs" / "Kickstarts";
    std::error_code ec;
    fs::create_directories(target, ec);
    for (const char* name : {"kick33180.A500", "kick34005.A500", "kick37175.A500", "kick40063.A600",
                             "kick40068.A1200", "kick40068.A4000"}) {
        share_file(bios_dir / name, target / name);
    }
}

}  // namespace

std::vector<LaunchTask> play_tasks_of(std::string_view info) {
    struct Candidate {
        LaunchTask task;
        std::string category;
        bool hidden = false;
    };
    boost::system::error_code ec;
    const auto v = boost::json::parse(info, ec);
    const auto* list = !ec && v.is_object() ? v.as_object().if_contains("playTasks") : nullptr;
    if (list == nullptr || !list->is_array()) {
        return {};
    }
    std::vector<Candidate> all;
    for (const auto& t : list->as_array()) {
        if (!t.is_object()) {
            continue;
        }
        const auto& o = t.as_object();
        const std::string path = slashes(text(o, "path"));
        const std::string low = lower(path);
        if (text(o, "type") != "FileTask" || !(low.ends_with(".exe") || low.ends_with(".bat") ||
                                               low.ends_with(".cmd") || low.ends_with(".lnk"))) {
            continue;
        }
        all.push_back({LaunchTask{text(o, "name"), path, text(o, "arguments"), slashes(text(o, "workingDir")),
                                  flag(o, "isPrimary")},
                       lower(text(o, "category")), flag(o, "isHidden")});
    }
    std::vector<const Candidate*> shown;
    for (const Candidate& c : all) {
        if (!c.hidden) {
            shown.push_back(&c);
        }
    }
    if (shown.empty()) {  // same ukryte zadania: bierzemy je, jak GOG Galaxy
        for (const Candidate& c : all) {
            shown.push_back(&c);
        }
    }
    std::vector<const Candidate*> game;
    for (const Candidate* c : shown) {
        if (c->category == "game") {
            game.push_back(c);
        }
    }
    // Widoczny tylko launcher (REDprelauncher Wiedźmina 3): ukryte zadanie gry, ale tylko gdy jest jedno.
    // Kilka wariantów (Prophecy i Secret Ops, Leon i Claire) wybiera launcher.
    if (game.empty() &&
        std::ranges::any_of(shown, [](const Candidate* c) { return c->category == "launcher"; })) {
        std::vector<const Candidate*> hidden;
        for (const Candidate& c : all) {
            const bool same = !hidden.empty() && lower(hidden.front()->task.path) == lower(c.task.path) &&
                              hidden.front()->task.arguments == c.task.arguments;
            if (c.hidden && c.category == "game" && !same) {
                hidden.push_back(&c);
            }
        }
        if (hidden.size() == 1) {
            game = hidden;
        }
    }
    const auto primary_or_first = [](const std::vector<const Candidate*>& from) -> const Candidate* {
        const auto it = std::ranges::find_if(from, [](const Candidate* c) { return c->task.primary; });
        return it != from.end() ? *it : (from.empty() ? nullptr : from.front());
    };
    const Candidate* best = primary_or_first(game);
    if (best == nullptr) {
        best = primary_or_first(shown);
    }
    if (best == nullptr) {
        return {};
    }
    std::vector<LaunchTask> out{best->task};
    for (const Candidate* c : shown) {
        if (c != best) {
            out.push_back(c->task);
        }
    }
    return out;
}

bool args_in_root(const std::string& arguments, const fs::path& dir, const fs::path& exe_dir) {
    std::error_code ec;
    return std::ranges::any_of(split_args(arguments), [&](const std::wstring& a) {
        const std::string n = common::utf8_of(fs::path(a));
        if (n.find('.') == std::string::npos || n.starts_with("-") || !safe_relative(n)) {
            return false;
        }
        const fs::path rel = common::path_of(n);
        return fs::is_regular_file(dir / rel, ec) && !fs::is_regular_file(exe_dir / rel, ec);
    });
}

std::optional<LaunchTask> lnk_task(const LaunchTask& task, const std::vector<InnoReg>& entries,
                                   const std::string& pid) {
    const std::string games = lower("gog.com\\games\\" + pid);
    std::string exe;
    std::string param;
    std::string wd;
    for (const InnoReg& e : entries) {
        std::string key = lower(e.subkey);
        while (key.ends_with("\\")) {
            key.pop_back();
        }
        if (!key.ends_with(games) || (!e.check.empty() && lower(e.check) != "is64bit")) {
            continue;
        }
        const std::string name = lower(e.name);
        if (name == "exe") {
            exe = e.data;
        } else if (name == "launchparam") {
            param = e.data;
        } else if (name == "workingdir") {
            wd = e.data;
        }
    }
    constexpr std::string_view kApp = "{app}\\";
    if (!lower(exe).starts_with(kApp)) {
        return std::nullopt;
    }
    LaunchTask t = task;
    t.path = slashes(exe.substr(kApp.size()));
    const auto b = param.find_first_not_of(' ');
    if (b != std::string::npos) {
        t.arguments = param.substr(b, param.find_last_not_of(' ') - b + 1);
    }
    std::string w = lower(wd).starts_with("{app}") ? wd.substr(5) : std::string();
    while (!w.empty() && (w.front() == '\\' || w.back() == '\\')) {
        w.erase(w.front() == '\\' ? 0 : w.size() - 1, 1);
    }
    t.working_dir = slashes(w);
    return t;
}

std::string Launcher::task_key(const LaunchTask& task) {
    return task.arguments.empty() ? task.path : task.path + "|" + task.arguments;
}

std::optional<std::string> Launcher::selected_task(const std::string& game_id) {
    auto s = db_->prepare("SELECT value FROM settings WHERE key = ?1");
    if (!s || !s->bind_text(1, "launch_task:" + game_id)) {
        return std::nullopt;
    }
    auto row = s->step();
    if (!row || !*row) {
        return std::nullopt;
    }
    return s->column_text(0);
}

ClientResult<void> Launcher::select_task(const std::string& game_id, const std::string& key) {
    auto s = db_->prepare("INSERT OR REPLACE INTO settings(key, value) VALUES (?1, ?2)");
    if (!s || !s->bind_text(1, "launch_task:" + game_id) || !s->bind_text(2, key) || !s->step()) {
        return fail(ClientErrc::storage, "baza klienta: zapis wariantu uruchomienia");
    }
    return {};
}

ClientResult<std::vector<LaunchTask>> Launcher::tasks(const std::string& package_id) {
    auto pkg = installer_->installed(package_id);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    const fs::path dir = installer_->dir_of(pkg->first);
    std::vector<LaunchTask> out;
    for (const mf::File& f : pkg->second.files) {
        // Tylko pliki z manifestu w katalogu głównym pakietu.
        if (f.path.find('/') != std::string::npos || !f.path.starts_with("goggame-") ||
            !f.path.ends_with(".info")) {
            continue;
        }
        std::ifstream in(dir / common::path_of(f.path), std::ios::binary | std::ios::ate);
        const auto size = in ? in.tellg() : std::streampos(-1);
        if (size < 0 || static_cast<std::size_t>(size) > kMaxScriptBytes) {
            continue;
        }
        std::string body(static_cast<std::size_t>(size), '\0');
        in.seekg(0);
        if (!in.read(body.data(), size)) {
            continue;
        }
        const std::string pid = f.path.substr(8, f.path.size() - 8 - 5);
        for (LaunchTask& t : play_tasks_of(body)) {
            if (!lower(t.path).ends_with(".lnk")) {
                out.push_back(std::move(t));
                continue;
            }
            // Skrót instalatora Galaxy: cel z jego nagłówka Inno (pliki z manifestu w katalogu głównym).
            std::vector<std::string> helpers;
            for (const mf::File& g : pkg->second.files) {
                const std::string n = lower(g.path);
                if (n.find('/') == std::string::npos && n.starts_with("galaxy_") && n.ends_with(".exe")) {
                    helpers.push_back(g.path);
                }
            }
            std::ranges::sort(helpers);
            for (const std::string& h : helpers) {
                const auto header = inno_header(dir / common::path_of(h));
                auto resolved = header ? lnk_task(t, inno_registry(*header), pid) : std::nullopt;
                if (resolved) {
                    out.push_back(std::move(*resolved));
                    break;
                }
            }
        }
    }
    return out;
}

ClientResult<std::unique_ptr<Launcher::GogGame>> Launcher::gog_game(const std::string& package_id) {
    auto pkg = installer_->installed(package_id);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    auto out = std::make_unique<GogGame>();
    out->files = std::move(pkg->second);
    GogSaves& s = out->saves;
    s.root = installer_->root_dir();
    s.product = package_id.substr(4);
    s.game = installer_->dir_of(pkg->first);
    s.files = &out->files;
    std::string title;  // rozstrzyga między wpisami spisu
    if (auto q = db_->prepare("SELECT title FROM library WHERE game_id = ?1");
        q && q->bind_text(1, package_id)) {
        if (const auto row = q->step(); row && *row) {
            title = q->column_text(0);
        }
    }
    const std::string own = installer_->base_dir(std::string(kGogSavesKey) + s.product, "");
    auto rules = gog_save_rules(gog_catalog_ ? gog_catalog_() : std::string(), s.product, title,
                                system_folders(s.game), common::path_of(own));
    s.sets = std::move(rules.sets);
    out->registry = rules.registry;
    return out;
}

std::optional<Launcher::GogSavesPlace> Launcher::gog_saves_place(const std::string& package_id) {
    if (!package_id.starts_with("gog:")) {
        return std::nullopt;
    }
    const bool own = !installer_->base_dir(std::string(kGogSavesKey) + package_id.substr(4), "").empty();
    const auto game = gog_game(package_id);
    if (!game) {
        return own ? std::optional(GogSavesPlace{.own = true}) : std::nullopt;
    }
    return GogSavesPlace{!(*game)->saves.sets.empty(), (*game)->registry, own};
}

ClientResult<void> Launcher::keep_gog_saves(const std::string& package_id) {
    const auto account = save_account();
    if (!account || account->empty()) {
        return account ? ClientResult<void>{} : std::unexpected(account.error());
    }
    const auto game = gog_game(package_id);
    if (!game) {
        return std::unexpected(game.error());
    }
    if ((*game)->saves.sets.empty()) {
        return {};
    }
    if (collect_gog_saves((*game)->saves, *account)) {
        return {};
    }
    const auto kept = set_aside_gog_saves((*game)->saves);
    return kept ? ClientResult<void>{} : fail(ClientErrc::disk, "kopia zapisów gry: " + kept.error());
}

ClientResult<PlayResult> Launcher::play(const std::string& package_id, const std::string& game_id,
                                        const LaunchTask& task,
                                        const std::function<void(const std::string&)>& stage,
                                        const std::function<void(const std::string&)>& notice,
                                        SaveChoice choice) {
    auto pkg = installer_->installed(package_id);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    const fs::path dir = installer_->dir_of(pkg->first);
    const std::string rel = slashes(task.path);
    const auto key = mf::fold_path(rel);
    const auto in_manifest = std::ranges::find_if(pkg->second.files, [&](const mf::File& f) {
        const auto k = mf::fold_path(f.path);
        return key && k && *k == *key;
    });
    if (!key || in_manifest == pkg->second.files.end()) {
        return fail(ClientErrc::protocol, "plik startowy spoza manifestu pakietu");
    }
    const fs::path exe_rel = common::path_of(in_manifest->path);
    std::wstring ext = exe_rel.extension().wstring();
    std::ranges::transform(ext, ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    if (ext != L".exe" && ext != L".bat" && ext != L".cmd") {
        return fail(ClientErrc::protocol, "plik startowy musi mieć rozszerzenie .exe, .bat albo .cmd");
    }
    if (!plain_path(dir, exe_rel)) {
        return fail(ClientErrc::protocol, "ścieżka pliku startowego zawiera dowiązanie albo nie istnieje");
    }
    fs::path cwd = (dir / exe_rel).parent_path();
    if (!task.working_dir.empty()) {
        if (!safe_relative(task.working_dir) || !plain_path(dir, common::path_of(task.working_dir))) {
            return fail(ClientErrc::protocol, "katalog roboczy poza katalogiem gry");
        }
        cwd = dir / common::path_of(task.working_dir);
    } else if (args_in_root(task.arguments, dir, cwd)) {
        cwd = dir;
    }

    const auto start = [&] {
        return run(game_id, (dir / exe_rel).lexically_normal(), split_args(task.arguments), cwd);
    };
    if (!package_id.starts_with("gog:") || !gog_catalog_) {
        return start();
    }
    const auto told = [&](const std::string& text) {
        if (notice) {
            notice(text);
        }
    };
    const auto shown = [&](const std::string& text) {
        if (stage) {
            stage(text);
        }
    };
    const auto game = gog_game(package_id);
    if (!game) {
        return std::unexpected(game.error());
    }
    // Najpierw ewentualne przeniesienie zapisów, potem jego blokada, a dopiero wtedy folder do gry.
    [[maybe_unused]] const auto moved = save_account();
    const Playing lasts;
    auto account = save_account();
    if (!account) {
        return std::unexpected(std::move(account.error()));
    }
    const GogSaves& files = (*game)->saves;
    if (files.sets.empty() || account->empty()) {
        shown("Gra uruchomiona");
        told(account->empty() ? "Zapisy gry zostają na tym komputerze: program nie był jeszcze połączony."
             : (*game)->registry
                 ? "Zapisy tej gry są w rejestrze Windows i zostają tylko na tym komputerze."
                 : "Program nie zna miejsca zapisów tej gry, więc zostają tylko na tym komputerze.");
        return start();
    }
    if (infra::running_under(dir)) {
        return fail(ClientErrc::protocol, "ta gra już działa; zamknij ją, zanim uruchomisz ją ponownie");
    }
    const SaveGame mine{std::move(*account), "gog", "_", files.product};
    shown("Sprawdzanie zapisów gry");
    const auto taken = collect_gog_saves(files, mine.account);
    if (!taken) {
        // Bez pewnej kopii nie wolno podmienić plików gry. Na cudzych gracz nie zagra, bo jego postęp
        // trafiłby do paczki tamtego.
        if (const auto owner = gog_saves_owner(files); owner && *owner != mine.account) {
            return fail(ClientErrc::disk,
                        "przy grze leżą zapisy innego gracza i nie mogę ich zabrać (" + taken.error() + ")");
        }
        shown("Gra uruchomiona");
        told("Zapisy tej gry zostają tylko na tym komputerze i są wspólne dla graczy: " + taken.error() +
             ".");
        return start();
    }
    const fs::path& root = files.root;
    if (auto synced = saves_.sync(root, mine, choice, stage); !synced) {
        if (synced.error().code == ClientErrc::disk) {
            return std::unexpected(std::move(synced.error()));
        }
        if (synced.error().code != ClientErrc::network) {
            told("Gra używa zapisów z tego komputera: " + synced.error().message + ".");
        }
    } else if (*synced) {
        PlayResult waiting;
        waiting.save_conflict = std::move(*synced);
        return waiting;
    }
    if (auto r = place_gog_saves(files, mine.account); !r) {
        return fail(ClientErrc::disk, "nie mogę wstawić zapisów gry (" + r.error() + "); spróbuj ponownie");
    }
    shown("Gra uruchomiona");
    auto played = start();
    if (!played) {
        return played;
    }
    shown("Wysyłanie zapisów gry");
    if (auto r = collect_gog_saves(files, mine.account); !r) {
        told("Zapisy gry zostały u gry, zabiorę je przy następnym uruchomieniu: " + r.error() + ".");
        return played;
    }
    if (const auto sent = saves_.sync(root, mine, SaveChoice::ask, stage); !sent) {
        told(sent.error().code == ClientErrc::network
                 ? std::string(kSavesWait)
                 : "Zapisy gry zostały tylko na tym komputerze: " + sent.error().message + ".");
    } else if (*sent) {
        told(std::string(kSavesChanged));
    }
    return played;
}

ClientResult<PlayResult> Launcher::run(const std::string& game_id, const fs::path& exe,
                                       const std::vector<std::wstring>& args, const fs::path& cwd,
                                       GameShortcuts* shortcuts, const infra::EnvVars& env) {
    if (stopping_ && stopping_()) {
        return fail(ClientErrc::paused, "program się zamyka");
    }
    const std::int64_t started = now_ms();
    auto game = infra::GameProcess::start(exe, args, cwd, env);
    if (!game) {
        return fail(ClientErrc::disk, game.error());
    }
    for (;;) {
        auto done = game->wait(shortcuts != nullptr ? std::chrono::milliseconds(16) : std::chrono::hours(1));
        if (!done) {
            return fail(ClientErrc::disk, "śledzenie gry: " + done.error());
        }
        if (*done) {
            break;
        }
        if (shortcuts != nullptr) {
            shortcuts->tick(*game);
        }
    }
    if (shortcuts != nullptr) {
        shortcuts->finish();
    }
    const std::int64_t ended = now_ms();
    if (game_id.empty()) {  // sam emulator: to nie jest czas gry
        return PlayResult{0, started, ended};
    }
    auto id = log_.add(game_id, started, ended);
    if (!id) {
        return fail(ClientErrc::storage, "zapis sesji gry: " + id.error().message);
    }
    return PlayResult{*id, started, ended};
}

ClientResult<void> Launcher::remember(const std::string& game_id, const RememberedGame& game) {
    boost::json::object o{{"details", game.details}, {"server", session_->identity().server_id}};
    if (game.runtime) {
        o["runtime"] = api::to_json(*game.runtime);
    }
    auto s = db_->prepare("INSERT OR REPLACE INTO settings(key, value) VALUES (?1, ?2)");
    if (!s || !s->bind_text(1, "offline_game:" + game_id) || !s->bind_text(2, boost::json::serialize(o)) ||
        !s->step()) {
        return fail(ClientErrc::storage, "baza klienta: dane gry");
    }
    return {};
}

std::optional<Launcher::RememberedGame> Launcher::remembered(const std::string& game_id) {
    // Gra z dołączonym wydaniem (8-11): dane zapamiętane, gdy wydanie stało na liście samo. Zainstalowane
    // pierwsze.
    auto s = db_->prepare(
        "WITH g(id) AS (SELECT ?1 UNION SELECT game_id FROM releases WHERE main_id = ?1) "
        "SELECT s.value, g.id FROM g JOIN settings s ON s.key = 'offline_game:' || g.id "
        "ORDER BY EXISTS (SELECT 1 FROM local_bindings b JOIN packages_installed p ON p.package_id = "
        "b.rom_pkg AND p.state = 'installed' WHERE b.game_id = g.id) DESC, g.id = ?1 DESC LIMIT 1");
    if (!s || !s->bind_text(1, game_id)) {
        return std::nullopt;
    }
    const auto row = s->step();
    if (!row || !*row) {
        return std::nullopt;
    }
    boost::system::error_code ec;
    const auto v = boost::json::parse(s->column_text(0), ec);
    if (ec || !v.is_object()) {
        return std::nullopt;
    }
    const auto server = text(v.as_object(), "server");
    // Gra GOG ma ten sam numer na każdym serwerze.
    if (!server.empty() && server != session_->identity().server_id && !game_id.starts_with("gog:")) {
        return std::nullopt;
    }
    RememberedGame out{text(v.as_object(), "details"), std::nullopt};
    if (auto rt = api::parse_runtime_resolution(text(v.as_object(), "runtime"));
        rt && rt->game_id == s->column_text(1)) {
        // Starsze wpisy offline nie miały pola server. Sprawdź również pochodzenie samej instalacji.
        auto origin = db_->prepare("SELECT 1 FROM rom_origins WHERE rom_pkg=?1 AND server_id<>?2");
        if (!origin || !origin->bind_text(1, rt->rom) ||
            !origin->bind_text(2, session_->identity().server_id) || origin->step().value_or(true)) {
            return std::nullopt;
        }
        rt->game_id = game_id;
        out.runtime = std::move(*rt);
    }
    return out;
}

fs::path Launcher::saves_root() const {
    return kWindows ? installer_->root_dir() : common::path_of(default_roms_dir()).parent_path();
}

ClientResult<std::string> Launcher::save_account(const std::function<void(const std::string&)>& stage) {
    const std::lock_guard lock(account_mu);
    const SaveOwner owner{session_->identity().server_id, session_->user_id(), session_->login()};
    if (owner.login.empty() || owner.user_id == 0 || !account_problem_.empty()) {
        return known_save_folder(*db_, saves_root());
    }
    const fs::path& root = installer_->root_dir();
    // Dziennik podmienionych zapisów (6c-4) wskazuje stary folder, więc najpierw one.
    const bool idle = playing == 0 && !infra::running_under(root / "emulators") && leave_saves(root);
    auto folder = own_save_folder(*db_, saves_root(), owner, idle, stage);
    if (!folder && folder.error().code == ClientErrc::disk) {
        account_problem_ = folder.error().message;  // do końca działania programu zostaje stary folder
        return known_save_folder(*db_, saves_root());
    }
    return folder;
}

void Launcher::recover() {
    if (infra::running_under(installer_->root_dir() / "emulators")) {
        return;  // emulator przeżył klienta: przy wyjściu nadpisałby przywrócone ustawienia
    }
    [[maybe_unused]] const auto restored = end_emu_session(installer_->root_dir());
    discard_retroarch_session(installer_->root_dir() / "data" / "tmp" / "gra");
}

namespace {

std::vector<std::string> names(const mf::EsManifest& m) {
    std::vector<std::string> out;
    out.reserve(m.files.size());
    for (const mf::File& f : m.files) {
        out.push_back(slashes(f.path));
    }
    return out;
}

// Plik spoza manifestu albo za dowiązaniem nie jest uruchamiany (T-71).
std::optional<fs::path> checked(const fs::path& dir, const std::vector<std::string>& files,
                                const std::string& rel) {
    if (std::ranges::find(files, rel) == files.end() || !plain_path(dir, common::path_of(rel))) {
        return std::nullopt;
    }
    return (dir / common::path_of(rel)).lexically_normal();
}

}  // namespace

ClientResult<Launcher::EmulatorProgram> Launcher::emulator_program(const std::string& package_id,
                                                                   const std::string& family) {
    // Emulator, który przeżył klienta, używa ustawień, zapisów i rozpakowanej gry; są podmieniane przed grą.
    if (infra::running_under(installer_->root_dir() / "emulators")) {
        return fail(ClientErrc::protocol,
                    "emulator z poprzedniej gry jeszcze działa; zamknij go i spróbuj ponownie");
    }
    auto emulator = installer_->installed(package_id);
    if (!emulator) {
        return std::unexpected(std::move(emulator.error()));
    }
    const auto files = names(emulator->second);
    const fs::path dir = installer_->dir_of(emulator->first);
    const auto exe = pick_emulator_exe(files, family);
    auto path = exe ? checked(dir, files, *exe) : std::nullopt;
    if (!path) {
        return fail(ClientErrc::protocol, "w pakiecie emulatora nie ma programu: " + family);
    }
    return EmulatorProgram{dir, std::move(*path)};
}

fs::path Launcher::extractor() const {
#ifdef _WIN32
    std::wstring self(32768, L'\0');
    self.resize(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
    return fs::path(self).parent_path() / "es-extract.exe";
#else
    return {};
#endif
}

EmuProfile Launcher::profile_of(const std::string& family, const fs::path& emulator_dir) const {
    return {family, emulator_dir,
            installer_->root_dir() / "data" / "ustawienia-emulatorow" /
                common::path_of(family + "-" + common::utf8_of(emulator_dir.filename()))};
}

ClientResult<void> Launcher::open_emulator(const std::string& package_id,
                                           const std::function<void(const std::string&)>& stage,
                                           const std::function<void(const std::string&)>& notice) {
    // `emu:<emulator>:<kanał>`
    const std::string family = emu_family(package_id.substr(4, package_id.rfind(':') - 4));
    auto emulator = emulator_program(package_id, family);
    if (!emulator) {
        return std::unexpected(std::move(emulator.error()));
    }
    // Najpierw ewentualne przeniesienie zapisów, potem jego blokada, a dopiero wtedy folder do gry.
    [[maybe_unused]] const auto moved = save_account();
    const Playing lasts;
    const auto login = save_account();
    if (!login) {
        return std::unexpected(login.error());
    }
    if (login->empty()) {
        return fail(ClientErrc::protocol,
                    "połącz się raz z serwerem, żeby ustawienia trafiły na właściwe konto");
    }
    const std::string& account = *login;
    const fs::path root = installer_->root_dir();
    const fs::path work = root / "data" / "tmp" / "gra";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work, ec);
    if (ec) {
        return fail(ClientErrc::disk, "katalog roboczy emulatora: " + ec.message());
    }
    EmuLaunchRequest req;
    req.menu = true;
    req.emulator_exe = emulator->exe;
    // Bez gry nie ma zapisów gracza: gra wczytana w samym emulatorze zapisuje się w jego folderze.
    req.save_dir = emulator->dir / "saves";
    req.state_dir = emulator->dir / "states";
    req.bios_dir = root / "bios" / console_files_dir(family);
    req.console_disk = SaveSync::dir_of(root, {account, family, "_", "dysk konsoli"}) / "xbox_hdd.qcow2";
    req.config_dir = work;
    if (auto r = leave_saves(root); !r) {
        return fail(ClientErrc::disk, "nie mogę zabrać zapisów poprzedniej gry: " + r.error());
    }
    if (auto r = end_emu_session(root); !r) {
        return fail(ClientErrc::disk, r.error());
    }
    const EmuProfile profile = profile_of(family, emulator->dir);
    if (auto r = load_settings(profile, account); !r) {
        return r;
    }
    const auto clean = [&root](const fs::path* dir) {
        [[maybe_unused]] const auto restored = end_emu_session(root);
        discard_retroarch_session(*dir);
    };
    const std::unique_ptr<const fs::path, decltype(clean)> cleanup(&work, clean);
    if (auto r = prepare_console({family, req.emulator_exe, req.bios_dir, req.console_disk, extractor()},
                                 run_hidden, stage);
        !r) {
        return r;
    }
    for (const fs::path& dir : {req.save_dir, req.state_dir}) {
        fs::create_directories(dir, ec);
    }
    const auto spec = prepare_emu_launch(req);
    if (!spec) {
        return fail(ClientErrc::disk, "ustawienia emulatora: " + spec.error());
    }
    if (!spec->session.empty()) {
        if (auto r = begin_emu_session(root, spec->session); !r) {
            return fail(ClientErrc::disk, r.error());
        }
    }
    std::vector<std::wstring> args;
    for (const std::string& a : spec->args) {
        args.push_back(wide(a));
    }
    if (stage) {
        stage("Emulator otwarty");
    }
    EmuKeys keys = emu_keys(spec->family, spec->working_dir);
    keys.save = keys.load = {};
    keys.states.clear();
    GameShortcuts shortcuts(std::move(keys), menu_);
    if (auto r = run({}, spec->executable, args, spec->working_dir, &shortcuts, spec->env); !r) {
        return std::unexpected(std::move(r.error()));
    }
    if (family == "retroarch") {
        if (auto r = end_retroarch_session(spec->working_dir, work, spec->append_cfg); !r) {
            return fail(ClientErrc::disk, r.error());
        }
    }
    if (auto r = end_emu_session(root); !r) {
        return fail(ClientErrc::disk, r.error());
    }
    if (auto r = keep_settings(profile, account); !r && notice) {
        notice("Ustawienia emulatora zostały na tym komputerze: " + r.error().message + ".");
    }
    return {};
}

bool Launcher::saves_idle() const {
    // Pytający trzyma `SaveSync::exclusive`, więc gra nie ruszy przed końcem jego pracy.
    const std::lock_guard lock(account_mu);
    const fs::path& root = installer_->root_dir();
    return playing == 0 && !infra::running_under(root / "emulators") && leave_saves(root) &&
           (kWindows || leave_armsx2_saves(saves_root()));
}

ClientResult<std::string> Launcher::held_game() {
    if (kWindows) {
        return std::string();
    }
    const auto last = db_->query_text("SELECT value FROM settings WHERE key = 'device_game'");
    if (!last) {
        return fail(ClientErrc::storage, "baza klienta: ostatnia gra");
    }
    return last->value_or("");
}

ClientResult<int> Launcher::pull_saves(const std::function<bool()>& stop) {
    const auto account = save_account();
    if (!account || account->empty()) {
        return account ? ClientResult<int>(0) : std::unexpected(account.error());
    }
    const auto held = held_game();
    if (!held) {
        return std::unexpected(held.error());
    }
    return saves_.pull(saves_root(), *account, [&] { return !stop() && saves_idle(); }, *held);
}

ClientResult<void> Launcher::adopt_device_saves(const api::RuntimeResolution& runtime, SaveGame game) {
    const auto lock = SaveSync::exclusive();
    game.slot = 1;  // RetroArch nie zna miejsc na zapisy
    const fs::path to = SaveSync::dir_of(saves_root(), game);
    std::error_code ec;
    const auto device = device_game(runtime);
    if (!device || device->family != "retroarch" || fs::exists(to, ec) || ec) {
        return {};
    }
    // Zapisy w RetroArchu należą do właściciela urządzenia; następny gracz zaczyna od swoich.
    const auto first = db_->query_text("SELECT saves FROM accounts ORDER BY id LIMIT 1");
    if (!first || !*first || **first != game.account) {
        return {};
    }
    const std::string own = installer_->base_dir(kRetroArchDirKey, "");
    if (own.empty()) {
        return {};
    }
    // Do folderu obok i jedna zmiana nazwy: przerwane przejęcie zaczyna się od nowa.
    fs::path part = to;
    part += ".przejmowane";
    fs::remove_all(part, ec);
    const fs::path entry = common::path_of(runtime.launch_profile.entry);
    const std::string stem = common::utf8_of(entry.stem());
    // RetroArch nazywa zapisy od pliku, który dostał: przy kilku płytach to lista programu.
    const bool listed =
        runtime.launch_profile.disc_count > 1 && lower(common::utf8_of(entry.extension())) != ".m3u";
    const std::string as =
        listed ? common::utf8_of(fs::path(playlist_name(runtime.game_id, runtime.variant_id)).stem()) : stem;
    auto copied = copy_own_saves(common::path_of(own), device->core, runtime.system_id, stem, part, as);
    if (!copied) {
        fs::remove_all(part, ec);
        return std::unexpected(std::move(copied.error()));
    }
    if (*copied > 0) {
        fs::rename(part, to, ec);
        if (ec) {
            return fail(ClientErrc::disk, "przejęcie zapisów z RetroArch: " + ec.message());
        }
    }
    return {};
}

ClientResult<PlayResult> Launcher::play_on_device(const api::RuntimeResolution& runtime,
                                                  const std::function<void(const std::string&)>& stage,
                                                  const std::function<void(const std::string&)>& notice,
                                                  SaveChoice choice, const std::string& state) {
    auto rom = installer_->installed(runtime.rom);
    if (!rom) {
        return std::unexpected(std::move(rom.error()));
    }
    const auto files = names(rom->second);
    const fs::path dir = installer_->dir_of(rom->first);
    const auto entry = checked(dir, files, runtime.launch_profile.entry);
    if (!entry) {
        return fail(ClientErrc::protocol, "nie ma pliku gry: " + runtime.launch_profile.entry);
    }
    auto game = device_game(runtime);
    if (!game) {
        return std::unexpected(std::move(game.error()));
    }
    game->rom = *entry;
    const bool retroarch = game->family == "retroarch";
    const std::string kind = lower(common::utf8_of(entry->extension()));
    if (runtime.system_id == "snesmsu1" || (!retroarch && (kind == ".zip" || kind == ".7z"))) {
        return fail(ClientErrc::protocol,
                    "tej gry nie da się jeszcze uruchomić na tym urządzeniu, bo jest w archiwum");
    }
    const auto& system = device_emulators();
    const std::string found = system.find ? system.find(game->family) : std::string();
    if (found.empty()) {
        return fail(ClientErrc::protocol, std::string("zainstaluj ") + (retroarch ? "RetroArch" : "ArmSX2") +
                                              " i spróbuj ponownie");
    }
    const auto told = [&](const std::string& text) {
        if (notice) {
            notice(text);
        }
    };
    std::string original;  // plik ustawień samego RetroArcha
    std::map<std::string, std::string> settings;
    std::optional<SaveGame> played_saves;
    fs::path states;
    fs::path ps2_dir;
    std::map<std::string, std::int64_t> before_armsx2_states;
    const Playing lasts;
    if (!retroarch) {
        ps2_dir = common::path_of(installer_->base_dir(kPs2DirKey, ""));
        if (ps2_dir.empty()) {
            const fs::path storage = saves_root().parent_path();
            const auto roms = common::path_of(installer_->base_dir(kRomsDirKey, default_roms_dir()));
            ps2_dir = find_ps2_dir(storage, roms);
            if (!ps2_dir.empty() && db_) {
                if (auto s = db_->prepare("INSERT OR REPLACE INTO settings(key, value) VALUES (?1, ?2)")) {
                    if (s->bind_text(1, kPs2DirKey) && s->bind_text(2, common::utf8_of(ps2_dir))) {
                        [[maybe_unused]] const auto ok = s->step();
                    }
                }
            }
        }
        if (ps2_dir.empty()) {
            told("Wskaż folder ArmSX2 w Ustawieniach, żeby zapisy trafiały na serwer.");
        }
    }
    if (retroarch || !ps2_dir.empty()) {
        auto mine = save_game(runtime);
        if (!mine) {
            return std::unexpected(std::move(mine.error()));
        }
        played_saves = std::move(*mine);
        if (!state.empty() && other_slot_shown(*played_saves)) {
            return fail(ClientErrc::protocol, std::string(kOtherSlot));
        }
        const fs::path shared = saves_root();
        const fs::path saves = SaveSync::dir_of(shared, *played_saves);
        states = saves / "states";
        if (retroarch) {
            game->config = shared / "profiles" / common::path_of(played_saves->account) / "retroarch.cfg";
            original =
                common::utf8_of(shared.parent_path()) + "/Android/data/" + found + "/files/retroarch.cfg";
            if (runtime.launch_profile.disc_count > 1 && kind != ".m3u") {
                const fs::path list =
                    game->config.parent_path() / playlist_name(runtime.game_id, runtime.variant_id);
                std::vector<fs::path> discs;
                for (const std::string& f : disc_entries(files)) {
                    discs.push_back(dir / common::path_of(f));
                }
                if (auto r = write_m3u_playlist(list, discs); !r) {
                    return fail(ClientErrc::disk, r.error());
                }
                game->rom = list;
            }
            if (auto r = adopt_device_saves(runtime, *played_saves); !r) {
                return std::unexpected(std::move(r.error()));
            }
        } else {
            if (auto r = leave_armsx2_saves(shared); !r) {
                return std::unexpected(std::move(r.error()));
            }
        }
        if (stage) {
            stage("Sprawdzanie zapisów gry");
        }
        std::error_code ec;
        fs::create_directories(states, ec);
        if (ec) {
            return fail(ClientErrc::disk, "katalog zapisów gry: " + ec.message());
        }
        if (retroarch) {
            for (const auto step :
                 {&end_chosen_state, &release_states}) {  // po awarii w trakcie poprzedniej gry
                if (auto r = step(states); !r) {
                    return fail(ClientErrc::disk, r.error());
                }
            }
        }
        const std::int64_t before = newest_file(saves);
        if (auto synced = saves_.sync(shared, *played_saves, choice, stage); !synced) {
            if (synced.error().code == ClientErrc::disk) {
                return std::unexpected(std::move(synced.error()));
            }
            if (synced.error().code != ClientErrc::network) {
                told("Gra używa zapisów z tego urządzenia: " + synced.error().message + ".");
            }
        } else if (*synced) {
            PlayResult waiting;
            waiting.save_conflict = std::move(*synced);
            return waiting;
        }
        if (retroarch) {
            game->fresh = !state.empty() || newest_file(saves) != before;
            if (auto r = guard_states(states); !r) {
                return fail(ClientErrc::disk, r.error());
            }
            if (!state.empty()) {
                if (!std::ranges::contains(list_states(states), state, &SavedState::name)) {
                    return fail(ClientErrc::disk, "tego zapisu już nie ma; otwórz listę zapisów jeszcze raz");
                }
                if (auto r = begin_chosen_state(states, state); !r) {
                    return fail(ClientErrc::disk, r.error());
                }
            }
            // Zapisy jak na komputerze; reszta polityki dotyczy klawiszy i okna Windows.
            settings = default_emu_policy("retroarch");
            std::erase_if(settings, [](const auto& s) {
                return !s.first.starts_with("savestate") && !s.first.starts_with("sort_") &&
                       !s.first.starts_with("savefiles_");
            });
            settings["savestate_auto_load"] = state.empty() ? "false" : "true";
            settings["savefile_directory"] = common::utf8_of(saves);
            settings["savestate_directory"] = common::utf8_of(states);
            auto last =
                db_->prepare("INSERT OR REPLACE INTO settings(key, value) VALUES ('device_game', ?1)");
            if (!last || !last->bind_text(1, played_saves->key) || !last->step()) {
                return fail(ClientErrc::storage, "baza klienta: ostatnia gra");
            }
            if (auto r = write_player_config(game->config, original, settings); !r) {
                return std::unexpected(std::move(r.error()));
            }
        } else {
            before_armsx2_states = snapshot_p2s_stamps(ps2_dir / "sstates");
            if (auto r = begin_armsx2_saves(shared, ps2_dir, saves, state); !r) {
                return std::unexpected(std::move(r.error()));
            }
        }
    }
    if (stage) {
        stage("Gra uruchomiona");
    }
    const std::int64_t started = now_ms();
    const auto played = system.play(*game);
    const std::int64_t ended = now_ms();
    if (retroarch) {
        // RetroArch zapisuje plik w trakcie gry; nieudane sprzątanie powtórzy następny start.
        [[maybe_unused]] const auto tidied = write_player_config(game->config, original, settings);
        for (const auto step : {&end_chosen_state, &release_states}) {
            if (auto r = step(states); !r) {
                return fail(ClientErrc::disk, r.error());
            }
        }
    } else if (played_saves) {
        if (auto r = collect_armsx2_states(ps2_dir, states, before_armsx2_states); !r) {
            return std::unexpected(std::move(r.error()));
        }
        if (auto r = leave_armsx2_saves(saves_root()); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    if (!played) {
        return fail(ClientErrc::protocol, played.error());
    }
    if (retroarch && ended - started < 8000) {
        return fail(ClientErrc::protocol, "gra zamknęła się od razu. Jeśli w RetroArch nie ma rdzenia " +
                                              game->core + ", pobierz go tam: Load Core → Download a Core");
    }
    auto id = log_.add(runtime.game_id, started, ended);
    if (!id) {
        return fail(ClientErrc::storage, "zapis sesji gry: " + id.error().message);
    }
    if (!played_saves) {
        told("Zapisy tego emulatora zostają na razie tylko na tym urządzeniu.");
    } else {
        if (stage) {
            stage("Wysyłanie zapisów gry");
        }
        if (const auto sent = saves_.sync(saves_root(), *played_saves, SaveChoice::ask, stage); !sent) {
            told(sent.error().code == ClientErrc::network
                     ? std::string(kSavesWait)
                     : "Zapisy gry zostały tylko na tym urządzeniu: " + sent.error().message + ".");
        } else if (*sent) {
            told(std::string(kSavesChanged));
        }
    }
    return PlayResult{*id, started, ended, std::nullopt};
}

ClientResult<PlayResult> Launcher::play_rom(const api::RuntimeResolution& runtime,
                                            const std::function<void(const std::string&)>& stage,
                                            const std::function<void(const std::string&)>& notice,
                                            SaveChoice choice, const std::string& state) {
    if (!kWindows) {
        return play_on_device(runtime, stage, notice, choice, state);
    }
    const auto package = [&](const std::string& id) { return installer_->installed(id); };

    EmuLaunchRequest req;
    req.game_id = runtime.game_id;
    req.variant_id = runtime.variant_id;
    const std::string family(api::to_string(runtime.launch_profile.family));

    auto emulator = emulator_program(runtime.emulator, family);
    if (!emulator) {
        return std::unexpected(std::move(emulator.error()));
    }
    req.emulator_exe = emulator->exe;

    if (runtime.core) {
        auto core = package(*runtime.core);
        if (!core) {
            return std::unexpected(std::move(core.error()));
        }
        const auto files = names(core->second);
        const auto dll = std::ranges::find_if(
            files, [](const std::string& f) { return lower(f).ends_with("_libretro.dll"); });
        const auto path =
            dll != files.end() ? checked(installer_->dir_of(core->first), files, *dll) : std::nullopt;
        if (!path) {
            return fail(ClientErrc::protocol, "w pakiecie rdzenia nie ma biblioteki: " + *runtime.core);
        }
        req.core_dll = *path;
    }

    auto rom = package(runtime.rom);
    if (!rom) {
        return std::unexpected(std::move(rom.error()));
    }
    const fs::path root = installer_->root_dir();
    const fs::path work = root / "data" / "tmp" / "gra";
    std::error_code ec;
    fs::remove_all(work, ec);  // pozostałość po przerwanej grze
    fs::create_directories(work, ec);
    if (ec) {
        return fail(ClientErrc::disk, "katalog roboczy gry: " + ec.message());
    }

    RomSource source;
    source.dir = installer_->dir_of(rom->first);
    source.entry = runtime.launch_profile.entry;
    source.files = names(rom->second);
    source.exts = runtime.launch_profile.exts;
    source.arcade = runtime.launch_profile.set.has_value();
    source.snes_msu1 = runtime.system_id == "snesmsu1";
    source.disc_count = runtime.launch_profile.disc_count;
    source.emulator = common::utf8_of(req.emulator_exe.filename());
    source.work_dir = work;
    source.extractor = extractor();
    if (!checked(source.dir, source.files, source.entry)) {
        return fail(ClientErrc::protocol, "nie ma pliku gry: " + source.entry);
    }
    if (stage) {
        stage("Przygotowanie gry");
    }
    auto prepared = prepare_rom(source);
    if (!prepared) {
        fs::remove_all(work, ec);
        return fail(ClientErrc::protocol, prepared.error());
    }
    req.rom_path = prepared->rom;
    req.multi_disc_paths = prepared->discs;

    // Najpierw ewentualne przeniesienie zapisów, potem jego blokada, a dopiero wtedy folder do gry.
    [[maybe_unused]] const auto moved = save_account();
    const Playing lasts;
    const auto found_saves = save_game(runtime);
    if (!found_saves) {
        return std::unexpected(found_saves.error());
    }
    const SaveGame& played_saves = *found_saves;
    if (!state.empty() && other_slot_shown(played_saves)) {
        return fail(ClientErrc::protocol, std::string(kOtherSlot));
    }
    const fs::path saves = SaveSync::dir_of(root, played_saves);
    req.save_dir = saves;
    req.state_dir = saves / "states";
    req.bios_dir = root / "bios" / console_files_dir(family);
    SaveGame disk = played_saves;
    disk.key = "dysk konsoli";
    req.console_disk = SaveSync::dir_of(root, disk) / "xbox_hdd.qcow2";
    req.config_dir = work;
    req.keyboard = runtime.launch_profile.keyboard;
    if (achievements_) {
        req.achievements = achievements_();
    }
    if (const auto on = db_->query_text("SELECT value FROM settings WHERE key = 'xenia.full_version'")) {
        req.full_version = *on == "1";
    }
    // Z serwera tylko klucze, które klient sam ustawia (T-74): nic, co uruchamia kod albo zmienia foldery.
    const auto allowed = default_emu_policy(family);
    for (const api::EmulatorSetting& s : runtime.launch_profile.settings) {
        const std::string key = s.section.empty() ? s.key : s.section + "|" + s.key;
        if (allowed.contains(key) && !s.value.contains('"')) {
            req.policy_overrides[key] = s.value;
        }
    }
    fs::create_directories(req.state_dir, ec);
    if (ec) {
        return fail(ClientErrc::disk, "katalog zapisów gry: " + ec.message());
    }
    if (runtime.system_id == "amigawhdgames" || runtime.system_id == "amigawhddemos") {
        install_kickstarts(req.bios_dir, req.save_dir);
    }

    const bool retroarch = family == "retroarch";
    if (retroarch) {
        for (const auto step : {&end_chosen_state, &release_states}) {  // po awarii w trakcie poprzedniej gry
            if (auto r = step(req.state_dir); !r) {
                return fail(ClientErrc::disk, r.error());
            }
        }
    }
    if (!state.empty()) {
        if (req.achievements && req.achievements->hardcore) {
            return fail(ClientErrc::protocol,
                        "tryb hardcore RetroAchievements nie pozwala wczytywać zapisów stanu");
        }
        if (retroarch) {
            req.policy_overrides["savestate_auto_load"] = "true";
        }
    }
    const auto told = [&](const std::string& text) {
        if (notice) {
            notice(text);
        }
    };
    // Najpierw zapisy z gry przerwanej awarią: wymiana z serwerem mogłaby wstawić na ich miejsce starsze.
    if (auto r = leave_saves(root); !r) {
        return fail(ClientErrc::disk, "nie mogę zabrać zapisów poprzedniej gry (" + r.error() +
                                          "); zamknij programy, które mogą ich używać, i spróbuj ponownie");
    }
    if (stage) {
        stage("Sprawdzanie zapisów gry");
    }
    if (auto synced = saves_.sync(root, played_saves, choice, stage); !synced) {
        if (synced.error().code == ClientErrc::disk) {
            return std::unexpected(std::move(synced.error()));
        }
        if (synced.error().code != ClientErrc::network) {
            told("Gra używa zapisów z tego komputera: " + synced.error().message + ".");
        }
    } else if (*synced) {
        PlayResult waiting;
        waiting.save_conflict = std::move(*synced);
        return waiting;
    }

    if (auto r = end_emu_session(root); !r) {
        return fail(ClientErrc::disk, r.error());
    }
    const fs::path emulator_dir = emulator->dir;
    const EmuProfile profile = profile_of(family, emulator_dir);
    if (auto r = load_settings(profile, played_saves.account); !r) {
        return std::unexpected(std::move(r.error()));
    }
    // Każde wyjście, także nieudany start: ustawienia gracza wracają, token konta znika z dysku. Nieudane
    // przywrócenie zostaje w dzienniku i jest ponawiane przy następnym starcie.
    const auto clean = [&root, &req, retroarch](const fs::path* dir) {
        if (retroarch) {
            [[maybe_unused]] const auto kept = end_chosen_state(req.state_dir);
        }
        [[maybe_unused]] const auto taken = leave_saves(root);
        [[maybe_unused]] const auto restored = end_emu_session(root);
        discard_retroarch_session(*dir);
    };
    const std::unique_ptr<const fs::path, decltype(clean)> cleanup(&work, clean);
    if (auto r = prepare_console({family, req.emulator_exe, req.bios_dir, req.console_disk, source.extractor},
                                 run_hidden, stage);
        !r) {
        return std::unexpected(std::move(r.error()));
    }
    const auto spec = prepare_emu_launch(req);
    if (!spec) {
        return fail(ClientErrc::disk, "ustawienia emulatora: " + spec.error());
    }
    if (auto r = record_emu_save_location(*db_, req, *spec); !r) {
        return fail(ClientErrc::storage, "miejsce zapisów gry: " + r.error());
    }
    if (retroarch) {
        if (auto r = guard_states(req.state_dir); !r) {
            return fail(ClientErrc::disk, r.error());
        }
    }
    if (!spec->session.empty()) {
        if (auto r = begin_emu_session(root, spec->session); !r) {
            return fail(ClientErrc::disk, r.error());
        }
    }
    if (state.empty() && family == "pcsx2") {
        promote_zero_p2s_states(req.state_dir);
    }
    std::vector<std::wstring> args;
    if (!state.empty()) {
        // Po wymianie z serwerem: stan mógł zostać usunięty albo dostać inny numer.
        if (!std::ranges::contains(list_states(req.state_dir), state, &SavedState::name)) {
            return fail(ClientErrc::disk, "tego zapisu już nie ma; otwórz listę zapisów jeszcze raz");
        }
        if (retroarch) {
            if (auto r = begin_chosen_state(req.state_dir, state); !r) {
                return fail(ClientErrc::disk, r.error());
            }
        } else {
            args = {L"-statefile", (req.state_dir / common::path_of(state)).wstring()};
        }
    }
    // „Zapisz i wyjdź” (8-69): stan wczytuje się raz. Znak znika tuż przed grą, żeby po awarii nie
    // cofnął jej drugi raz.
    const bool hardcore = req.achievements && req.achievements->hardcore;
    const auto resumed = family == "dolphin" && !hardcore ? resume_state(saves) : std::nullopt;
    if (resumed) {
        args.push_back(L"--save_state=" +
                       (emulator_dir / "User" / "StateSaves" / common::path_of(*resumed)).wstring());
    }
    for (const std::string& a : spec->args) {
        args.push_back(wide(a));
    }
    if (stage) {
        stage("Gra uruchomiona");
    }
    EmuKeys keys = emu_keys(spec->family, spec->working_dir);
    if (hardcore) {
        keys.load = {};  // hardcore nie pozwala wczytywać stanów
    }
    if (auto r = enter_saves(root, family, emulator_dir, saves); !r) {
        return fail(ClientErrc::disk, r.error());
    }
    if (resumed) {
        if (auto r = set_resume_state(saves, {}); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    GameShortcuts shortcuts(std::move(keys), menu_);
    auto played = run(runtime.game_id, spec->executable, args, spec->working_dir, &shortcuts, spec->env);
    // Nieudany start (do 3 s) nie zużywa zapisanego stanu.
    const bool unused = resumed && (!played || played->ended_at - played->started_at < 3000);
    if (const std::string next = !shortcuts.saved_state().empty() ? shortcuts.saved_state()
                                 : unused                         ? *resumed
                                                                  : std::string();
        !next.empty()) {
        if (auto r = set_resume_state(saves, next); !r) {
            told("Następnym razem gra zacznie się od początku, ale stan jest zapisany w emulatorze: " +
                 r.error().message + ".");
        }
    }
    if (retroarch) {
        for (const auto step : {&end_chosen_state, &release_states}) {  // kopia zostaje do następnego startu
            if (auto r = step(req.state_dir); !r) {
                return fail(ClientErrc::disk, r.error());
            }
        }
    }
    if (played && retroarch) {
        auto kept = end_retroarch_session(spec->working_dir, work, spec->append_cfg);
        if (!kept) {
            return fail(ClientErrc::disk, kept.error());
        }
    }
    fs::remove_all(work, ec);  // rozpakowana gra; nieudane usunięcie powtórzy następny start
    if (played) {
        // Najpierw znikają klucze ustawione na czas gry. Nieudane wróci przy następnym starcie, a zmiany
        // gracza rozpozna wtedy `changed_outside`.
        if (end_emu_session(root)) {
            if (auto r = keep_settings(profile, played_saves.account); !r) {
                told("Ustawienia emulatora zostały na tym komputerze: " + r.error().message + ".");
            }
        }
    }
    if (auto r = leave_saves(root); !r) {
        told("Zapisy gry zostały w emulatorze, zabiorę je przy następnym uruchomieniu: " + r.error() + ".");
        return played;
    }
    if (!SaveSync::synced(family)) {
        told(family == "xemu"
                 ? "Zapisy tego emulatora zostają tylko na tym komputerze."
                 : "Zapisy tego emulatora zostają tylko na tym komputerze i są wspólne dla graczy.");
        return played;
    }
    if (stage) {
        stage("Wysyłanie zapisów gry");
    }
    if (const auto sent = saves_.sync(root, played_saves, SaveChoice::ask, stage); !sent) {
        told(sent.error().code == ClientErrc::network
                 ? std::string(kSavesWait)
                 : "Zapisy gry zostały tylko na tym komputerze: " + sent.error().message + ".");
    } else if (*sent) {
        told(std::string(kSavesChanged));
    }
    return played;
}

namespace {

SaveGame settings_of(std::string account, std::string family) {
    return {std::move(account), std::move(family), "_", SaveSync::kSettings};
}

}  // namespace

ClientResult<void> Launcher::load_settings(const EmuProfile& emu, const std::string& account) {
    if (!has_emu_profile(emu.family)) {
        return {};
    }
    const fs::path& root = installer_->root_dir();
    const auto disk = [](const std::string& why) {
        return fail(ClientErrc::disk, "ustawienia gracza: " + why);
    };
    const auto dir = [&](const std::string& who) {
        return SaveSync::dir_of(root, settings_of(who, emu.family));
    };
    if (const auto owner = changed_outside(emu)) {
        if (auto r = save_emu_profile(emu, dir(*owner), *owner); !r) {
            return disk(r.error());
        }
    }
    // Bez serwera zostaje kopia z tego komputera; zaległości wyśle `upload_saves`.
    if (auto r = saves_.sync(root, settings_of(account, emu.family), SaveChoice::ask, {});
        !r && r.error().code == ClientErrc::disk) {
        return std::unexpected(std::move(r.error()));
    }
    fs::path mine = dir(account);
    std::error_code ec;
    if (!fs::exists(mine, ec) && !ec) {
        const auto first = db_->query_text(
            "SELECT CASE WHEN saves <> '' THEN saves WHEN name <> '' THEN 'konto_' || replace(name, '.', "
            "'~') "
            "ELSE '' END FROM accounts ORDER BY id LIMIT 1");
        if (first && *first && !(*first)->empty()) {
            mine = dir(**first);
        }
    }
    if (auto r = load_emu_profile(emu, mine, account); !r) {
        return disk(r.error());
    }
    return {};
}

ClientResult<void> Launcher::keep_settings(const EmuProfile& emu, const std::string& account) {
    if (!has_emu_profile(emu.family)) {
        return {};
    }
    const fs::path& root = installer_->root_dir();
    const SaveGame mine = settings_of(account, emu.family);
    if (auto r = save_emu_profile(emu, SaveSync::dir_of(root, mine), account); !r) {
        return fail(ClientErrc::disk, r.error());
    }
    if (auto r = saves_.sync(root, mine, SaveChoice::ask, {}); !r && r.error().code != ClientErrc::network) {
        return std::unexpected(std::move(r.error()));
    }
    return {};
}

ClientResult<std::vector<Launcher::EmuSettings>> Launcher::emu_settings() {
    auto login = save_account();
    if (!login) {
        return std::unexpected(std::move(login.error()));
    }
    std::vector<EmuSettings> out;
    if (login->empty()) {
        return out;
    }
    const std::string& account = *login;
    const fs::path all = SaveSync::dir_of(installer_->root_dir(), settings_of(account, "_"))
                             .parent_path()
                             .parent_path()
                             .parent_path();
    std::error_code ec;
    for (fs::directory_iterator it(all, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string family = common::utf8_of(it->path().filename());
        const SaveGame game = settings_of(account, family);
        if (!has_emu_profile(family) || !fs::exists(SaveSync::dir_of(installer_->root_dir(), game))) {
            continue;
        }
        auto versions = saves_.versions(game);
        if (!versions) {
            return std::unexpected(std::move(versions.error()));
        }
        out.push_back({family, std::move(*versions)});
    }
    return out;
}

ClientResult<void> Launcher::restore_emu_settings(const std::string& family, std::int64_t version) {
    const fs::path& root = installer_->root_dir();
    if (infra::running_under(root / "emulators")) {
        return fail(ClientErrc::protocol, "zamknij najpierw grę; emulator ma otwarte te ustawienia");
    }
    auto login = save_account();
    if (!login || login->empty() || !has_emu_profile(family)) {
        return login ? fail(ClientErrc::protocol, "nie ma takich ustawień") : std::unexpected(login.error());
    }
    const std::string& account = *login;
    if (auto r =
            saves_.restore_version(root, settings_of(account, family), api::SaveKind::saves, version, {});
        !r) {
        return r;
    }
    std::error_code ec;
    for (fs::directory_iterator it(root / "data" / "ustawienia-emulatorow", ec), end; !ec && it != end;
         it.increment(ec)) {
        if (common::utf8_of(it->path().filename()).starts_with(family + "-")) {
            forget_changes(it->path(), account);
        }
    }
    return {};
}

ClientResult<SaveGame> Launcher::save_game(const api::RuntimeResolution& runtime) {
    auto account = save_account();
    if (!account) {
        return std::unexpected(std::move(account.error()));
    }
    if (account->empty()) {
        return fail(ClientErrc::protocol, "połącz się raz z serwerem, żeby zapisy trafiły na właściwe konto");
    }
    SaveGame out{std::move(*account), std::string(api::to_string(runtime.launch_profile.family)), "_",
                 runtime.launch_profile.save_key};
    if (!kWindows) {
        auto game = device_game(runtime);
        if (!game) {
            return std::unexpected(std::move(game.error()));
        }
        if (game->family == "retroarch") {
            out.family = game->family;
            out.core = game->save_core;
        }
    } else if (runtime.core) {
        if (const auto core = installer_->installed(*runtime.core)) {
            const auto dll = std::ranges::find_if(core->second.files, [](const mf::File& f) {
                return lower(f.path).ends_with("_libretro.dll");
            });
            if (dll == core->second.files.end()) {
                return fail(ClientErrc::protocol, "w pakiecie rdzenia nie ma biblioteki: " + *runtime.core);
            }
            out.core = common::utf8_of(common::path_of(slashes(dll->path)).stem());
        } else {  // rdzeń jeszcze niepobrany; nazwa z `core:<nazwa>:<kanał>` jest ta sama
            const auto from = runtime.core->find(':') + 1;
            out.core = runtime.core->substr(from, runtime.core->find(':', from) - from) + "_libretro";
        }
    }
    if (SaveSync::supported(out.family)) {
        const auto slot = saves_.active_slot(out.account, out.key);
        if (!slot) {
            return std::unexpected(slot.error());
        }
        out.slot = *slot;
    }
    return out;
}

ClientResult<SavesView> Launcher::saves_of(const api::RuntimeResolution& runtime) {
    auto game = save_game(runtime);
    if (!game) {
        return std::unexpected(std::move(game.error()));
    }
    const fs::path root = saves_root();
    SavesView out;
    out.game = std::move(*game);
    shown_ = out.game;
    // Zapisy przerwanej gry wracają na miejsce przed wymianą, tak jak przed grą.
    if (const auto lock = SaveSync::exclusive(); SaveSync::supported(out.game.family) &&
                                                 held_game() != out.game.key && saves_idle() &&
                                                 (kWindows || adopt_device_saves(runtime, out.game))) {
        saves_.refresh(root, out.game);
    }
    out.dir = SaveSync::dir_of(root, out.game) / "states";
    SaveGame other = out.game;
    for (std::size_t i = 0; i < out.places.size(); ++i) {
        other.slot = static_cast<int>(i) + 1;
        const fs::path dir = SaveSync::dir_of(root, other);
        auto states = list_states(dir / "states");
        out.places[i] = {states.size(), newest_file(dir)};
        if (other.slot == out.game.slot) {
            out.states = std::move(states);
        }
    }
    out.trash = list_trash(SaveSync::trash_of(root, out.game));
    if (auto versions = saves_.versions(out.game)) {
        out.versions = std::move(*versions);
    }
    return out;
}

ClientResult<void> Launcher::change_saves(const api::RuntimeResolution& runtime, const SavesChange& change,
                                          const std::function<void(const std::string&)>& stage) {
    const auto lock = SaveSync::exclusive();
    const fs::path root = saves_root();
    if (infra::running_under(installer_->root_dir() / "emulators")) {
        return fail(ClientErrc::protocol, "zamknij najpierw grę; emulator ma otwarte te zapisy");
    }
    if (!kWindows) {
        if (auto r = leave_armsx2_saves(root); !r) {
            return r;
        }
    }
    if (auto r = leave_saves(installer_->root_dir());
        !r) {  // zapisy przerwanej gry nadpisałyby później przywróconą wersję
        return fail(ClientErrc::disk, r.error());
    }
    const auto game = save_game(runtime);
    if (!game) {
        return std::unexpected(game.error());
    }
    if (change.what == SavesChange::What::slot) {
        return saves_.choose_slot(game->account, game->key, change.number);
    }
    if (other_slot_shown(*game)) {
        return fail(ClientErrc::protocol, std::string(kOtherSlot));
    }
    if (change.what == SavesChange::What::version) {
        return saves_.restore_version(root, *game, change.kind, change.version, stage);
    }
    SaveGame target = *game;
    const bool to_slot = change.what == SavesChange::What::copy || change.what == SavesChange::What::move;
    if (to_slot) {
        if (change.number < 1 || change.number > api::kSaveSlots) {
            return fail(ClientErrc::protocol, "nie ma takiego miejsca na zapisy");
        }
        target.slot = change.number;
    }
    const fs::path dir = SaveSync::dir_of(root, *game) / "states";
    const fs::path trash = SaveSync::trash_of(root, *game);
    ClientResult<void> done;
    switch (change.what) {
        case SavesChange::What::number:
            done = renumber_state(dir, change.name, change.number);
            break;
        case SavesChange::What::copy:
        case SavesChange::What::move:
            done = copy_state(dir, change.name, SaveSync::dir_of(root, target) / "states",
                              change.what == SavesChange::What::move);
            break;
        case SavesChange::What::remove:
            done = trash_state(dir, change.name, trash);
            break;
        case SavesChange::What::restore:
            done = restore_state(trash, change.name, dir);
            break;
        case SavesChange::What::slot:
        case SavesChange::What::version:
            break;
    }
    if (!done) {
        return done;
    }
    if ((change.what == SavesChange::What::move || change.what == SavesChange::What::remove) &&
        list_states(dir).empty()) {
        SaveSync::mark_emptied(dir);
    }
    // Nieudana wymiana nie cofa zmiany: zaległości wyśle `upload_saves` albo następna gra.
    [[maybe_unused]] const auto sent = saves_.sync(root, *game, SaveChoice::ask, stage);
    if (target.slot != game->slot) {
        [[maybe_unused]] const auto other = saves_.sync(root, target, SaveChoice::ask, stage);
    }
    return {};
}

ClientResult<SaveCatchUp> Launcher::upload_saves(const std::function<void(const std::string&)>& stage) {
    const auto lock = SaveSync::exclusive();
    if (infra::running_under(installer_->root_dir() / "emulators")) {
        return SaveCatchUp{};  // emulator, który przeżył klienta, ma te pliki otwarte
    }
    if (!kWindows) {
        if (auto r = leave_armsx2_saves(saves_root()); !r) {
            return std::unexpected(std::move(r.error()));
        }
    }
    if (auto r = leave_saves(installer_->root_dir()); !r) {  // po awarii w trakcie gry
        return fail(ClientErrc::disk, r.error());
    }
    auto account = save_account(stage);
    if (!account || account->empty()) {
        return account ? ClientResult<SaveCatchUp>{} : std::unexpected(std::move(account.error()));
    }
    auto sent = saves_.catch_up(saves_root(), *account, stage);
    if (sent && !account_problem_.empty()) {
        return fail(ClientErrc::disk, "zapisy gier zostały w starym folderze: " + account_problem_);
    }
    return sent;
}

ClientResult<std::size_t> Launcher::upload_sessions() {
    if (session_->offline()) {
        return fail(ClientErrc::network, "serwer nie odpowiada");  // sesje zostają w bazie
    }
    std::size_t total = 0;
    for (;;) {
        auto batch = log_.pending(api::kMaxPlaySessions);
        if (!batch) {
            return fail(ClientErrc::storage, "sesje gry: " + batch.error().message);
        }
        if (batch->empty()) {
            return total;
        }
        auto res = session_->send(net::Request{boost::beast::http::verb::post, "/api/v1/me/sessions",
                                               api::to_json(api::PlaySessionsRequest{*batch}), std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() != 200) {
            return fail(ClientErrc::protocol,
                        "sesje gry: serwer odpowiedział " + std::to_string(res->result_int()));
        }
        auto accepted = api::parse_play_sessions_response(res->body());
        if (!accepted || accepted->accepted.empty()) {
            return fail(ClientErrc::protocol, "sesje gry: odpowiedź spoza kontraktu");
        }
        if (auto m = log_.mark_uploaded(accepted->accepted); !m) {
            return fail(ClientErrc::storage, "sesje gry: " + m.error().message);
        }
        total += accepted->accepted.size();
    }
}

}  // namespace es::cli::app
