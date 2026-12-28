#include "es/srv/emu/catalogs.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace es::srv::emu {

namespace {

namespace json = boost::json;
namespace fs = std::filesystem;

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string str_field(const json::object& o, std::string_view key) {
    const auto* v = o.if_contains(key);
    return (v != nullptr && v->is_string()) ? std::string(v->as_string()) : std::string{};
}

std::expected<std::string, std::string> read_text_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return std::unexpected("nie można otworzyć pliku: " + common::utf8_of(path));
    }
    const auto sz = in.tellg();
    constexpr std::streamoff kMaxCatalogBytes = 16LL * 1024 * 1024;
    if (sz < 0 || sz > kMaxCatalogBytes) {
        return std::unexpected("nieprawidłowy rozmiar pliku: " + common::utf8_of(path));
    }
    in.seekg(0);
    std::string buf(static_cast<std::size_t>(sz), '\0');
    if (sz > 0 && !in.read(buf.data(), sz)) {
        return std::unexpected("błąd odczytu pliku: " + common::utf8_of(path));
    }
    return buf;
}

}  // namespace

const SystemDef* SystemsCatalog::find(std::string_view key) const noexcept {
    const auto it = by_key.find(lower_ascii(key));
    return it == by_key.end() ? nullptr : &systems[it->second];
}

std::string SystemsCatalog::family_of(std::string_view key) const {
    const SystemDef* s = find(key);
    return s != nullptr ? s->family : std::string("other");
}

std::expected<SystemsCatalog, std::string> load_systems_json(std::string_view text) {
    boost::system::error_code ec;
    const json::value doc = json::parse(text, ec);
    if (ec || !doc.is_object()) {
        return std::unexpected("systems.json: nieprawidłowy JSON");
    }
    const auto& root = doc.as_object();
    const auto* arr = root.if_contains("systems");
    if (arr == nullptr || !arr->is_array()) {
        return std::unexpected("systems.json: brak tablicy systems");
    }
    SystemsCatalog out;
    if (const auto* r = root.if_contains("rev"); r != nullptr && r->is_int64()) {
        out.rev = static_cast<int>(r->as_int64());
    }
    for (const json::value& item : arr->as_array()) {
        if (!item.is_object()) {
            return std::unexpected("systems.json: wpis nie jest obiektem");
        }
        const auto& o = item.as_object();
        SystemDef s;
        s.id = lower_ascii(str_field(o, "id"));
        s.name = str_field(o, "name");
        s.plat = str_field(o, "plat");
        s.family = str_field(o, "family");
        s.kind = str_field(o, "kind");
        s.exts = str_field(o, "exts");
        s.libretro_db = str_field(o, "libretro_db");
        s.launchbox_platform = str_field(o, "launchbox_platform");
        if (s.id.empty() || s.name.empty()) {
            return std::unexpected("systems.json: wpis bez id lub name");
        }
        const std::size_t idx = out.systems.size();
        if (!out.by_key.emplace(s.id, idx).second) {
            return std::unexpected("systems.json: zduplikowane id " + s.id);
        }
        if (!s.libretro_db.empty()) {
            out.by_key.try_emplace(lower_ascii(s.libretro_db), idx);
        }
        if (!s.launchbox_platform.empty()) {
            out.by_key.try_emplace(lower_ascii(s.launchbox_platform), idx);
        }
        if (const auto* aliases = o.if_contains("aliases"); aliases != nullptr && aliases->is_array()) {
            for (const json::value& a : aliases->as_array()) {
                if (!a.is_string()) {
                    continue;
                }
                const std::string key = lower_ascii(a.as_string());
                if (!key.empty() && key != s.id) {
                    s.aliases.push_back(key);
                    out.by_key.try_emplace(key, idx);
                }
            }
        }
        out.systems.push_back(std::move(s));
    }
    return out;
}

std::expected<void, std::string> load_releases_json(std::string_view text, SystemsCatalog& systems) {
    boost::system::error_code ec;
    const json::value doc = json::parse(text, ec);
    const auto* root = ec ? nullptr : doc.if_object();
    const auto* all = root != nullptr ? root->if_contains("systems") : nullptr;
    if (all == nullptr || !all->is_object()) {
        return std::unexpected("releases.json: nieprawidłowy JSON");
    }
    int game = 0;
    for (const auto& [system, games] : all->get_object()) {
        if (!games.is_array()) {
            return std::unexpected("releases.json: gry systemu nie są tablicą");
        }
        auto& titles = systems.releases[std::string(system)];
        for (const json::value& list : games.get_array()) {
            ++game;
            if (!list.is_array()) {
                return std::unexpected("releases.json: tytuły gry nie są tablicą");
            }
            for (const json::value& title : list.get_array()) {
                if (!title.is_string()) {
                    return std::unexpected("releases.json: tytuł nie jest tekstem");
                }
                titles.try_emplace(std::string(title.get_string()), game);
            }
        }
    }
    return {};
}

