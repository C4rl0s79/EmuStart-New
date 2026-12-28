#include "es/cli/app/batocera_export.hpp"

#include "es/archive/archive_extractor.hpp"
#include "es/cli/app/emu_config.hpp"
#include "es/cli/app/rom_prepare.hpp"
#include "es/cli/infra/package_files.hpp"
#include "es/common/error_text.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <fstream>
#include <regex>
#include <utility>

namespace es::cli::app {

namespace fs = std::filesystem;
namespace json = boost::json;

namespace {

constexpr std::array<std::string_view, 9> kDiscs{"cue", "chd", "ccd", "iso", "gdi",
                                                 "cdi", "rvz", "cso", "mds"};

std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : static_cast<char>(c);
    });
    return s;
}

std::string ext_of(const std::string& path) {
    const std::size_t dot = path.rfind('.');
    return dot == std::string::npos || path.find('/', dot) != std::string::npos ? std::string()
                                                                                : lower(path.substr(dot + 1));
}

bool is_disc(const std::string& path) {
    return std::ranges::contains(kDiscs, std::string_view(ext_of(path)));
}

bool arcade(std::string_view system) {
    return system == "fbneo" || system == "mame" || system == "neogeo";
}

std::optional<std::string> md5_of(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    crypto::Md5 hash;
    std::string part(1U << 20U, char{});
    while (in) {
        in.read(part.data(), static_cast<std::streamsize>(part.size()));
        hash.update(std::string_view(part.data(), static_cast<std::size_t>(in.gcount())));
    }
    return in.bad() || !in.eof() ? std::nullopt : std::optional(crypto::to_hex(hash.finalize()));
}

// Pliki jednej gry w folderze systemu.
struct Placed {
    std::vector<std::string> files;     // względem folderu systemu, jak w pakiecie
    std::optional<std::string> unpack;  // archiwum, którego Batocera nie czyta: folder o jego nazwie
    std::optional<std::string> playlist;
    bool readable = true;
};

Placed placed(const std::string& system, const BatoceraSystem& target,
              const std::vector<std::string>& files) {
    Placed out;
    out.files = files;
    if (arcade(system)) {
        return out;
    }
    const auto reads = [&](const std::string& f) {
        return target.exts.empty() || target.exts.contains(ext_of(f));
    };
    out.readable = std::ranges::any_of(files, reads);
    if (const std::string ext = ext_of(files.front());
        files.size() == 1 && !out.readable && (ext == "zip" || ext == "7z")) {
        out.unpack = files.front().substr(0, files.front().size() - ext.size() - 1);
        out.readable = true;
    }
    std::vector<std::string> discs = disc_entries(files);
    std::erase_if(discs, [](const std::string& f) { return !is_disc(f); });
    if (target.m3u && discs.size() > 1 &&
        std::ranges::none_of(files, [](const std::string& f) { return ext_of(f) == "m3u"; })) {
        static const std::regex kDisc(R"(\s*[(\[](disc|disk|cd)\s*[0-9a-d]+[^)\]]*[)\]])", std::regex::icase);
        const std::string& first = discs.front();
        out.playlist = std::regex_replace(first.substr(0, first.rfind('.')), kDisc, "") + ".m3u";
    }
    return out;
}

// Pobieranie dokończone, dysk albo sieć: dalsze gry skończyłyby się tak samo.
bool stops(ClientErrc code) {
    return code != ClientErrc::protocol && code != ClientErrc::version_gone;
}

ClientError disk_error(std::string text) {
    return ClientError{ClientErrc::disk, std::move(text)};
}

