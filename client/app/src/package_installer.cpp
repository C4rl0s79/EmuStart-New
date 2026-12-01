#include "es/cli/app/package_installer.hpp"

#include "es/cli/infra/package_files.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/inflate.hpp"

#include <boost/beast/http/verb.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <system_error>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace mf = es::manifest;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

std::unexpected<ClientError> from_db(const db::DbError& e) {
    return fail(ClientErrc::storage, "baza klienta: " + e.message);
}

std::unexpected<ClientError> from_manifest(const mf::ManifestError& e, const std::string& what) {
    return fail(ClientErrc::protocol, what + ": " + std::string(mf::to_string(e.code)));
}

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

// GET z oczekiwanym 200; inny status to odpowiedź spoza kontraktu (410/404 obsłuży aktualizacja, 4d).
ClientResult<std::string> get(Session& session, std::string target) {
    auto res = session.send(net::Request{boost::beast::http::verb::get, std::move(target), {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return fail(ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int()));
    }
    return std::move(res->body());
}

std::span<const std::uint8_t> as_u8(const std::string& s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};  // NOLINT: bajty odpowiedzi
}

// Katalog pakietu względem <root>: tylko względny, bez `..` (ADR 0014).
bool safe_rel_dir(const std::string& rel) {
    const fs::path p(rel);
    if (rel.empty() || p.is_absolute() || p.has_root_name() || p.has_root_directory()) {
        return false;
    }
    return std::ranges::none_of(p, [](const fs::path& seg) { return seg == ".." || seg == "."; });
}

std::string selection_json(const mf::Selection& s) {
    boost::json::object o;
    o["languages"] = boost::json::value_from(s.languages);
    o["primary_language"] = s.primary_language;
    o["dlcs"] = boost::json::value_from(s.dlcs);
    return boost::json::serialize(o);
}

fs::path file_in(const fs::path& dir, const std::string& rel) {
    return dir / fs::path(std::u8string(rel.begin(), rel.end())).make_preferred();
}

fs::path part_of(const fs::path& target) {
    auto p = target;
    p += ".es-part";
    return p;
}

}  // namespace