std::expected<SystemsCatalog, std::string> load_systems_file(const fs::path& path) {
    auto text = read_text_file(path);
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    auto systems = load_systems_json(*text);
    if (!systems) {
        return systems;
    }
    const auto releases = read_text_file(path.parent_path() / "releases.json");
    if (!releases) {
        return std::unexpected(releases.error());
    }
    if (auto ok = load_releases_json(*releases, *systems); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    return systems;
}

std::expected<EmulatorCatalog, std::string> load_emulators_json(std::string_view emulators_text,
                                                                std::string_view cores_text,
                                                                const SystemsCatalog& systems) {
    boost::system::error_code ec;
    const json::value edoc = json::parse(emulators_text, ec);
    if (ec || !edoc.is_object()) {
        return std::unexpected("emulators.json: nieprawidłowy JSON");
    }
    const auto& eroot = edoc.as_object();
    const auto* earr = eroot.if_contains("emulators");
    if (earr == nullptr || !earr->is_array()) {
        return std::unexpected("emulators.json: brak tablicy emulators");
    }
    EmulatorCatalog out;
    if (const auto* r = eroot.if_contains("rev"); r != nullptr && r->is_int64()) {
        out.emulators_rev = static_cast<int>(r->as_int64());
    }
    for (const json::value& item : earr->as_array()) {
        if (!item.is_object()) {
            return std::unexpected("emulators.json: wpis nie jest obiektem");
        }
        const auto& o = item.as_object();
        EmulatorDef e;
        e.id = lower_ascii(str_field(o, "id"));
        e.display = str_field(o, "display");
        e.source_ref = str_field(o, "source_ref");
        e.asset_regex = str_field(o, "asset_regex");
        e.args = str_field(o, "args");
        e.portable = str_field(o, "portable");
        const auto fam = api::parse<api::EmulatorFamily>(str_field(o, "family"));
        const auto src = api::parse<api::ReleaseSourceType>(str_field(o, "source_type"));
        const auto pol = api::parse<api::UpdatePolicy>(str_field(o, "update_policy"));
        if (e.id.empty() || !fam || !src || !pol) {
            return std::unexpected("emulators.json: nieprawidłowy wpis " + e.id);
        }
        e.family = *fam;
        e.source_type = *src;
        e.update_policy = *pol;
        // ADR 0004 / 0017: MAME zawsze wyłącznie ręcznie.
        if (e.family == api::EmulatorFamily::mame && e.update_policy != api::UpdatePolicy::manual) {
            return std::unexpected("emulators.json: MAME musi mieć update_policy = manual");
        }
        if (const auto* ss = o.if_contains("savestate"); ss != nullptr && ss->is_object()) {
            const auto sk = api::parse<api::SavestateRuleKind>(str_field(ss->as_object(), "kind"));
            if (!sk) {
                return std::unexpected("emulators.json: nieznana reguła savestate dla " + e.id);
            }
            e.savestate_kind = *sk;
            e.savestate_rule_json = json::serialize(*ss);
        } else {
            e.savestate_rule_json = R"({"kind":"manual"})";
        }
        if (const auto* keep = o.if_contains("keep"); keep != nullptr && keep->is_array()) {
            for (const json::value& k : keep->as_array()) {
                if (k.is_string()) {
                    e.keep.emplace_back(k.as_string());
                }
            }
        }
        if (const auto* plats = o.if_contains("plats"); plats != nullptr && plats->is_array()) {
            for (const json::value& p : plats->as_array()) {
                if (p.is_string()) {
                    e.plats.emplace_back(p.as_string());
                }
            }
        }
        if (const auto* list = o.if_contains("firmware"); list != nullptr && list->is_array()) {
            for (const json::value& v : list->as_array()) {
                if (!v.is_object()) {
                    return std::unexpected("emulators.json: plik systemowy dla " + e.id);
                }
                const auto& f = v.as_object();
                Firmware x;
                x.path = str_field(f, "path");
                const auto* required = f.if_contains("required");
                x.required = required != nullptr && required->is_bool() && required->as_bool();
                if (const auto* size = f.if_contains("size"); size != nullptr && size->is_int64()) {
                    x.size = static_cast<std::uint64_t>(size->as_int64());
                }
                if (const std::string hex = str_field(f, "md5"); !hex.empty()) {
                    const auto bytes = crypto::from_hex(hex);
                    crypto::Md5Digest md5{};
                    if (!bytes || bytes->size() != md5.size()) {
                        return std::unexpected("emulators.json: suma pliku " + x.path);
                    }
                    std::ranges::copy(*bytes, md5.begin());
                    x.md5 = md5;
                }
                if (x.path.empty()) {
                    return std::unexpected("emulators.json: plik systemowy bez nazwy dla " + e.id);
                }
                e.firmware.push_back(std::move(x));
            }
        }
        out.emulators.push_back(std::move(e));
    }

    const json::value cdoc = json::parse(cores_text, ec);
    if (ec || !cdoc.is_object()) {
        return std::unexpected("cores.json: nieprawidłowy JSON");
    }
    const auto& croot = cdoc.as_object();
    const auto* carr = croot.if_contains("cores");
    if (carr == nullptr || !carr->is_array()) {
        return std::unexpected("cores.json: brak tablicy cores");
    }
    if (const auto* r = croot.if_contains("rev"); r != nullptr && r->is_int64()) {
        out.cores_rev = static_cast<int>(r->as_int64());
    }
    for (const json::value& item : carr->as_array()) {
        if (!item.is_object()) {
            return std::unexpected("cores.json: wpis nie jest obiektem");
        }
        const auto& o = item.as_object();
        CoreDef c;
        c.name = lower_ascii(str_field(o, "name"));
        c.display = str_field(o, "display");
        if (c.name.empty()) {
            return std::unexpected("cores.json: wpis bez name");
        }
        if (const auto pol_s = str_field(o, "update_policy"); !pol_s.empty()) {
            const auto pol = api::parse<api::UpdatePolicy>(pol_s);
            if (!pol) {
                return std::unexpected("cores.json: nieznana update_policy dla " + c.name);
            }
            c.update_policy = *pol;
        }
        if (const auto* syss = o.if_contains("systems"); syss != nullptr && syss->is_array()) {
            for (const json::value& s : syss->as_array()) {
                if (!s.is_string()) {
                    continue;
                }
                const SystemDef* found = systems.find(s.as_string());
                if (found == nullptr) {
                    return std::unexpected("cores.json: nieznany system " + std::string(s.as_string()) +
                                           " dla rdzenia " + c.name);
                }
                c.systems.push_back(found->id);
            }
        }
        if (const auto* dirs = o.if_contains("folders"); dirs != nullptr && dirs->is_array()) {
            for (const json::value& d : dirs->as_array()) {
                if (!d.is_string() || d.as_string().empty() ||
                    d.as_string().find_first_of("/\\.") != json::string::npos) {
                    return std::unexpected("cores.json: nieprawidłowy folder dla " + c.name);
                }
                c.folders.emplace_back(d.as_string());
            }
        }
        out.cores.push_back(std::move(c));
    }
    return out;
}

std::expected<EmulatorCatalog, std::string> load_emulators_dir(const fs::path& data_dir,
                                                               const SystemsCatalog& systems) {
    auto emus = read_text_file(data_dir / "emulators.json");
    if (!emus) {
        return std::unexpected(std::move(emus.error()));
    }
    auto cores = read_text_file(data_dir / "cores.json");
    if (!cores) {
        return std::unexpected(std::move(cores.error()));
    }
    return load_emulators_json(*emus, *cores, systems);
}

std::expected<void, std::string> seed_catalogs(db::Database& db, const SystemsCatalog& systems,
                                               const EmulatorCatalog& emulators) {
    auto tx = db.begin();
    if (!tx) {
        return std::unexpected("seed_catalogs: begin: " + tx.error().message);
    }
    {
        auto st = db.prepare(
            "INSERT INTO systems(id, name, family, kind, exts, libretro_db, launchbox_platform, data_rev) "
            "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8) "
            "ON CONFLICT(id) DO UPDATE SET name=excluded.name, family=excluded.family, kind=excluded.kind, "
            "exts=excluded.exts, libretro_db=excluded.libretro_db, "
            "launchbox_platform=excluded.launchbox_platform, data_rev=excluded.data_rev");
        if (!st) {
            return std::unexpected("seed_catalogs: prepare systems: " + st.error().message);
        }
        for (const SystemDef& s : systems.systems) {
            if (!st->reset() || !st->bind_text(1, s.id) || !st->bind_text(2, s.name) ||
                !st->bind_text(3, s.family) || !st->bind_text(4, s.kind) || !st->bind_text(5, s.exts) ||
                !st->bind_text(6, s.libretro_db) || !st->bind_text(7, s.launchbox_platform) ||
                !st->bind_int(8, static_cast<std::int64_t>(systems.rev))) {
                return std::unexpected("seed_catalogs: bind systems");
            }
            if (auto r = st->step(); !r) {
                return std::unexpected("seed_catalogs: step systems: " + r.error().message);
            }
        }
    }
    {
        auto st = db.prepare(
            "INSERT INTO emulators(id, family, display, source_type, source_ref, asset_regex, "
            "update_policy, savestate_rule_json, keep_globs) "
            "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9) "
            "ON CONFLICT(id) DO UPDATE SET family=excluded.family, display=excluded.display, "
            "source_type=excluded.source_type, source_ref=excluded.source_ref, "
            "asset_regex=excluded.asset_regex, update_policy=excluded.update_policy, "
            "savestate_rule_json=excluded.savestate_rule_json, keep_globs=excluded.keep_globs");
        if (!st) {
            return std::unexpected("seed_catalogs: prepare emulators: " + st.error().message);
        }
        for (const EmulatorDef& e : emulators.emulators) {
            json::array keep_arr;
            for (const std::string& k : e.keep) {
                keep_arr.emplace_back(k);
            }
            const std::string keep_json = json::serialize(keep_arr);
            if (!st->reset() || !st->bind_text(1, e.id) || !st->bind_text(2, api::to_string(e.family)) ||
                !st->bind_text(3, e.display) || !st->bind_text(4, api::to_string(e.source_type)) ||
                !st->bind_text(5, e.source_ref) || !st->bind_text(6, e.asset_regex) ||
                !st->bind_text(7, api::to_string(e.update_policy)) ||
                !st->bind_text(8, e.savestate_rule_json) || !st->bind_text(9, keep_json)) {
                return std::unexpected("seed_catalogs: bind emulators");
            }
            if (auto r = st->step(); !r) {
                return std::unexpected("seed_catalogs: step emulators: " + r.error().message);
            }
        }
    }
    {
        auto st = db.prepare(
            "INSERT INTO cores(name, display, systems_json, info_display_version) "
            "VALUES(?1, ?2, ?3, '') "
            "ON CONFLICT(name) DO UPDATE SET display=excluded.display, systems_json=excluded.systems_json");
        auto def = db.prepare(
            "INSERT INTO system_defaults(system_id, choice_key, priority) VALUES(?1, ?2, ?3) "
            "ON CONFLICT(system_id, choice_key) DO UPDATE SET priority=excluded.priority");
        if (!st || !def) {
            return std::unexpected("seed_catalogs: prepare cores/defaults");
        }
        std::unordered_map<std::string, int> next_prio;
        // 6b-8b: emulator samodzielny z `plats` systemu przed rdzeniami (priorytet ujemny, rośnie w
        // kolejności katalogu) — ta sama tabela wyboru dla pobierania na serwerze i uruchamiania gry.
        std::unordered_map<std::string, int> emu_prio;
        for (const EmulatorDef& e : emulators.emulators) {
            for (const SystemDef& sys : systems.systems) {
                if (std::ranges::find(e.plats, sys.plat) == e.plats.end()) {
                    continue;
                }
                const auto it = emu_prio.try_emplace(sys.id, -100).first;
                const int prio = it->second++;
                if (!def->reset() || !def->bind_text(1, sys.id) || !def->bind_text(2, "emu:" + e.id) ||
                    !def->bind_int(3, static_cast<std::int64_t>(prio))) {
                    return std::unexpected("seed_catalogs: bind system_defaults");
                }
                if (auto r = def->step(); !r) {
                    return std::unexpected("seed_catalogs: step system_defaults: " + r.error().message);
                }
            }
        }
        auto snapshot = db.prepare("SELECT 1 FROM libretro_snapshot LIMIT 1");
        if (!snapshot) {
            return std::unexpected("seed_catalogs: libretro");
        }
        const auto dynamic = snapshot->step();
        if (!dynamic) {
            return std::unexpected("seed_catalogs: libretro");
        }
        for (const CoreDef& c : emulators.cores) {
            if (*dynamic) {
                break;  // Po pierwszej synchronizacji źródłem listy jest wyłącznie migawka w bazie.
            }
            json::array sys_arr;
            for (const std::string& s : c.systems) {
                sys_arr.emplace_back(s);
            }
            const std::string sys_json = json::serialize(sys_arr);
            if (!st->reset() || !st->bind_text(1, c.name) || !st->bind_text(2, c.display) ||
                !st->bind_text(3, sys_json)) {
                return std::unexpected("seed_catalogs: bind cores");
            }
            if (auto r = st->step(); !r) {
                return std::unexpected("seed_catalogs: step cores: " + r.error().message);
            }
            const std::string choice_key = "core:" + c.name;
            for (const std::string& s : c.systems) {
                const int prio = ++next_prio[s];
                if (!def->reset() || !def->bind_text(1, s) || !def->bind_text(2, choice_key) ||
                    !def->bind_int(3, static_cast<std::int64_t>(prio))) {
                    return std::unexpected("seed_catalogs: bind system_defaults");
                }
                if (auto r = def->step(); !r) {
                    return std::unexpected("seed_catalogs: step system_defaults: " + r.error().message);
                }
            }
        }
    }
    if (auto c = tx->commit(); !c) {
        return std::unexpected("seed_catalogs: commit: " + c.error().message);
    }
    return {};
}

}  // namespace es::srv::emu