// Pliki systemowe z zainstalowanych pakietów BIOS, pod nazwami, których szuka Batocera.
ClientResult<int> export_bios(PackageInstaller& installer, db::Database& db,
                              const std::set<std::string>& used, const BatoceraSystems& systems,
                              const fs::path& dir) {
    const auto packages = infra::PackageStore(db).installed();
    if (!packages) {
        return std::unexpected(ClientError{ClientErrc::storage, packages.error().message});
    }
    std::map<std::string, fs::path> by_md5;
    std::map<std::string, fs::path> by_name;
    int copied = 0;
    const auto put = [&](const fs::path& from, const std::string& to) -> ClientResult<void> {
        const fs::path dst = dir / "bios" / common::path_of(to);
        std::error_code ec;
        if (!fs::exists(dst, ec)) {
            if (auto r = link_or_copy_rom(from, dst); !r) {
                return std::unexpected(disk_error("plik systemowy " + to + ": " + r.error()));
            }
        }
        ++copied;
        return {};
    };
    const bool sets = std::ranges::any_of(used, arcade);
    for (const infra::PackageRef& p : *packages) {
        if (api::package_kind_of(p.package_id) != api::PackageKind::bios_set) {
            continue;
        }
        const auto pkg = installer.installed(p.package_id);
        if (!pkg) {
            continue;
        }
        for (const manifest::File& f : pkg->second.files) {
            const fs::path file = installer.dir_of(pkg->first) / common::path_of(f.path);
            const auto md5 = md5_of(file);
            if (!md5) {
                continue;
            }
            by_md5.emplace(*md5, file);
            by_name.emplace(lower(f.path.substr(f.path.rfind('/') + 1)), file);
            if (sets && ext_of(f.path) == "zip" &&
                (f.path.starts_with("mame/") || f.path.starts_with("fbneo/"))) {
                if (auto r = put(file, f.path); !r) {
                    return std::unexpected(std::move(r.error()));
                }
            }
        }
    }
    std::set<std::string> done;
    for (const std::string& system : used) {
        for (const BatoceraBios& b : systems.at(system).bios) {
            const fs::path* from = nullptr;
            for (const std::string& md5 : b.md5) {
                if (const auto it = by_md5.find(md5); it != by_md5.end()) {
                    from = &it->second;
                }
            }
            if (b.md5.empty()) {
                const auto it = by_name.find(lower(b.file.substr(b.file.rfind('/') + 1)));
                from = it != by_name.end() ? &it->second : nullptr;
            }
            if (from != nullptr && done.insert(b.file).second) {
                if (auto r = put(*from, b.file); !r) {
                    return std::unexpected(std::move(r.error()));
                }
            }
        }
    }
    return copied;
}

}  // namespace

std::optional<BatoceraSystems> parse_batocera(std::string_view text) {
    boost::system::error_code ec;
    const json::value root = json::parse(text, ec);
    const auto* list = !ec && root.is_object() ? root.as_object().if_contains("systems") : nullptr;
    if (list == nullptr || !list->is_array()) {
        return std::nullopt;
    }
    const auto word = [](const json::object& o, std::string_view key) {
        const auto* v = o.if_contains(key);
        return v != nullptr && v->is_string() ? std::string(v->as_string()) : std::string();
    };
    BatoceraSystems out;
    for (const json::value& v : list->as_array()) {
        if (!v.is_object()) {
            return std::nullopt;
        }
        const json::object& o = v.as_object();
        BatoceraSystem s;
        s.folder = word(o, "folder");
        s.m3u = o.contains("m3u");
        const std::string exts = word(o, "exts");
        for (std::size_t at = 0; at < exts.size();) {
            const std::size_t end = std::min(exts.find(' ', at), exts.size());
            s.exts.insert(exts.substr(at, end - at));
            at = end + 1;
        }
        if (const auto* bios = o.if_contains("bios"); bios != nullptr && bios->is_array()) {
            for (const json::value& b : bios->as_array()) {
                if (!b.is_object()) {
                    return std::nullopt;
                }
                BatoceraBios one{word(b.as_object(), "file"), {}};
                if (const auto* md5 = b.as_object().if_contains("md5"); md5 != nullptr && md5->is_array()) {
                    for (const json::value& m : md5->as_array()) {
                        one.md5.emplace_back(m.is_string() ? std::string_view(m.as_string())
                                                           : std::string_view());
                    }
                }
                if (common::safe_rel(one.file) != one.file) {
                    return std::nullopt;
                }
                s.bios.push_back(std::move(one));
            }
        }
        if (s.folder.empty() || common::safe_rel(s.folder) != s.folder) {
            return std::nullopt;
        }
        out.insert_or_assign(word(o, "id"), std::move(s));
    }
    return out;
}