ClientResult<void> PackageInstaller::install(const std::string& package_id, const std::string& rel_dir,
                                             const mf::Selection& selection, const InstallOptions& options) {
    if (!safe_rel_dir(rel_dir)) {
        return fail(ClientErrc::protocol, "katalog pakietu musi być względny wobec <root>, bez ..");
    }
    // 1. Indeks: ETag = SHA-256 treści; musi należeć do żądanego pakietu (T-41).
    auto index_body = get(*session_, "/api/v1/packages/" + package_id + "/index");
    if (!index_body) {
        return std::unexpected(std::move(index_body.error()));
    }
    const auto index_sha = crypto::sha256(*index_body);
    const std::string index_hex = crypto::to_hex(index_sha);
    auto index = mf::parse_index(*index_body);
    if (!index) {
        return from_manifest(index.error(), "indeks pakietu");
    }
    if (auto own = mf::check_index_package(*index, package_id); !own) {
        return from_manifest(own.error(), "indeks innego pakietu");
    }

    // 2. Manifesty wybranych jednostek, każdy sprawdzony względem wpisu indeksu (R3-02).
    std::vector<std::pair<mf::IndexUnit, mf::EsManifest>> units;
    for (const mf::IndexUnit& u : mf::select_units(*index, selection)) {
        auto body = get(*session_, "/api/v1/manifests/" + crypto::to_hex(u.manifest));
        if (!body) {
            return std::unexpected(std::move(body.error()));
        }
        auto m = mf::check_manifest_for_unit(*index, u.key, *body);
        if (!m) {
            return from_manifest(m.error(), "manifest jednostki " + u.key);
        }
        units.emplace_back(u, std::move(*m));
    }
    auto merged = mf::merge_units(*index, selection, units);
    if (!merged) {
        return from_manifest(merged.error(), "scalanie jednostek");
    }
    const std::string mbytes = mf::serialize(*merged);
    const auto msha = mf::document_hash(mbytes);
    if (auto saved = infra::save_manifest(root_.data(), crypto::to_hex(msha), mbytes); !saved) {
        return fail(ClientErrc::disk, saved.error());
    }

    // 3. Plan i zadanie (to samo zadanie przy wznowieniu z tym samym indeksem).
    const mf::Plan plan = mf::diff(mf::EsManifest{}, *merged);
    const infra::InstalledPackage record{package_id,  std::string(api::to_string(index->package_kind)),
                                         rel_dir,     index_sha,
                                         msha,        selection_json(selection),
                                         "installing"};
    auto job = store_.begin(record, static_cast<std::int64_t>(merged->size), now_ms());
    if (!job) {
        return from_db(job.error());
    }
    auto done = store_.done_files(*job);
    if (!done) {
        return from_db(done.error());
    }
    const fs::path dir = root_.root / fs::path(rel_dir).make_preferred();

    // Pliki gotowe z poprzedniego przebiegu sprawdzane z treści (T-39); reszta liczy się do miejsca (T-44).
    std::uint64_t needed = 0;
    std::vector<bool> skip(plan.add.size(), false);
    for (std::size_t i = 0; i < plan.add.size(); ++i) {
        const mf::File& f = plan.add[i].target;
        if (done->contains(static_cast<std::int64_t>(i))) {
            const auto sha = infra::sha256_file(file_in(dir, f.path));
            skip[i] = sha && *sha == f.sha256;
        }
        if (!skip[i]) {
            needed += f.size;
        }
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    const auto space = fs::space(root_.root, ec);
    if (!ec && space.available < needed + needed / 20U) {
        return fail(ClientErrc::no_space, "za mało miejsca: potrzeba " +
                                              std::to_string(needed + needed / 20U) + " B, wolne " +
                                              std::to_string(space.available) + " B");
    }

    const auto cancel_all = [&]() -> ClientResult<void> {
        for (const mf::FilePlan& fp : plan.add) {  // tylko pliki z planu (§6.1 pkt 8)
            fs::remove(part_of(file_in(dir, fp.target.path)), ec);
            fs::remove(file_in(dir, fp.target.path), ec);
        }
        if (auto r = store_.remove(package_id); !r) {
            return from_db(r.error());
        }
        return fail(ClientErrc::cancelled, "instalacja anulowana");
    };

    // 4. Chunki z serwera → `.es-part` pod offsetem → SHA-256 pliku → nazwa docelowa.
    std::string chunks_url = "/api/v1/packages/";
    chunks_url.append(package_id).append("/v/").append(index_hex).append("/chunks/");
    std::uint64_t bytes_done = 0;
    for (std::size_t i = 0; i < plan.add.size(); ++i) {
        const mf::FilePlan& fp = plan.add[i];
        const fs::path target = file_in(dir, fp.target.path);
        if (skip[i]) {
            bytes_done += fp.target.size;
            continue;
        }
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
            return fail(ClientErrc::disk, "katalog " + fp.target.path + ": " + ec.message());
        }
        const fs::path part = part_of(target);
        fs::remove(part, ec);  // niedokończony plik z przerwanego przebiegu zaczyna się od zera
        auto out = infra::OffsetFile::create(part);
        if (!out) {
            return fail(ClientErrc::disk, out.error());
        }
        for (const mf::ChunkPlan& cp : fp.chunks) {
            if (options.cancel && options.cancel()) {
                {
                    const infra::OffsetFile closing = std::move(*out);
                }  // uchwyt zamknięty przed usunięciem
                return cancel_all();
            }
            if (options.pause && options.pause()) {
                return fail(ClientErrc::paused, "instalacja wstrzymana");
            }
            // shortcut: chunk powtórzony w kilku plikach pobierany za każdym razem; ponowne użycie przy
            // diffie aktualizacji (4d).
            auto stored = get(*session_, chunks_url + crypto::to_hex(cp.chunk.sha256));
            if (!stored) {
                return std::unexpected(std::move(stored.error()));
            }
            auto data = mf::verify_chunk(cp.chunk, as_u8(*stored));
            if (!data) {
                return from_manifest(data.error(), "chunk pliku " + fp.target.path);
            }
            if (auto w = out->write_at(cp.chunk.offset, *data); !w) {
                return fail(ClientErrc::disk, w.error());
            }
            bytes_done += cp.chunk.size;
            if (options.progress) {
                options.progress(bytes_done, merged->size);
            }
        }
        if (auto fin = out->finish(fp.target.size); !fin) {
            return fail(ClientErrc::disk, fin.error());
        }
        const auto sha = infra::sha256_file(part);
        if (!sha || *sha != fp.target.sha256) {
            return fail(ClientErrc::protocol, "plik " + fp.target.path + " ma inną treść niż w manifeście");
        }
        fs::rename(part, target, ec);
        if (ec) {
            return fail(ClientErrc::disk, "zmiana nazwy " + fp.target.path + ": " + ec.message());
        }
        if (auto r = store_.file_done(*job, static_cast<std::int64_t>(i), fp.target.path); !r) {
            return from_db(r.error());
        }
    }
    if (auto r = store_.finish(package_id, *job, now_ms()); !r) {
        return from_db(r.error());
    }
    return {};
}

