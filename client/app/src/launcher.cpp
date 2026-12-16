#include "es/cli/app/launcher.hpp"

#include "es/cli/app/gog_inno.hpp"
#include "es/cli/infra/process.hpp"
#include "es/common/path.hpp"

#include <boost/beast/http/verb.hpp>
#include <boost/json.hpp>
#include <windows.h>
// Po windows.h: shellapi korzysta z jego typów.
#include <shellapi.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace mf = es::manifest;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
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
    const auto check = [](const fs::path& p) {
        const DWORD a = GetFileAttributesW(p.c_str());
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
    };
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
    int n = 0;
    LPWSTR* argv = CommandLineToArgvW(line.c_str(), &n);
    std::vector<std::wstring> out;
    if (argv != nullptr) {
        out.assign(argv + 1, argv + n);
        LocalFree(static_cast<HLOCAL>(argv));
    }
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

ClientResult<PlayResult> Launcher::play(const std::string& package_id, const std::string& game_id,
                                        const LaunchTask& task) {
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

    const std::int64_t started = now_ms();
    auto game =
        infra::GameProcess::start((dir / exe_rel).lexically_normal(), split_args(task.arguments), cwd);
    if (!game) {
        return fail(ClientErrc::disk, game.error());
    }
    for (;;) {
        auto done = game->wait(std::chrono::hours(1));
        if (!done) {
            return fail(ClientErrc::disk, "śledzenie gry: " + done.error());
        }
        if (*done) {
            break;
        }
    }
    const std::int64_t ended = now_ms();
    auto id = log_.add(game_id, started, ended);
    if (!id) {
        return fail(ClientErrc::storage, "zapis sesji gry: " + id.error().message);
    }
    return PlayResult{*id, started, ended};
}

ClientResult<std::size_t> Launcher::upload_sessions() {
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
