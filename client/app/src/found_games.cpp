#include "es/cli/app/found_games.hpp"

#include "es/cli/app/package_installer.hpp"
#include "es/cli/infra/package_files.hpp"
#include "es/common/path.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace json = boost::json;

constexpr std::uintmax_t kMaxInfo = std::uintmax_t{1} << 20U;

struct Info {
    std::string id;
    std::string root;
    std::string build;
    std::vector<std::string> languages;
    bool playable = false;
};

std::string text(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    return v != nullptr && v->is_string() ? std::string(v->get_string()) : std::string();
}

std::optional<Info> read_info(const fs::path& file) {
    std::error_code ec;
    if (infra::size_of(file).value_or(kMaxInfo + 1) > kMaxInfo) {
        return std::nullopt;
    }
    std::ifstream in(file, std::ios::binary);
    std::string body{std::istreambuf_iterator<char>(in), {}};
    if (body.starts_with("\xEF\xBB\xBF")) {
        body.erase(0, 3);
    }
    const json::value v = json::parse(body, ec);
    if (ec || !v.is_object()) {
        return std::nullopt;
    }
    const json::object& o = v.get_object();
    Info out{text(o, "gameId"), text(o, "rootGameId"), text(o, "buildId"), {}, false};
    if (out.id.empty() || !std::ranges::all_of(out.id, [](char c) { return c >= '0' && c <= '9'; })) {
        return std::nullopt;
    }
    if (const json::value* l = o.if_contains("languages"); l != nullptr && l->is_array()) {
        for (const json::value& e : l->get_array()) {
            if (e.is_string()) {
                out.languages.emplace_back(e.get_string());
            }
        }
    }
    const json::value* tasks = o.if_contains("playTasks");
    out.playable = tasks != nullptr && tasks->is_array() && !tasks->get_array().empty();
    return out;
}

std::optional<FoundGame> game_in(const fs::path& dir) {
    std::vector<Info> infos;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = common::utf8_of(it->path().filename());
        if (name.starts_with("goggame-") && name.ends_with(".info")) {
            if (auto info = read_info(it->path())) {
                infos.push_back(std::move(*info));
            }
        }
    }
    const auto only = [&](auto&& is_base) -> const Info* {
        return std::ranges::count_if(infos, is_base) == 1 ? &*std::ranges::find_if(infos, is_base) : nullptr;
    };
    const Info* base = only([](const Info& i) { return i.root == i.id; });
    if (base == nullptr) {  // starsze pliki nie podają gry głównej; DLC nie mają czego uruchomić
        base = only([](const Info& i) { return i.root.empty() && i.playable; });
    }
    if (base == nullptr) {
        return std::nullopt;
    }
    FoundGame out{base->id, {}, base->build, base->languages, {}};
    for (const Info& i : infos) {
        if (i.id != base->id) {
            out.dlcs.push_back(i.id);
        }
    }
    return out;
}

}  // namespace

std::vector<FoundGame> find_games(const fs::path& root, const std::string& base) {
    std::vector<FoundGame> out;
    std::error_code ec;
    for (fs::directory_iterator it(under(root, base), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code type;
        if (!it->is_directory(type) || it->is_symlink(type)) {
            continue;
        }
        if (auto g = game_in(it->path())) {
            g->dir = base + "/" + common::utf8_of(it->path().filename());
            out.push_back(std::move(*g));
        }
    }
    return out;
}

}  // namespace es::cli::app