namespace {

ClientResult<std::pair<infra::InstalledPackage, mf::EsManifest>> installed(infra::PackageStore& store,
                                                                           const infra::ClientRoot& root,
                                                                           const std::string& package_id) {
    auto found = store.find(package_id);
    if (!found) {
        return from_db(found.error());
    }
    if (!*found) {
        return fail(ClientErrc::protocol, "pakiet " + package_id + " nie jest zainstalowany");
    }
    auto bytes = infra::load_manifest(root.data(), crypto::to_hex((*found)->manifest_sha256));
    if (!bytes) {
        return fail(ClientErrc::disk, bytes.error());
    }
    auto m = mf::parse_manifest(*bytes);
    if (!m) {
        return from_manifest(m.error(), "manifest instalacji");
    }
    return std::pair{std::move(**found), std::move(*m)};
}

}  // namespace

ClientResult<std::vector<std::string>> PackageInstaller::verify(const std::string& package_id) {
    auto pkg = installed(store_, root_, package_id);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    const fs::path dir = root_.root / fs::path(pkg->first.rel_dir).make_preferred();
    std::vector<std::string> bad;
    for (const mf::File& f : pkg->second.files) {
        if (f.has_flag(api::FileFlag::keep)) {
            continue;  // konfiguracja użytkownika może się różnić
        }
        const auto sha = infra::sha256_file(file_in(dir, f.path));
        if (!sha || *sha != f.sha256) {
            bad.push_back(f.path);
        }
    }
    return bad;
}

ClientResult<void> PackageInstaller::uninstall(const std::string& package_id) {
    auto pkg = installed(store_, root_, package_id);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    const fs::path dir = root_.root / fs::path(pkg->first.rel_dir).make_preferred();
    std::vector<fs::path> parents;
    std::error_code ec;
    for (const mf::File& f : pkg->second.files) {
        const fs::path target = file_in(dir, f.path);
        parents.push_back(target.parent_path());
        if (f.has_flag(api::FileFlag::keep)) {
            continue;
        }
        fs::remove(target, ec);
        if (ec) {
            return fail(ClientErrc::disk, "usuwanie " + f.path + ": " + ec.message());
        }
        fs::remove(part_of(target), ec);
    }
    // Puste katalogi od najgłębszych; niepuste (np. pliki `keep`, zapisy gry) zostają.
    parents.push_back(dir);
    std::ranges::sort(parents, [](const fs::path& a, const fs::path& b) {
        return std::distance(a.begin(), a.end()) > std::distance(b.begin(), b.end());
    });
    for (const fs::path& p : parents) {
        for (fs::path cur = p; cur.native().size() >= dir.native().size(); cur = cur.parent_path()) {
            if (!fs::remove(cur, ec)) {  // niepusty katalog nie jest usuwany
                break;
            }
        }
    }
    if (auto r = store_.remove(package_id); !r) {
        return from_db(r.error());
    }
    return {};
}

}  // namespace es::cli::app