ClientResult<ExportPlan> plan_export(Session& session, const std::vector<std::string>& ids,
                                     const std::function<bool()>& cancel) {
    ExportPlan plan;
    for (const std::string& id : ids) {
        if (cancel && cancel()) {
            return std::unexpected(ClientError{ClientErrc::cancelled, "Anulowano"});
        }
        if (!id.starts_with("emu:")) {
            ++plan.skipped;
            continue;
        }
        auto res = session.send(
            net::Request{boost::beast::http::verb::get, "/api/v1/games/" + id, {}, std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() != 200 && res->result_int() != 404) {
            return std::unexpected(ClientError{ClientErrc::protocol, "szczegóły gry: serwer odpowiedział " +
                                                                         std::to_string(res->result_int())});
        }
        const auto game = api::parse_game_details(res->result_int() == 200 ? res->body() : std::string());
        if (!game || game->variants.empty()) {
            ++plan.skipped;
            continue;
        }
        const auto chosen = std::ranges::find_if(game->variants, [&](const api::RomVariant& v) {
            return game->variant_choice && v.id == *game->variant_choice;
        });
        const api::RomVariant& v = chosen != game->variants.end() ? *chosen : game->variants.front();
        plan.games.push_back({game->title, v.system_id ? *v.system_id : game->system_id.value_or(""),
                              v.package, static_cast<std::uint64_t>(std::max<std::int64_t>(v.size, 0))});
    }
    return plan;
}

ClientResult<ExportResult> run_export(PackageInstaller& installer, RuntimeProvisioner& provisioner,
                                      db::Database& db, const ExportPlan& plan,
                                      const BatoceraSystems& systems, const fs::path& dir,
                                      const fs::path& extractor, const InstallOptions& options) {
    const fs::path staging = dir / ".pobieranie";
    ExportResult out;
    std::set<std::string> used;
    std::error_code ec;
    std::uint64_t before = 0;
    std::uint64_t total = 0;
    for (const ExportGame& g : plan.games) {
        total += g.size;
    }

    const auto one = [&](const ExportGame& g) -> ClientResult<void> {
        auto own = installer.installed(g.package);
        if (own) {  // ten sam numer pakietu mógł przyjść z innego serwera
            if (auto origin = provisioner.check_origin(g.package); !origin) {
                own = std::unexpected(std::move(origin.error()));
            }
        }
        std::vector<std::string> files;
        std::map<std::string, std::uint64_t> sizes;
        const auto list = [&](const std::vector<manifest::File>& from) {
            for (const manifest::File& f : from) {
                files.push_back(f.path);
                sizes[f.path] = f.size;
            }
        };
        if (own) {
            list(own->second.files);
        } else {
            const auto listed = installer.rom_files(g.package, options);
            if (!listed) {
                return std::unexpected(listed.error());
            }
            list(*listed);
        }
        if (files.empty()) {
            return std::unexpected(ClientError{ClientErrc::protocol, "gra nie ma plików"});
        }
        const bool cd = g.system == "pcengine" && std::ranges::any_of(files, is_disc);
        const std::string system = cd ? "pcenginecd" : g.system;
        const auto target = systems.find(system);
        if (target == systems.end()) {
            return std::unexpected(ClientError{ClientErrc::protocol, "Batocera nie ma tego systemu"});
        }
        used.insert(system);
        const fs::path roms = dir / "roms" / common::path_of(target->second.folder);
        const Placed p = placed(system, target->second, files);
        out.unreadable += p.readable ? 0 : 1;

        bool ready = true;
        for (const std::string& f : files) {
            const fs::path dst = roms / common::path_of(f);
            const auto size = fs::exists(dst, ec) ? infra::size_of(dst) : std::nullopt;
            if (size && *size != sizes[f] && !p.unpack) {
                return std::unexpected(
                    ClientError{ClientErrc::protocol, "w eksporcie jest już inny plik o nazwie " + f});
            }
            ready = ready && size.has_value();
        }
        if (p.unpack) {
            ready = fs::exists(roms / common::path_of(*p.unpack), ec);
        }
        if (!ready) {
            fs::path from;
            if (own) {
                from = installer.dir_of(own->first);
            } else {
                InstallOptions part = options;
                part.progress = [&](std::uint64_t done, std::uint64_t) {
                    if (options.progress) {
                        options.progress(before + done, total);
                    }
                };
                auto fetched = installer.fetch_rom(g.package, staging, part);
                if (!fetched) {
                    return std::unexpected(std::move(fetched.error()));
                }
                from = std::move(*fetched);
            }
            if (p.unpack) {
                const fs::path work = staging / "rozpakowane";
                fs::remove_all(work, ec);
                fs::create_directories(work, ec);
                archive::ExtractLimits limits;
                limits.max_bytes = 128ULL << 30U;
                limits.max_ratio = 2000;
                limits.timeout = std::chrono::minutes(30);
                if (auto r = archive::ArchiveExtractor(extractor).extract(
                        from / common::path_of(files.front()), work, limits);
                    !r) {
                    return std::unexpected(
                        ClientError{ClientErrc::protocol, "rozpakowanie gry: " + r.error()});
                }
                const fs::path dst = roms / common::path_of(*p.unpack);
                fs::create_directories(dst.parent_path(), ec);
                fs::rename(work, dst, ec);
                if (ec) {
                    return std::unexpected(disk_error("folder eksportu: " + common::error_text(ec)));
                }
            } else {
                for (const std::string& f : files) {
                    const fs::path dst = roms / common::path_of(f);
                    if (fs::exists(dst, ec)) {
                        continue;
                    }
                    if (!own) {
                        fs::create_directories(dst.parent_path(), ec);
                        fs::rename(from / common::path_of(f), dst, ec);
                        if (ec) {
                            return std::unexpected(disk_error("folder eksportu: " + common::error_text(ec)));
                        }
                    } else if (auto r = link_or_copy_rom(from / common::path_of(f), dst); !r) {
                        return std::unexpected(disk_error("folder eksportu: " + r.error()));
                    }
                }
            }
            if (!own) {
                fs::remove_all(from, ec);
            }
        }
        if (p.playlist) {
            std::vector<fs::path> discs;
            for (const std::string& f : disc_entries(files)) {
                if (is_disc(f)) {
                    discs.push_back(roms / common::path_of(f));
                }
            }
            if (auto r = write_m3u_playlist(roms / common::path_of(*p.playlist), discs); !r) {
                return std::unexpected(disk_error("lista płyt: " + r.error()));
            }
        }
        return {};
    };

    for (const ExportGame& g : plan.games) {
        if (options.cancel && options.cancel()) {
            fs::remove_all(staging, ec);
            return std::unexpected(ClientError{ClientErrc::cancelled, "Anulowano"});
        }
        if (options.pause && options.pause()) {
            return std::unexpected(ClientError{ClientErrc::paused, "Wstrzymano"});
        }
        if (options.stage) {
            options.stage(g.title);
        }
        if (auto r = one(g); r) {
            ++out.games;
        } else if (stops(r.error().code)) {
            if (r.error().code == ClientErrc::cancelled) {
                fs::remove_all(staging, ec);
            }
            return std::unexpected(std::move(r.error()));
        } else {
            ++out.failed;
            if (out.first_error.empty()) {
                out.first_error = g.title + ": " + r.error().message;
            }
        }
        before += g.size;
        if (options.progress) {
            options.progress(before, total);
        }
    }
    if (options.stage) {
        options.stage("Pliki systemowe");
    }
    auto bios = export_bios(installer, db, used, systems, dir);
    if (!bios) {
        return std::unexpected(std::move(bios.error()));
    }
    out.bios = *bios;
    fs::remove_all(staging, ec);
    return out;
}

}  // namespace es::cli::app
