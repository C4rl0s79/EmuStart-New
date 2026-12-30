#include "es/cli/app/package_installer.hpp"

#include "es/api/dto.hpp"
#include "es/cli/app/emu_config.hpp"
#include "es/cli/app/gog_script.hpp"
#include "es/cli/infra/package_files.hpp"
#include "es/cli/infra/process.hpp"
#include "es/common/error_text.hpp"
#include "es/common/file_ops.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/manifest/canonical.hpp"
#include "es/manifest/inflate.hpp"

#include <boost/beast/http/verb.hpp>
#include <boost/json.hpp>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <system_error>
#include <thread>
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

// Żądanie z oczekiwanym 200; 410 = wersja wycofana (nowy indeks i plan), reszta poza kontraktem.
ClientResult<std::string> call(Session& session, boost::beast::http::verb verb, std::string target,
                               std::string body = {}) {
    auto res = session.send(net::Request{verb, std::move(target), std::move(body), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() == 410) {
        return fail(ClientErrc::version_gone, "wersja pakietu wycofana");
    }
    if (res->result_int() != 200) {
        return fail(ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int()));
    }
    return std::move(res->body());
}

ClientResult<std::string> get(Session& session, std::string target) {
    return call(session, boost::beast::http::verb::get, std::move(target));
}

std::span<const std::uint8_t> as_u8(const std::string& s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};  // NOLINT: bajty odpowiedzi
}

#ifdef _WIN32
constexpr std::size_t kDriveLetter = 2;  // „D:”; dłuższa nazwa to udział sieciowy
#else
constexpr std::size_t kDriveLetter = 0;
#endif

// Względem <root> albo bezwzględny na dysku lokalnym (folder z ustawień, 6b-18), zawsze bez `..`.
bool safe_dir(const std::string& dir) {
    const fs::path p = common::path_of(dir);
    if (dir.empty() || (!p.is_absolute() && (p.has_root_name() || p.has_root_directory())) ||
        (p.is_absolute() && (p.root_name().native().size() != kDriveLetter || !p.has_relative_path()))) {
        return false;
    }
    return std::ranges::none_of(p, [](const fs::path& seg) { return seg == ".." || seg == "."; });
}

std::string selection_json(const mf::Selection& s) {
    boost::json::object o;
    o["languages"] = boost::json::value_from(s.languages);
    o["primary_language"] = s.primary_language;
    o["dlcs"] = boost::json::value_from(s.dlcs);
    o["skipped_files"] = boost::json::value_from(s.skipped_files);
    return boost::json::serialize(o);
}

// Zapis z `selection_json` (dane klienta); uszkodzony → pusty wybór (jak pierwsza instalacja bez języków i
// DLC).
mf::Selection selection_of(const std::string& text) {
    mf::Selection s;
    boost::system::error_code ec;
    const auto v = boost::json::parse(text, ec);
    if (ec || !v.is_object()) {
        return s;
    }
    const auto& o = v.as_object();
    const auto strings = [&](const char* key) {
        std::vector<std::string> out;
        if (const auto* a = o.if_contains(key); a != nullptr && a->is_array()) {
            for (const auto& x : a->as_array()) {
                if (x.is_string()) {
                    out.emplace_back(x.as_string());
                }
            }
        }
        return out;
    };
    s.languages = strings("languages");
    s.dlcs = strings("dlcs");
    s.skipped_files = strings("skipped_files");
    if (const auto* p = o.if_contains("primary_language"); p != nullptr && p->is_string()) {
        s.primary_language = std::string(p->as_string());
    }
    return s;
}

fs::path file_in(const fs::path& dir, const std::string& rel) {
    return dir / common::path_of(rel).make_preferred();
}

// R4-07 (T-38): żaden istniejący składnik ścieżki `p` — od katalogu gier (rodzic `dir`) przez katalog gry do
// samego pliku — nie jest punktem ponownej analizy (junction, dowiązanie). Wołane tuż przed każdą operacją na
// pliku gry, bo junction może założyć sama gra między instalacją a aktualizacją.
ClientResult<void> no_reparse(const fs::path& dir, const fs::path& p) {
    const fs::path base = dir.parent_path();
    const fs::path rel = p.lexically_relative(base);
    if (rel.empty() || *rel.begin() == "..") {
        return fail(ClientErrc::disk, "ścieżka poza katalogiem gier");
    }
    fs::path cur = base;
    for (const fs::path& part : rel) {
        cur /= part;
        if (common::is_link(cur)) {
            return fail(ClientErrc::disk, "punkt ponownej analizy (junction, dowiązanie) w ścieżce gry");
        }
    }
    return {};
}

// SHA-256 pliku gry; plik za punktem ponownej analizy liczy się jak brak pliku.
std::optional<crypto::Sha256Digest> game_file_sha(const fs::path& dir, const fs::path& file,
                                                  const std::function<bool(std::uint64_t)>& step) {
    if (!no_reparse(dir, file)) {
        return std::nullopt;
    }
    auto sha = infra::sha256_file(file, step);
    return sha ? std::optional(*sha) : std::nullopt;
}

// Sprawdzanie plików na dysku: postęp w bajtach i przerwanie także w środku dużego pliku.
class FileCheck {
public:
    FileCheck(const InstallOptions& options, std::uint64_t total) : options_(&options), total_(total) {}

    // Czy plik ma treść z manifestu. Po przerwaniu `false` i ustawione `stopped`.
    bool matches(const fs::path& dir, const mf::File& f) {
        const std::uint64_t end = done_ + f.size;
        const auto sha = game_file_sha(dir, file_in(dir, f.path), [&](std::uint64_t bytes) {
            if (options_->cancel && options_->cancel()) {
                stopped = ClientError{ClientErrc::cancelled, "przerwane na żądanie"};
            } else if (options_->pause && options_->pause()) {
                stopped = ClientError{ClientErrc::paused, "wstrzymane"};
            }
            report(std::min(done_ + bytes, end));
            return !stopped;
        });
        if (!stopped) {
            report(end);  // brakujący albo krótszy plik też jest już sprawdzony
        }
        return !stopped && sha && *sha == f.sha256;
    }

    std::optional<ClientError> stopped;

private:
    void report(std::uint64_t done) {
        done_ = done;
        if (options_->progress) {
            options_->progress(done_, total_);
        }
    }

    const InstallOptions* options_;
    std::uint64_t done_ = 0;
    std::uint64_t total_ = 0;
};

fs::path with_suffix(const fs::path& target, const char* suffix) {
    auto p = target;
    p += suffix;
    return p;
}

// Bieżąca wersja pakietu: indeks (T-41), wybrane jednostki (R3-02), manifest M′ zapisany w <root>/data.
struct Resolved {
    std::vector<std::string> versions;  // direct ROM only, in server order
    mf::EsIndex index;
    crypto::Sha256Digest index_sha{};
    std::string chunks_url;  // `/api/v1/packages/{pkg}/v/{index}/chunks/`
    mf::EsManifest manifest;
    crypto::Sha256Digest manifest_sha{};
};

constexpr const char* kBadListing = "Serwer podał nieprawidłową listę plików gry.";

// Odmowa serwera przy plikach gry: powód z odpowiedzi, a bez niego kod.
std::unexpected<ClientError> rom_refused(const net::Response& res) {
    const auto p = api::parse_problem(res.body());
    return fail(ClientErrc::protocol,
                "Pliki gry: " + (p && p->detail ? *p->detail
                                                : "serwer odpowiedział " + std::to_string(res.result_int())));
}

// A ROM listing contains only file metadata. Reuse the installer's local file bookkeeping,
// but never parse it as a GOG manifest or request units/chunks.
ClientResult<Resolved> direct_listing(const boost::json::object& obj, const std::string& package) {
    const auto* id = obj.if_contains("rom");
    const auto* files = obj.if_contains("files");
    if (!id || !id->is_string() || id->as_string() != std::string_view(package) || !files ||
        !files->is_array() || files->as_array().empty()) {
        return fail(ClientErrc::protocol, kBadListing);
    }
    Resolved r;
    r.index.package_kind = api::PackageKind::rom;
    r.index.install_dir = package.substr(4);
    std::set<std::string> names;
    crypto::Sha256 snapshot;
    snapshot.update(package);
    for (const auto& entry : files->as_array()) {
        if (!entry.is_object()) {
            return fail(ClientErrc::protocol, kBadListing);
        }
        const auto& row = entry.as_object();
        const auto* path = row.if_contains("path");
        const auto* size = row.if_contains("size");
        const auto* version = row.if_contains("version");
        const auto* sha = row.if_contains("sha256");
        if (!path || !path->is_string() || !size || !size->is_int64() || size->as_int64() < 0 || !version ||
            !version->is_string() || version->as_string().size() != 80 ||
            !crypto::from_hex(version->as_string()) || !sha || !sha->is_string()) {
            return fail(ClientErrc::protocol, kBadListing);
        }
        mf::File f;
        f.path = path->as_string();
        const auto safe = common::safe_rel(f.path);
        const auto key = mf::fold_path(f.path);
        if (!safe || *safe != f.path || !key || !names.insert(*key).second ||
            !names.insert(*key + ".es-part").second || !names.insert(*key + ".es-new").second) {
            return fail(ClientErrc::protocol, kBadListing);
        }
        f.size = static_cast<std::uint64_t>(size->as_int64());
        if (f.size > static_cast<std::uint64_t>(INT64_MAX) - r.manifest.size) {
            return fail(ClientErrc::protocol, kBadListing);
        }
        if (!sha->as_string().empty()) {
            auto digest = crypto::sha256_from_hex(sha->as_string());
            if (!digest) {
                return fail(ClientErrc::protocol, kBadListing);
            }
            f.sha256 = *digest;
        }
        r.versions.emplace_back(version->as_string());
        snapshot.update(r.versions.back());
        r.manifest.size += f.size;
        r.manifest.files.push_back(std::move(f));
    }
    for (const auto& name : names) {
        for (auto pos = name.find('/'); pos != std::string::npos; pos = name.find('/', pos + 1)) {
            if (names.contains(name.substr(0, pos))) {
                return fail(ClientErrc::protocol, kBadListing);
            }
        }
    }
    r.index_sha = snapshot.finalize();
    return r;
}

ClientResult<mf::EsIndex> fetch_index(Session& session, const std::string& package_id) {
    auto body = get(session, "/api/v1/packages/" + package_id + "/index");
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    auto index = mf::parse_index(*body);
    if (!index) {
        return from_manifest(index.error(), "indeks pakietu");
    }
    if (auto own = mf::check_index_package(*index, package_id); !own) {
        return from_manifest(own.error(), "indeks innego pakietu");
    }
    return std::move(*index);
}

// An older server ignores the query and may return 202 before serving its legacy index.
ClientResult<std::string> rom_listing(Session& session, const std::string& package,
                                      const InstallOptions& options) {
    bool announced = false;
    for (;;) {
        auto res = session.send(net::Request{boost::beast::http::verb::get,
                                             "/api/v1/packages/" + package + "/index?rom=files",
                                             {},
                                             std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() == 200) {
            if (announced && options.stage) {
                options.stage("Instalacja");
            }
            return std::move(res->body());
        }
        if (res->result_int() != 202) {
            return rom_refused(*res);
        }
        if (!announced && options.stage) {
            options.stage("Serwer przygotowuje pliki gry");
            announced = true;
        }
        for (int i = 0; i < 20; ++i) {
            if (options.cancel && options.cancel()) {
                return fail(ClientErrc::cancelled, "Anulowano");
            }
            if (options.pause && options.pause()) {
                return fail(ClientErrc::paused, "Wstrzymano");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

ClientResult<Resolved> resolve(Session& session, const infra::ClientRoot& root, const std::string& package_id,
                               const mf::Selection& selection, const InstallOptions& options = {}) {
    const bool rom = package_id.starts_with("rom:");
    auto index_body = rom ? rom_listing(session, package_id, options)
                          : get(session, "/api/v1/packages/" + package_id + "/index");
    if (!index_body) {
        return std::unexpected(std::move(index_body.error()));
    }
    if (rom) {
        boost::system::error_code ec;
        const auto body = boost::json::parse(*index_body, ec);
        if (!ec && body.is_object() && body.as_object().contains("rom")) {
            return direct_listing(body.as_object(), package_id);
        }
    }
    Resolved r;
    r.index_sha = crypto::sha256(*index_body);
    auto index = mf::parse_index(*index_body);
    if (!index) {
        return from_manifest(index.error(), "indeks pakietu");
    }
    if (auto own = mf::check_index_package(*index, package_id); !own) {
        return from_manifest(own.error(), "indeks innego pakietu");
    }
    r.index = std::move(*index);
    std::vector<std::pair<mf::IndexUnit, mf::EsManifest>> units;
    for (const mf::IndexUnit& u : mf::select_units(r.index, selection)) {
        auto body = get(session, "/api/v1/manifests/" + crypto::to_hex(u.manifest));
        if (!body) {
            return std::unexpected(std::move(body.error()));
        }
        auto m = mf::check_manifest_for_unit(r.index, u.key, *body);
        if (!m) {
            return from_manifest(m.error(), "manifest jednostki " + u.key);
        }
        units.emplace_back(u, std::move(*m));
    }
    auto merged = mf::merge_units(r.index, selection, units);
    if (!merged) {
        return from_manifest(merged.error(), "scalanie jednostek");
    }
    // Pliki wsparcia GOG (`support`) obok gry w `__support/` — tam wskazuje `{supportDir}` skryptu (ADR
    // 0010). Wyjątek jak w Galaxy: `app/<ścieżka>` należy do katalogu gry (np. pełny `beneath.ini` ScummVM),
    // chyba że zwykły plik pakietu ma tę samą ścieżkę.
    if (std::ranges::any_of(merged->files,
                            [](const mf::File& f) { return f.has_flag(api::FileFlag::support); })) {
        std::vector<mf::File> files = std::move(merged->files);
        std::set<std::string> regular;
        for (const mf::File& f : files) {
            if (!f.has_flag(api::FileFlag::support)) {
                if (auto k = mf::fold_path(f.path)) {
                    regular.insert(*k);
                }
            }
        }
        for (mf::File& f : files) {
            if (!f.has_flag(api::FileFlag::support)) {
                continue;
            }
            const auto folded = mf::fold_path(f.path);
            if (folded && folded->starts_with("app/") && !regular.contains(folded->substr(4))) {
                f.path = f.path.substr(4);
            } else {
                f.path = std::string(kSupportDir) + "/" + f.path;
            }
        }
        auto moved = mf::make_manifest(merged->unit, std::move(files));
        if (!moved) {
            return from_manifest(moved.error(), "pliki wsparcia");
        }
        merged = std::move(*moved);
    }
    // Pliki pominięte przez gracza (np. extras ze starą wersją gry): ta sama reguła dla instalacji,
    // aktualizacji i zmiany wyboru.
    if (!selection.skipped_files.empty()) {
        std::set<std::string> skip;
        for (const std::string& path : selection.skipped_files) {
            if (auto k = mf::fold_path(path)) {
                skip.insert(*k);
            }
        }
        std::vector<mf::File> files = std::move(merged->files);
        std::erase_if(files, [&](const mf::File& f) {
            const auto k = mf::fold_path(f.path);
            return k && skip.contains(*k);
        });
        auto kept = mf::make_manifest(merged->unit, std::move(files));
        if (!kept) {
            return from_manifest(kept.error(), "wybór plików");
        }
        merged = std::move(*kept);
    }
    r.manifest = std::move(*merged);
    const std::string mbytes = mf::serialize(r.manifest);
    r.manifest_sha = mf::document_hash(mbytes);
    if (auto saved = infra::save_manifest(root.data(), crypto::to_hex(r.manifest_sha), mbytes); !saved) {
        return fail(ClientErrc::disk, saved.error());
    }
    r.chunks_url = "/api/v1/packages/";
    r.chunks_url.append(package_id).append("/v/").append(crypto::to_hex(r.index_sha)).append("/chunks/");
    return r;
}

// Chunk z lokalnego pliku (aktualizacja): tylko gdy jego bajty mają oczekiwany SHA-256 (użytkownik mógł plik
// zmienić); inaczej nullopt i chunk idzie z serwera.
std::optional<std::vector<std::uint8_t>> local_chunk(const fs::path& dir, const mf::Chunk& chunk,
                                                     const mf::LocalSource& local) {
    std::ifstream in(file_in(dir, local.path), std::ios::binary);
    std::vector<std::uint8_t> buf(chunk.size);
    in.seekg(static_cast<std::streamoff>(local.offset));
    in.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));  // NOLINT: bajty
    if (!in || crypto::sha256(std::span<const std::uint8_t>(buf)) != chunk.sha256) {
        return std::nullopt;
    }
    return buf;
}

struct Progress {
    std::uint64_t done = 0;
    std::uint64_t total = 0;
};

constexpr int kChunkAttempts = 3;

// Bitmapa chunków pliku (bit i = chunk i w planie pliku) i jej zapis co ≤ 1 s (ARCHITECTURE §6.1 pkt 4).
struct ChunkResume {
    std::vector<std::uint8_t> bitmap;
    std::function<void(const std::vector<std::uint8_t>&)> save;
};

// Only the contiguous prefix is resumable. A local checkpoint protects partial files even
// when the background scanner has not yet supplied the whole-file SHA-256.
ClientResult<void> download_rom(Session& session, const std::string& package, const std::string& version,
                                mf::File& file, const fs::path& tmp, const fs::path& dir,
                                const InstallOptions& options, Progress& progress, ChunkResume& resume) {
    if (auto safe = no_reparse(dir, tmp); !safe) {
        return safe;
    }
    std::error_code ec;
    fs::create_directories(tmp.parent_path(), ec);
    if (ec) {
        return fail(ClientErrc::disk, common::error_text(ec));
    }
    constexpr std::uint64_t window = 4U << 20U;
    crypto::Sha256Digest checkpoint{};
    crypto::Sha256 whole;
    const auto absorb = [&](std::string_view data) {
        whole.update(data);
        crypto::Sha256 chain;
        chain.update(checkpoint);
        chain.update(data);
        checkpoint = chain.finalize();
    };
    const auto interrupted = [&]() -> ClientResult<void> {
        if (options.cancel && options.cancel()) {
            return fail(ClientErrc::cancelled, "Anulowano");
        }
        if (options.pause && options.pause()) {
            return fail(ClientErrc::paused, "Wstrzymano");
        }
        return {};
    };
    std::uint64_t offset = 0;
    if (resume.bitmap.size() == checkpoint.size() && fs::exists(tmp, ec)) {
        const std::uint64_t size = infra::size_of(tmp).value_or(UINT64_MAX);
        if (size <= file.size) {
            // Plik bywa dłuższy od potwierdzonej części: program mógł zniknąć między zapisem a
            // potwierdzeniem.
            std::ifstream prior(tmp, std::ios::binary);
            std::string data(window, char{});
            while (offset < size && !std::ranges::equal(checkpoint, resume.bitmap)) {
                if (auto state = interrupted(); !state) {
                    return state;
                }
                const auto n = std::min(window, size - offset);
                if (!prior.read(data.data(), static_cast<std::streamsize>(n))) {
                    break;
                }
                absorb(std::string_view(data.data(), n));
                offset += n;
            }
            if (!std::ranges::equal(checkpoint, resume.bitmap)) {
                offset = 0;
                whole = crypto::Sha256{};
                checkpoint = {};
            }
        }
    }
    if (!offset) {
        fs::remove(tmp, ec);
    }
    auto out = offset ? infra::OffsetFile::open_existing(tmp) : infra::OffsetFile::create(tmp);
    if (!out) {
        return fail(ClientErrc::disk, out.error());
    }
    progress.done += offset;
    while (offset < file.size) {
        if (auto state = interrupted(); !state) {
            return state;
        }
        const auto n = std::min(window, file.size - offset);
        const auto range = std::format("{}-{}", offset, offset + n - 1);
        auto res =
            session.send(net::Request{boost::beast::http::verb::get,
                                      std::format("/api/v1/packages/{}/index?rom={}", package, version),
                                      {},
                                      std::nullopt,
                                      std::format("bytes={}", range)});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() == 410) {
            return fail(ClientErrc::version_gone,
                        "Pliki tej gry właśnie zmieniły się na serwerze. Spróbuj ponownie za chwilę.");
        }
        if (res->result_int() != 206) {
            return rom_refused(*res);
        }
        if (res->body().size() != n || (*res)[boost::beast::http::field::content_range] !=
                                           std::format("bytes {}/{}", range, file.size)) {
            return fail(ClientErrc::protocol, "Serwer wysłał inny fragment pliku niż zamówiony.");
        }
        if (auto write = out->write_at(offset, as_u8(res->body())); !write) {
            return fail(ClientErrc::disk, write.error());
        }
        absorb(res->body());
        offset += n;
        progress.done += n;
        resume.save(std::vector<std::uint8_t>(checkpoint.begin(), checkpoint.end()));
        if (options.fetched) {
            options.fetched(n);
        }
        if (options.progress) {
            options.progress(progress.done, progress.total);
        }
    }
    if (auto finished = out->finish(file.size); !finished) {
        return fail(ClientErrc::disk, finished.error());
    }
    const auto digest = whole.finalize();
    if (file.sha256 != crypto::Sha256Digest{} && file.sha256 != digest) {
        fs::remove(tmp, ec);
        return fail(ClientErrc::protocol,
                    "Pobrany plik gry jest uszkodzony (niezgodna suma). Pobierz grę ponownie.");
    }
    file.sha256 = digest;
    return {};
}

bool bit(const std::vector<std::uint8_t>& bitmap, std::size_t i) {
    return i / 8 < bitmap.size() && ((bitmap[i / 8] >> (i % 8)) & 1U) != 0;
}

void set_bit(std::vector<std::uint8_t>& bitmap, std::size_t i) {
    if (bitmap.size() <= i / 8) {
        bitmap.resize(i / 8 + 1, 0);
    }
    bitmap[i / 8] = static_cast<std::uint8_t>(bitmap[i / 8] | (1U << (i % 8)));
}

// Plik z planu do `tmp` (T-40: tworzony od zera, a przy wznowieniu z bitmapą otwierany tylko jako zwykły
// plik): chunki lokalne albo z serwera, pobierane równolegle przez `options.workers` wątków; chunki z bitmapy
// sprawdzane SHA-256 z pliku (T-39); na końcu SHA-256 całego pliku.
ClientResult<void> build_file(Session& session, const Resolved& r, const mf::FilePlan& fp,
                              const fs::path& tmp, const fs::path& dir, const InstallOptions& options,
                              Progress& progress, ChunkResume* resume = nullptr) {
    if (auto safe = no_reparse(dir, tmp); !safe) {
        return safe;
    }
    std::error_code ec;
    fs::create_directories(tmp.parent_path(), ec);
    if (ec) {
        return fail(ClientErrc::disk, "katalog " + fp.target.path + ": " + es::common::error_text(ec));
    }
    const bool resuming = resume != nullptr && !resume->bitmap.empty() && fs::exists(tmp, ec);
    if (!resuming) {
        fs::remove(tmp, ec);  // nasz niedokończony plik bez bitmapy zaczyna się od zera
        if (resume != nullptr) {
            resume->bitmap.clear();
        }
    }
    {
        auto out = resuming ? infra::OffsetFile::open_existing(tmp) : infra::OffsetFile::create(tmp);
        if (!out) {
            return fail(ClientErrc::disk, out.error());
        }
        // Bitmapa z poprzedniego przebiegu: kopia czytana bez blokady (wątki zmieniają `resume->bitmap`).
        const std::vector<std::uint8_t> prior = resuming ? resume->bitmap : std::vector<std::uint8_t>{};
        std::mutex mu;  // postęp, bitmapa, pierwszy błąd
        std::optional<ClientError> error;
        std::atomic<std::size_t> next{0};
        std::atomic<bool> stop{false};
        auto last_save = std::chrono::steady_clock::now();

        const auto work = [&] {
            for (;;) {
                const std::size_t i = next.fetch_add(1);
                if (i >= fp.chunks.size() || stop.load()) {
                    return;
                }
                const mf::ChunkPlan& cp = fp.chunks[i];
                const auto failed = [&](ClientError e) {
                    const std::lock_guard lock(mu);
                    if (!error) {
                        error = std::move(e);
                    }
                    stop = true;
                };
                if (options.cancel && options.cancel()) {
                    return failed({ClientErrc::cancelled, "przerwane na żądanie"});
                }
                if (options.pause && options.pause()) {
                    return failed({ClientErrc::paused, "wstrzymane"});
                }
                std::optional<std::vector<std::uint8_t>> data;
                bool have = false;
                if (bit(prior, i)) {
                    // Chunk z poprzedniego przebiegu: tylko gdy bajty w pliku się zgadzają (T-39).
                    have = local_chunk(tmp.parent_path(), cp.chunk,
                                       mf::LocalSource{common::utf8_of(tmp.filename()), cp.chunk.offset})
                               .has_value();
                }
                if (!have && cp.local) {
                    data = local_chunk(dir, cp.chunk, *cp.local);
                }
                // shortcut: chunk powtórzony w kilku plikach pobierany za każdym razem; pamięć podręczna
                // chunków, gdy pomiar pokaże zysk. R4-01 (T-37): zły chunk (SHA-256, rozmiar) pobierany
                // ponownie do 3 razy z rosnącym odstępem; złe bajty nigdy nie trafiają do pliku.
                for (int attempt = 0; !have && !data; ++attempt) {
                    auto stored = get(session, r.chunks_url + crypto::to_hex(cp.chunk.sha256));
                    if (!stored) {
                        return failed(std::move(stored.error()));
                    }
                    if (options.fetched) {
                        const std::lock_guard lock(mu);
                        options.fetched(stored->size());
                    }
                    auto checked = mf::verify_chunk(cp.chunk, as_u8(*stored));
                    if (checked) {
                        data = std::move(*checked);
                    } else if (attempt == kChunkAttempts - 1 || stop.load()) {
                        return failed(
                            {ClientErrc::protocol, "chunk pliku " + fp.target.path + ": " +
                                                       std::string(mf::to_string(checked.error().code))});
                    } else {
                        std::this_thread::sleep_for(std::chrono::milliseconds(200) * (1 << attempt));
                    }
                }
                if (data) {
                    if (auto w = out->write_at(cp.chunk.offset, *data); !w) {
                        return failed({ClientErrc::disk, w.error()});
                    }
                }
                const std::lock_guard lock(mu);
                progress.done += cp.chunk.size;
                if (options.progress) {
                    options.progress(progress.done, progress.total);
                }
                if (resume != nullptr) {
                    set_bit(resume->bitmap, i);
                    const auto now = std::chrono::steady_clock::now();
                    if (resume->save && now - last_save >= std::chrono::seconds(1)) {
                        last_save = now;
                        resume->save(resume->bitmap);
                    }
                }
            }
        };
        const unsigned n = std::clamp<unsigned>(options.workers, 1U, 16U);
        std::vector<std::thread> pool;
        for (unsigned t = 1; t < std::min<std::size_t>(n, fp.chunks.size()); ++t) {
            pool.emplace_back(work);
        }
        work();
        for (std::thread& t : pool) {
            t.join();
        }
        if (error) {
            if (resume != nullptr && resume->save) {
                resume->save(resume->bitmap);  // przerwanie: stan do wznowienia
            }
            return std::unexpected(std::move(*error));
        }
        if (auto fin = out->finish(fp.target.size); !fin) {
            return fail(ClientErrc::disk, fin.error());
        }
    }
    const auto sha = infra::sha256_file(tmp);
    if (!sha || *sha != fp.target.sha256) {
        return fail(ClientErrc::protocol, "plik " + fp.target.path + " ma inną treść niż w manifeście");
    }
    return {};
}

// Plik `keep` (konfiguracja użytkownika) już obecny nie jest nadpisywany (ARCHITECTURE §6.2 pkt 4).
bool keep_existing(const fs::path& dir, const mf::File& f) {
    std::error_code ec;
    return f.has_flag(api::FileFlag::keep) && fs::exists(file_in(dir, f.path), ec);
}

// Miejsce już zajęte przez przerwane pobieranie pliku.
std::uint64_t space_taken(const fs::path& part) {
#ifndef _WIN32
    struct stat st{};
    return ::stat(part.c_str(), &st) == 0 ? static_cast<std::uint64_t>(st.st_blocks) * 512U : 0;
#else
    DWORD high = 0;
    const DWORD low = GetCompressedFileSizeW(part.c_str(), &high);
    if (low == INVALID_FILE_SIZE && GetLastError() != NO_ERROR) {
        return 0;
    }
    return (static_cast<std::uint64_t>(high) << 32U) | low;
#endif
}

std::uint64_t space_needed(const std::vector<mf::FilePlan>& files) {
    std::uint64_t n = 0;
    for (const mf::FilePlan& fp : files) {
        n += fp.target.size;
    }
    return with_reserve(n);
}

ClientResult<void> check_space(const fs::path& dir, std::uint64_t needed) {
    const DiskPlace place = disk_place(dir);
    if (place.free && *place.free < needed) {
        return fail(
            ClientErrc::no_space,
            std::format(
                "{} brakuje {:.1f} GB (potrzeba {:.1f} GB, wolne {:.1f} GB). {}",
                place.drive.empty() ? "Na urządzeniu" : "Na dysku " + place.drive,
                static_cast<double>(needed - *place.free) / 1e9, static_cast<double>(needed) / 1e9,
                static_cast<double>(*place.free) / 1e9,
                place.drive.empty()
                    ? "Zwolnij miejsce."
                    : "Zwolnij miejsce albo wybierz inny folder w Ustawieniach, w dziale „Miejsce na gry”."));
    }
    return {};
}

// 5c-43 / audyt Etapu 5: pliki oznaczone przez skrypt gry `attrib +r` muszą dać się usunąć przy
// odinstalowaniu i aktualizacji.
void clear_readonly(const fs::path& target) {
#ifndef _WIN32
    (void)target;  // o usunięciu decyduje katalog, nie plik
#else
    if (const DWORD attrs = GetFileAttributesW(target.c_str());
        attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY) != 0) {
        SetFileAttributesW(target.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
    }
#endif
}

void remove_file_clear_ro(const fs::path& target, std::error_code& ec) {
    clear_readonly(target);
    fs::remove(target, ec);
}

// Zmiana nazwy albo, między dyskami (foldery z ustawień, 6b-18), kopia i usunięcie źródła.
void move_file(const fs::path& from, const fs::path& to, std::error_code& ec) {
    ec = common::move_durable(from, to, true);
}

// Puste katalogi od `start` w górę, do `dir` włącznie; niepusty (pliki `keep`, zapisy gry) zostaje.
void remove_empty_parents(const fs::path& start, const fs::path& dir) {
    std::error_code ec;
    for (fs::path cur = start; cur.native().size() >= dir.native().size(); cur = cur.parent_path()) {
        if (!fs::remove(cur, ec)) {
            break;
        }
    }
}

ClientResult<std::pair<infra::InstalledPackage, mf::EsManifest>> load_installed(
    infra::PackageStore& store, const infra::ClientRoot& root, const std::string& package_id) {
    auto found = store.find(package_id);
    if (!found) {
        return from_db(found.error());
    }
    if (!*found || (*found)->state != "installed") {
        return fail(ClientErrc::protocol, "pakiet " + package_id + " nie jest zainstalowany");
    }
    auto bytes =
        infra::load_manifest(root.data(), crypto::to_hex((*found)->manifest_sha256), mf::kMaxDocumentBytes);
    if (!bytes) {
        return fail(ClientErrc::disk, bytes.error());
    }
    if (package_id.starts_with("rom:")) {
        boost::system::error_code ec;
        const auto body = boost::json::parse(*bytes, ec);
        if (!ec && body.is_object() && body.as_object().contains("rom")) {
            // Copies of a local installation may share the same content-addressed receipt.
            const auto& source = body.as_object().at("rom");
            if (!source.is_string() || !source.as_string().starts_with("rom:")) {
                return fail(ClientErrc::storage, "spis plików zainstalowanej gry jest uszkodzony");
            }
            auto listing = direct_listing(body.as_object(), std::string(source.as_string()));
            if (!listing) {
                return std::unexpected(listing.error());
            }
            if (listing->index_sha != (*found)->index_sha256) {
                return fail(ClientErrc::storage, "spis plików zainstalowanej gry nie zgadza się z zapisem");
            }
            return std::pair{std::move(**found), std::move(listing->manifest)};
        }
    }
    auto m = mf::parse_manifest(*bytes);
    if (!m) {
        return from_manifest(m.error(), "manifest instalacji");
    }
    return std::pair{std::move(**found), std::move(*m)};
}

}  // namespace

namespace {

// Ten sam plik systemowy pod kilkoma nazwami i w kilku pakietach BIOS to jedna kopia na dysku (8-62).
void share_system_files(infra::PackageStore& store, const infra::ClientRoot& root,
                        const std::string& changed) {
    if (api::package_kind_of(changed) != api::PackageKind::bios_set) {
        return;
    }
    // Do tych plików emulator pisze: wspólna kopia mieszałaby dane różnych konsol.
    constexpr std::array<std::string_view, 10> kWritten{".nvm",  ".ini",   ".cfg",  ".mec",  "firmware",
                                                        "flash", "eeprom", "nvram", "nvmem", "nand"};
    std::map<crypto::Sha256Digest, fs::path> first;
    const auto packages = store.installed();
    if (!packages) {
        return;
    }
    for (const infra::PackageRef& p : *packages) {
        if (api::package_kind_of(p.package_id) != api::PackageKind::bios_set) {
            continue;
        }
        const auto pkg = load_installed(store, root, p.package_id);
        if (!pkg) {
            continue;  // naprawi go sprawdzanie pakietu
        }
        const fs::path dir = root.root / common::path_of(pkg->first.rel_dir).make_preferred();
        for (const mf::File& f : pkg->second.files) {
            const fs::path file = file_in(dir, f.path);
            std::string name = f.path;  // także folder, np. `nvram/`
            std::ranges::transform(name, name.begin(),
                                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            const auto written = [&](std::string_view part) { return name.contains(part); };
            if (f.size == 0 || std::ranges::any_of(kWritten, written) || !no_reparse(dir, file)) {
                continue;
            }
            if (const auto [it, fresh] = first.emplace(f.sha256, file); !fresh) {
                share_file(it->second, file);
            }
        }
    }
}

}  // namespace

ClientResult<void> PackageInstaller::install(const std::string& package_id, const std::string& requested_dir,
                                             const mf::Selection& selection, const InstallOptions& options) {
    for (int attempt = 0;; ++attempt) {
        auto r = install_once(package_id, requested_dir, selection, options);
        if (r) {
            share_system_files(store_, root_, package_id);
        }
        if (r || r.error().code != ClientErrc::version_gone || attempt == 2) {
            return r;
        }
    }
}

ClientResult<std::vector<mf::File>> PackageInstaller::rom_files(const std::string& package_id,
                                                                const InstallOptions& options) {
    auto r = resolve(*session_, root_, package_id, {}, options);
    if (!r) {
        return std::unexpected(std::move(r.error()));
    }
    if (r->versions.empty()) {
        return fail(ClientErrc::protocol, kBadListing);
    }
    return std::move(r->manifest.files);
}

ClientResult<fs::path> PackageInstaller::fetch_rom(const std::string& package_id, const fs::path& staging,
                                                   const InstallOptions& options) {
    auto r = resolve(*session_, root_, package_id, {}, options);
    if (!r) {
        return std::unexpected(std::move(r.error()));
    }
    if (r->versions.empty()) {
        return fail(ClientErrc::protocol, kBadListing);
    }
    // Inna wersja plików na serwerze = inny folder, więc wznowienie nigdy nie skleja dwóch wersji.
    fs::path dir = staging / crypto::to_hex(r->index_sha).substr(0, 32);
    Progress progress{0, r->manifest.size};
    std::uint64_t left = 0;
    for (const mf::File& f : r->manifest.files) {
        const fs::path file = file_in(dir, f.path);
        const std::uint64_t have = space_taken(file) + space_taken(with_suffix(file, ".es-part"));
        left += f.size - std::min(have, f.size);
    }
    if (auto space = check_space(dir, with_reserve(left)); !space) {
        return std::unexpected(std::move(space.error()));
    }
    for (std::size_t i = 0; i < r->manifest.files.size(); ++i) {
        mf::File& f = r->manifest.files[i];
        const fs::path file = file_in(dir, f.path);
        std::error_code ec;
        if (fs::exists(file, ec)) {
            progress.done += f.size;
            continue;
        }
        fs::path tmp = file;
        tmp += ".es-part";
        fs::path mark = file;
        mark += ".es-new";
        ChunkResume resume;
        if (std::ifstream in(mark, std::ios::binary); in) {
            resume.bitmap.assign(std::istreambuf_iterator<char>(in), {});
        }
        resume.save = [&](const std::vector<std::uint8_t>& state) {
            std::ofstream(mark, std::ios::binary | std::ios::trunc)
                .write(reinterpret_cast<const char*>(state.data()),  // NOLINT: bajty
                       static_cast<std::streamsize>(state.size()));
        };
        if (auto got =
                download_rom(*session_, package_id, r->versions[i], f, tmp, dir, options, progress, resume);
            !got) {
            return std::unexpected(std::move(got.error()));
        }
        fs::rename(tmp, file, ec);
        if (ec) {
            return fail(ClientErrc::disk, common::error_text(ec));
        }
        fs::remove(mark, ec);
    }
    return dir;
}

ClientResult<void> PackageInstaller::install_once(const std::string& package_id,
                                                  const std::string& requested_dir,
                                                  const mf::Selection& selection,
                                                  const InstallOptions& options) {
    if (!requested_dir.empty() && !safe_dir(requested_dir)) {
        return fail(ClientErrc::protocol, "katalog pakietu: niedozwolona ścieżka");
    }
    auto r = resolve(*session_, root_, package_id, selection, options);
    if (!r) {
        return std::unexpected(std::move(r.error()));
    }
    const auto started = started_dir(package_id);
    if (!started) {
        return std::unexpected(started.error());
    }
    // Domyślnie `games/<install_dir>`: jeden segment ścieżki sprawdzony przy walidacji indeksu.
    const std::string rel_dir = !requested_dir.empty() ? requested_dir
                                : *started ? **started
                                           : base_dir(kGamesDirKey, "games") + "/" + r->index.install_dir;
    if (!safe_dir(rel_dir)) {
        return fail(ClientErrc::protocol, "katalog instalacji z indeksu poza <root>");
    }
    mf::Plan plan;
    if (r->versions.empty()) {
        plan = mf::diff(mf::EsManifest{}, r->manifest);
    } else {
        for (const auto& file : r->manifest.files) {
            plan.add.push_back({file, {}});
        }
    }
    const infra::InstalledPackage record{package_id,      std::string(api::to_string(r->index.package_kind)),
                                         rel_dir,         r->index_sha,
                                         r->manifest_sha, selection_json(selection),
                                         "installing"};
    // To samo zadanie przy wznowieniu z tym samym indeksem.
    auto job = store_.begin(record, static_cast<std::int64_t>(r->manifest.size), now_ms());
    if (!job) {
        return from_db(job.error());
    }
    auto done = store_.done_files(*job);
    if (!done) {
        return from_db(done.error());
    }
    for (std::size_t i = 0; i < r->versions.size(); ++i) {
        mf::File& f = r->manifest.files[i];
        if (f.sha256 != crypto::Sha256Digest{}) {
            continue;
        }
        auto known = store_.done_digest(*job, static_cast<std::int64_t>(i));
        if (!known) {
            return from_db(known.error());
        }
        if (*known) {
            f.sha256 = plan.add[i].target.sha256 = **known;
        }
    }
    const fs::path dir = root_.root / common::path_of(rel_dir).make_preferred();

    // Pliki gotowe z poprzedniego przebiegu sprawdzane z treści (T-39); reszta liczy się do miejsca (T-44).
    std::vector<mf::FilePlan> todo;
    std::vector<std::size_t> todo_idx;
    // Gra była tu przed instalacją (6b-18): anulowanie nie usuwa jej plików, także gdy przerwano sprawdzanie.
    bool had_files = false;
    auto downloaded = store_.downloaded(package_id);
    if (!downloaded) {
        return from_db(downloaded.error());
    }
    std::set<std::string> ours;
    for (const auto& [path, ready] : *downloaded) {
        if (ready) {
            ours.insert(path);
        }
    }
    std::vector<bool> to_check(plan.add.size(), false);
    std::uint64_t check_bytes = 0;
    for (std::size_t i = 0; i < plan.add.size(); ++i) {
        const mf::File& f = plan.add[i].target;
        std::error_code ec;
        const fs::path file = file_in(dir, f.path);
        if (f.has_flag(api::FileFlag::keep) || !fs::exists(file, ec)) {
            continue;
        }
        had_files = had_files || !ours.contains(f.path);
        if (infra::size_of(file) == f.size) {
            to_check[i] = true;
            check_bytes += f.size;
        }
    }
    const auto cancelled = [&]() -> ClientResult<void> {
        std::error_code ec;
        std::vector<fs::path> parents{dir};
        for (const mf::FilePlan& p : plan.add) {  // tylko pliki z planu (§6.1 pkt 8), bez `keep`
            if (!no_reparse(dir, with_suffix(file_in(dir, p.target.path), ".es-part"))) {
                continue;
            }
            fs::remove(with_suffix(file_in(dir, p.target.path), ".es-part"), ec);
            if (!had_files && !p.target.has_flag(api::FileFlag::keep)) {
                fs::remove(file_in(dir, p.target.path), ec);
            }
            parents.push_back(file_in(dir, p.target.path).parent_path());
        }
        for (const auto& [path, ready] : *downloaded) {  // pliki wersji, od której zaczęło się pobieranie
            if (std::ranges::any_of(plan.add, [&](const mf::FilePlan& p) { return p.target.path == path; })) {
                continue;  // rozstrzygnięte wyżej, razem z `keep`
            }
            const fs::path file = ready ? file_in(dir, path) : with_suffix(file_in(dir, path), ".es-part");
            if ((ready && had_files) || !no_reparse(dir, file)) {
                continue;
            }
            fs::remove(file, ec);
            parents.push_back(file.parent_path());
        }
        // Puste katalogi po anulowaniu (5c-17), najgłębsze najpierw; niepuste zostają.
        std::ranges::sort(parents, [](const fs::path& a, const fs::path& b) {
            return std::distance(a.begin(), a.end()) > std::distance(b.begin(), b.end());
        });
        for (const fs::path& p : parents) {
            remove_empty_parents(p, dir);
        }
        if (auto rm = store_.remove(package_id); !rm) {
            return from_db(rm.error());
        }
        return fail(ClientErrc::cancelled, "instalacja anulowana");
    };
    InstallOptions check_options = options;
    if (!options.stage) {
        check_options.progress = {};  // bez nazwy etapu postęp sprawdzania wyglądałby jak cofnięte pobieranie
    } else if (check_bytes > 0) {
        options.stage("Sprawdzanie plików");
    }
    FileCheck check(check_options, check_bytes);
    Progress progress{0, r->manifest.size};
    for (std::size_t i = 0; i < plan.add.size(); ++i) {
        const mf::File& f = plan.add[i].target;
        const bool ready = keep_existing(dir, f) || (to_check[i] && check.matches(dir, f));
        if (check.stopped) {
            return check.stopped->code == ClientErrc::cancelled ? cancelled()
                                                                : std::unexpected(std::move(*check.stopped));
        }
        if (ready) {
            progress.done += f.size;
        } else {
            todo.push_back(plan.add[i]);
            todo_idx.push_back(i);
        }
    }
    if (options.stage && check_bytes > 0 && !todo.empty()) {
        options.stage("Pobieranie plików");
    }
    std::uint64_t needed = space_needed(todo);
    for (const mf::FilePlan& fp : todo) {
        needed -=
            std::min(space_taken(with_suffix(file_in(dir, fp.target.path), ".es-part")), fp.target.size);
    }
    if (auto space = check_space(dir, needed); !space) {
        return space;
    }

    for (std::size_t k = 0; k < todo.size(); ++k) {
        const mf::FilePlan& fp = todo[k];
        const fs::path target = file_in(dir, fp.target.path);
        const fs::path part = with_suffix(target, ".es-part");
        const auto file_idx = static_cast<std::int64_t>(todo_idx[k]);
        ChunkResume resume;
        if (auto saved = store_.partial(*job, file_idx); saved && *saved) {
            resume.bitmap = std::move(**saved);
        } else if (auto r1 = store_.save_partial(*job, file_idx, fp.target.path, {}); !r1) {
            return from_db(r1.error());  // wpis przed plikiem na dysku: bez niego nikt by go nie usunął
        }
        resume.save = [&](const std::vector<std::uint8_t>& bitmap) {
            // Błąd zapisu bitmapy nie przerywa pobierania: najwyżej wznowienie pobierze więcej.
            [[maybe_unused]] const auto saved = store_.save_partial(*job, file_idx, fp.target.path, bitmap);
        };
        auto built = r->versions.empty()
                         ? build_file(*session_, *r, fp, part, dir, options, progress, &resume)
                         : download_rom(*session_, package_id, r->versions[todo_idx[k]],
                                        r->manifest.files[todo_idx[k]], part, dir, options, progress, resume);
        if (!built && built.error().code == ClientErrc::cancelled) {
            return cancelled();
        }
        if (!built) {
            return built;
        }
        if (auto safe = no_reparse(dir, target); !safe) {
            return safe;
        }
        std::error_code ec;
        fs::rename(part, target, ec);
        if (ec) {
            return fail(ClientErrc::disk,
                        "zmiana nazwy " + fp.target.path + ": " + es::common::error_text(ec));
        }
        if (!r->versions.empty()) {
            const auto& sha = r->manifest.files[todo_idx[k]].sha256;
            resume.save({sha.begin(), sha.end()});
        }
        if (auto d = store_.file_done(*job, static_cast<std::int64_t>(todo_idx[k]), fp.target.path); !d) {
            return from_db(d.error());
        }
    }
    if (!r->versions.empty()) {
        boost::json::array files;
        for (std::size_t i = 0; i < r->versions.size(); ++i) {
            const auto& file = r->manifest.files[i];
            files.emplace_back(boost::json::object{{"path", file.path},
                                                   {"size", file.size},
                                                   {"version", r->versions[i]},
                                                   {"sha256", crypto::to_hex(file.sha256)}});
        }
        const auto receipt =
            boost::json::serialize(boost::json::object{{"rom", package_id}, {"files", std::move(files)}});
        r->manifest_sha = crypto::sha256(receipt);
        if (auto saved = infra::save_manifest(root_.data(), crypto::to_hex(r->manifest_sha), receipt);
            !saved) {
            return fail(ClientErrc::disk, saved.error());
        }
    }
    if (auto f = store_.finish(package_id, *job, now_ms(), &r->manifest_sha); !f) {
        return from_db(f.error());
    }
    return {};
}

ClientResult<mf::EsIndex> PackageInstaller::index_of(const std::string& package_id) {
    return fetch_index(*session_, package_id);
}

ClientResult<std::pair<infra::InstalledPackage, mf::EsManifest>> PackageInstaller::installed(
    const std::string& package_id) {
    return load_installed(store_, root_, package_id);
}

ClientResult<std::optional<mf::Selection>> PackageInstaller::selection(const std::string& package_id) {
    auto found = store_.find(package_id);
    if (!found) {
        return from_db(found.error());
    }
    return *found ? std::optional<mf::Selection>(selection_of((*found)->selection_json)) : std::nullopt;
}

ClientResult<std::optional<std::string>> PackageInstaller::state_of(const std::string& package_id) {
    auto found = store_.find(package_id);
    if (!found) {
        return from_db(found.error());
    }
    return *found ? std::optional<std::string>((*found)->state) : std::nullopt;
}

fs::path PackageInstaller::dir_of(const infra::InstalledPackage& package) const {
    return root_.root / common::path_of(package.rel_dir).make_preferred();
}

std::string& default_roms_dir() {
    static std::string dir = "roms";
    return dir;
}

fs::path under(const fs::path& root, const std::string& dir) {
    return root / common::path_of(dir.ends_with(':') ? dir + "/" : dir);
}

DiskPlace disk_place(fs::path dir) {
    std::error_code ec;
    while (!fs::exists(dir, ec) && dir.has_relative_path()) {
        dir = dir.parent_path();
    }
    const auto space = fs::space(dir, ec);
    return {common::utf8_of(dir.root_name()), ec ? std::nullopt : std::optional(space.available)};
}

std::string PackageInstaller::base_dir(const std::string& key, const std::string& fallback) {
    auto set = settings_.setting(key);
    return set && *set && !(*set)->empty() ? **set : fallback;
}

fs::path PackageInstaller::root_dir() const {
    return root_.root;
}

ClientResult<std::vector<std::string>> PackageInstaller::verify(const std::string& package_id,
                                                                const InstallOptions& options) {
    auto pkg = load_installed(store_, root_, package_id);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    const fs::path dir = root_.root / common::path_of(pkg->first.rel_dir).make_preferred();
    std::vector<std::string> bad;
    // Bez konfiguracji użytkownika i plików wsparcia GOG zmienianych przez skrypt gry.
    const auto skipped = [](const mf::File& f) {
        return f.has_flag(api::FileFlag::keep) || f.has_flag(api::FileFlag::support);
    };
    std::uint64_t total = 0;
    for (const mf::File& f : pkg->second.files) {
        total += skipped(f) ? 0 : f.size;
    }
    FileCheck check(options, total);
    for (const mf::File& f : pkg->second.files) {
        if (skipped(f)) {
            continue;
        }
        if (!check.matches(dir, f)) {
            if (check.stopped) {
                return std::unexpected(std::move(*check.stopped));
            }
            bad.push_back(f.path);
        }
    }
    return bad;
}

ClientResult<void> PackageInstaller::relocate(const std::string& package_id, const std::string& rel_dir) {
    if (!safe_dir(rel_dir)) {
        return fail(ClientErrc::protocol, "katalog pakietu poza <root>");
    }
    auto pkg = load_installed(store_, root_, package_id);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    const fs::path from = root_.root / common::path_of(pkg->first.rel_dir).make_preferred();
    const fs::path to = root_.root / common::path_of(rel_dir).make_preferred();
    if (from == to) {
        return {};
    }
    for (const mf::File& f : pkg->second.files) {
        if (auto safe = no_reparse(from, file_in(from, f.path)); !safe) {
            return safe;
        }
        if (auto safe = no_reparse(to, file_in(to, f.path)); !safe) {
            return safe;
        }
    }
    // AUD-02: zapamiętujemy przeniesione pliki, żeby przy błędzie cofnąć je do starego katalogu.
    std::vector<std::pair<fs::path, fs::path>> moved;
    std::vector<fs::path> parents;
    std::error_code ec;
    const auto rollback = [&] {
        for (auto it = moved.rbegin(); it != moved.rend(); ++it) {
            std::error_code rec;
            fs::create_directories(it->first.parent_path(), rec);
            move_file(it->second, it->first, rec);
            remove_empty_parents(it->second.parent_path(), to);
        }
        remove_empty_parents(to, to);
    };
    for (const mf::File& f : pkg->second.files) {
        const fs::path src = file_in(from, f.path);
        const fs::path dst = file_in(to, f.path);
        parents.push_back(src.parent_path());
        if (!fs::exists(src, ec)) {
            continue;
        }
        fs::create_directories(dst.parent_path(), ec);
        move_file(src, dst, ec);
        if (ec) {
            rollback();
            return fail(ClientErrc::disk, "przenoszenie " + f.path + ": " + es::common::error_text(ec));
        }
        moved.emplace_back(src, dst);
    }
    parents.push_back(from);
    std::ranges::sort(parents, [](const fs::path& a, const fs::path& b) {
        return std::distance(a.begin(), a.end()) > std::distance(b.begin(), b.end());
    });
    for (const fs::path& p : parents) {
        remove_empty_parents(p, from);
    }
    if (auto r = store_.set_rel_dir(package_id, rel_dir); !r) {
        rollback();
        return from_db(r.error());
    }
    return {};
}

ClientResult<std::optional<std::string>> PackageInstaller::started_dir(const std::string& package_id) {
    auto found = store_.find(package_id);
    if (!found) {
        return from_db(found.error());
    }
    std::error_code ec;
    if (!*found || (*found)->state != "installing" || !safe_dir((*found)->rel_dir) ||
        !fs::exists(dir_of(**found).root_path(), ec)) {
        return std::nullopt;
    }
    return (*found)->rel_dir;
}

// Przerwana instalacja. Jak przy anulowaniu: gdy w folderze jest plik gry, którego nie pobrała ta instalacja,
// gra była tu wcześniej i znikają tylko niedokończone pliki.
ClientResult<void> PackageInstaller::discard(const infra::InstalledPackage& package) {
    const fs::path dir = dir_of(package);
    auto files = store_.downloaded(package.package_id);
    if (!files) {
        return from_db(files.error());
    }
    bool had_files = false;
    // Listy plików ROM-u nie ma przed końcem instalacji, ale ROM-y zawsze mają własny, nowy folder.
    if (const auto bytes = infra::load_manifest(root_.data(), crypto::to_hex(package.manifest_sha256),
                                                mf::kMaxDocumentBytes)) {
        if (const auto m = mf::parse_manifest(*bytes)) {
            for (const mf::File& f : m->files) {
                const bool ours = std::ranges::any_of(
                    *files, [&](const auto& have) { return have.second && have.first == f.path; });
                std::error_code ec;
                had_files = had_files || (!ours && !f.has_flag(api::FileFlag::keep) &&
                                          fs::exists(file_in(dir, f.path), ec));
            }
        }
    }
    std::vector<fs::path> parents{dir};
    for (const auto& [path, done] : *files) {
        const fs::path target = file_in(dir, path);
        for (const char* suffix : {"", ".es-part"}) {
            if (auto safe = no_reparse(dir, with_suffix(target, suffix)); !safe) {
                return safe;
            }
        }
        std::error_code ec;
        fs::remove(with_suffix(target, ".es-part"), ec);
        if (!ec && done && !had_files) {
            remove_file_clear_ro(target, ec);
        }
        if (ec) {
            return fail(ClientErrc::disk, "usuwanie " + path + ": " + es::common::error_text(ec));
        }
        parents.push_back(target.parent_path());
    }
    std::ranges::sort(parents, [](const fs::path& a, const fs::path& b) {
        return std::distance(a.begin(), a.end()) > std::distance(b.begin(), b.end());
    });
    for (const fs::path& p : parents) {
        remove_empty_parents(p, dir);
    }
    if (auto r = store_.remove(package.package_id); !r) {
        return from_db(r.error());
    }
    return {};
}

ClientResult<void> PackageInstaller::uninstall(const std::string& package_id) {
    auto found = store_.find(package_id);
    if (!found) {
        return from_db(found.error());
    }
    if (*found && infra::running_under(dir_of(**found))) {
        return fail(ClientErrc::disk, std::string(kStillRunning));
    }
    if (*found && (*found)->state == "installing") {
        return discard(**found);
    }
    auto pkg = load_installed(store_, root_, package_id);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    const fs::path dir = root_.root / common::path_of(pkg->first.rel_dir).make_preferred();
    // Najpierw wszystkie ścieżki: odmowa zanim cokolwiek zostanie usunięte (R4-07).
    for (const mf::File& f : pkg->second.files) {
        for (const char* suffix : {"", ".es-part", ".es-new"}) {
            if (auto safe = no_reparse(dir, with_suffix(file_in(dir, f.path), suffix)); !safe) {
                return safe;
            }
        }
    }
    std::vector<fs::path> parents;
    std::error_code ec;
    for (const mf::File& f : pkg->second.files) {
        const fs::path target = file_in(dir, f.path);
        parents.push_back(target.parent_path());
        if (f.has_flag(api::FileFlag::keep)) {
            continue;
        }
        remove_file_clear_ro(target, ec);
        if (ec) {
            return fail(ClientErrc::disk, "usuwanie " + f.path + ": " + es::common::error_text(ec));
        }
        fs::remove(with_suffix(target, ".es-part"), ec);
        fs::remove(with_suffix(target, ".es-new"), ec);
    }
    parents.push_back(dir);
    std::ranges::sort(parents, [](const fs::path& a, const fs::path& b) {
        return std::distance(a.begin(), a.end()) > std::distance(b.begin(), b.end());
    });
    for (const fs::path& p : parents) {
        remove_empty_parents(p, dir);
    }
    if (auto r = store_.remove(package_id); !r) {
        return from_db(r.error());
    }
    return {};
}

ClientResult<api::UpdateCheckResponse> PackageInstaller::check(const std::string& only) {
    auto list = store_.installed();
    if (!list) {
        return from_db(list.error());
    }
    // ROM versions are selected by runtime resolution, not by the GOG update service.
    std::erase_if(*list, [&](const auto& pkg) {
        return pkg.package_id.starts_with("rom:") || (!only.empty() && pkg.package_id != only);
    });
    api::UpdateCheckResponse all;
    for (std::size_t from = 0; from < list->size(); from += api::kMaxUpdateCheckItems) {
        api::UpdateCheckRequest req;
        const std::size_t to = std::min(list->size(), from + api::kMaxUpdateCheckItems);
        for (std::size_t i = from; i < to; ++i) {
            req.items.push_back({(*list)[i].package_id, crypto::to_hex((*list)[i].index_sha256)});
        }
        auto body =
            call(*session_, boost::beast::http::verb::post, "/api/v1/updates/check", api::to_json(req));
        if (!body) {
            return std::unexpected(std::move(body.error()));
        }
        auto res = api::parse_update_check_response(*body);
        if (!res) {
            return fail(ClientErrc::protocol, "odpowiedź sprawdzenia aktualizacji spoza kontraktu");
        }
        all.changed.insert(all.changed.end(), res->changed.begin(), res->changed.end());
        all.gone.insert(all.gone.end(), res->gone.begin(), res->gone.end());
    }
    return all;
}

ClientResult<void> PackageInstaller::update(const std::string& package_id, const InstallOptions& options) {
    for (int attempt = 0;; ++attempt) {
        auto r = update_once(package_id, options, nullptr);
        if (r) {
            share_system_files(store_, root_, package_id);
            if (after_update_) {
                after_update_(package_id);
            }
        }
        if (r || r.error().code != ClientErrc::version_gone || attempt == 2) {
            return r;
        }
    }
}

ClientResult<void> PackageInstaller::reselect(const std::string& package_id, const mf::Selection& selection,
                                              const InstallOptions& options) {
    for (int attempt = 0;; ++attempt) {
        auto r = update_once(package_id, options, &selection);
        if (r && after_update_) {
            after_update_(package_id);
        }
        if (r || r.error().code != ClientErrc::version_gone || attempt == 2) {
            return r;
        }
    }
}

ClientResult<std::vector<mf::File>> PackageInstaller::available_files(const std::string& package_id) {
    auto r = resolve(*session_, root_, package_id, mf::Selection{});
    if (!r) {
        return std::unexpected(std::move(r.error()));
    }
    return std::move(r->manifest.files);
}

ClientResult<void> PackageInstaller::update_once(const std::string& package_id, const InstallOptions& options,
                                                 const mf::Selection* chosen) {
    if (package_id.starts_with("rom:")) {
        return fail(ClientErrc::protocol,
                    "Gry z ROM-ów nie aktualizuje się w miejscu: usuń ją i pobierz ponownie.");
    }
    if (auto found = store_.find(package_id); found && *found && infra::running_under(dir_of(**found))) {
        return fail(ClientErrc::disk, std::string(kStillRunning));
    }
    // Zaczęta podmiana najpierw: nowy plan nadpisałby jej `.es-new`, a dziennik wstawiłby niepełny plik.
    auto jobs = store_.update_jobs();
    if (!jobs) {
        return from_db(jobs.error());
    }
    for (const auto& job : *jobs) {
        if (job.journaled && job.package_id == package_id) {
            if (auto done = finish_journal(package_id, job.id, options); !done) {
                return done;
            }
        }
    }
    auto pkg = load_installed(store_, root_, package_id);
    if (!pkg) {
        return std::unexpected(std::move(pkg.error()));
    }
    const mf::Selection selection = chosen != nullptr ? *chosen : selection_of(pkg->first.selection_json);
    auto r = resolve(*session_, root_, package_id, selection);
    if (!r) {
        return std::unexpected(std::move(r.error()));
    }
    if (chosen == nullptr && r->index_sha == pkg->first.index_sha256) {
        return {};  // już bieżąca wersja
    }
    const fs::path dir = root_.root / common::path_of(pkg->first.rel_dir).make_preferred();
    // Plik usunięty ręcznie z dysku liczy się jako brakujący: plan go dociągnie (5c-17).
    std::erase_if(pkg->second.files, [&](const mf::File& f) {
        std::error_code ec;
        return !fs::exists(file_in(dir, f.path), ec);
    });
    const mf::Plan plan = mf::diff(pkg->second, r->manifest);

    std::vector<mf::FilePlan> todo;
    for (const auto* list : {&plan.add, &plan.replace}) {
        for (const mf::FilePlan& fp : *list) {
            if (!keep_existing(dir, fp.target)) {
                todo.push_back(fp);
            }
        }
    }
    Progress progress;
    for (const mf::FilePlan& fp : todo) {
        progress.total += fp.target.size;
    }
    // Resztki przerwanej próby zajmowałyby miejsce potrzebne nowej (budowa i tak zaczyna pliki od zera).
    // shortcut: resztki pliku, którego nie ma w żadnej z tych dwóch wersji, usunie dopiero deinstalacja.
    for (const auto* files : {&pkg->second.files, &r->manifest.files}) {
        for (const mf::File& f : *files) {
            const fs::path left = with_suffix(file_in(dir, f.path), ".es-new");
            std::error_code ec;
            if (fs::symlink_status(left, ec).type() == fs::file_type::regular && no_reparse(dir, left)) {
                fs::remove(left, ec);
            }
        }
    }
    if (auto space = check_space(dir, space_needed(todo)); !space) {
        return space;
    }
    auto job = store_.begin_job(package_id, "update", r->index_sha, static_cast<std::int64_t>(progress.total),
                                now_ms());
    if (!job) {
        return from_db(job.error());
    }
    // Nowe pliki obok starych (`.es-new`); stare pliki zostają nietknięte aż do dziennika.
    for (const mf::FilePlan& fp : todo) {
        auto built = build_file(*session_, *r, fp, with_suffix(file_in(dir, fp.target.path), ".es-new"), dir,
                                options, progress);
        if (!built) {
            return built;
        }
    }
    std::vector<infra::JournalStep> steps;
    steps.reserve(todo.size() + plan.rename_case.size() + plan.remove.size() + 1);
    for (const mf::FilePlan& fp : todo) {
        steps.push_back({static_cast<std::int64_t>(steps.size()), "move", fp.target.path});
    }
    for (const mf::RenameCase& rc : plan.rename_case) {
        steps.push_back({static_cast<std::int64_t>(steps.size()), "case", rc.from + "\n" + rc.to});
    }
    for (const std::string& path : plan.remove) {
        steps.push_back({static_cast<std::int64_t>(steps.size()), "remove", path});
    }
    const std::int64_t last = static_cast<std::int64_t>(steps.size());
    steps.push_back(
        {last, "commit", crypto::to_hex(r->manifest_sha)});  // sql-lint-allow: krok dziennika, nie SQL
    if (before_update_) {
        if (auto ready = before_update_(package_id, options); !ready) {
            return ready;
        }
    }
    const auto choice = chosen != nullptr ? std::optional(selection_json(*chosen)) : std::nullopt;
    if (auto w = store_.write_journal(*job, steps, package_id, choice); !w) {
        return from_db(w.error());
    }
    return replay(package_id, *job);
}

ClientResult<void> PackageInstaller::finish_journal(const std::string& package_id, std::int64_t job_id,
                                                    const InstallOptions& options) {
    const auto found = store_.find(package_id);
    auto steps = store_.pending_steps(job_id);
    if (!found || !steps) {
        return from_db(!found ? found.error() : steps.error());
    }
    if (!*found || steps->empty()) {
        if (auto dropped = store_.drop_job(job_id); !dropped) {
            return from_db(dropped.error());
        }
        return {};
    }
    const fs::path dir = root_.root / common::path_of((*found)->rel_dir).make_preferred();
    // Ostatni krok to manifest nowej wersji: z niego sumy plików. Bez niego nie ma czego dokończyć.
    const auto bytes = infra::load_manifest(root_.data(), steps->back().path, mf::kMaxDocumentBytes);
    const auto manifest = bytes ? mf::parse_manifest(*bytes) : mf::parse_manifest("");
    std::map<std::string, const mf::File*> wanted;
    if (manifest) {
        for (const mf::File& f : manifest->files) {
            wanted.emplace(f.path, &f);
        }
    }
    bool intact = manifest.has_value();
    std::vector<mf::File> check;
    std::uint64_t total = 0;
    for (const infra::JournalStep& st : *steps) {
        if (st.op != "move") {
            continue;
        }
        const auto it = wanted.find(st.path);
        if (it == wanted.end()) {
            intact = false;
            break;
        }
        mf::File f = *it->second;
        std::error_code ec;
        if (fs::exists(with_suffix(file_in(dir, f.path), ".es-new"), ec)) {
            f.path += ".es-new";
        } else if (keep_existing(dir, f)) {
            continue;  // już wstawiony, gracz mógł go zmienić
        }
        total += f.size;
        check.push_back(std::move(f));
    }
    FileCheck checker(options, total);
    for (const mf::File& f : check) {
        if (!intact) {
            break;
        }
        intact = checker.matches(dir, f);
        if (checker.stopped) {
            return std::unexpected(std::move(*checker.stopped));
        }
    }
    if (intact) {
        return replay(package_id, job_id);
    }
    if (auto dropped = store_.abandon_update(package_id, job_id); !dropped) {
        return from_db(dropped.error());
    }
    return {};
}

// Kroki dziennika są idempotentne: powtórzenie po awarii daje ten sam stan (§6.3 pkt 5).
ClientResult<void> PackageInstaller::replay(const std::string& package_id, std::int64_t job_id) {
    auto found = store_.find(package_id);
    if (!found) {
        return from_db(found.error());
    }
    if (!*found) {
        return fail(ClientErrc::protocol, "dziennik aktualizacji bez pakietu " + package_id);
    }
    const fs::path dir = root_.root / common::path_of((*found)->rel_dir).make_preferred();
    auto steps = store_.pending_steps(job_id);
    if (!steps) {
        return from_db(steps.error());
    }
    std::error_code ec;
    for (const infra::JournalStep& st : *steps) {
        if (st.op == "move") {
            const fs::path target = file_in(dir, st.path);
            const fs::path tmp = with_suffix(target, ".es-new");
            for (const fs::path& x : {tmp, target}) {
                if (auto safe = no_reparse(dir, x); !safe) {
                    return safe;
                }
            }
            if (fs::exists(tmp, ec)) {
                clear_readonly(target);
                if (const auto moved = common::move_durable(tmp, target)) {
                    return fail(ClientErrc::disk, "podmiana " + st.path + ": " + moved.message());
                }
            }
        } else if (st.op == "case") {
            // Katalogi po drodze, potem plik; nazwy różnią się tylko wielkością liter, więc powtórzenie po
            // awarii niczego nie psuje (zmiana na tę samą nazwę).
            const auto nl = st.path.find('\n');
            const fs::path from = file_in({}, st.path.substr(0, nl));
            const fs::path to = file_in({}, st.path.substr(nl + 1));
            for (const fs::path& x : {dir / from, dir / to}) {
                if (auto safe = no_reparse(dir, x); !safe) {
                    return safe;
                }
            }
            fs::path base = dir;
            auto f = from.begin();
            for (auto t = to.begin(); t != to.end() && f != from.end(); ++t, ++f) {
                const auto moved = *f == *t ? std::error_code() : common::move_durable(base / *f, base / *t);
                if (moved && moved != std::errc::no_such_file_or_directory) {
                    return fail(ClientErrc::disk, "zmiana wielkości liter " + st.path.substr(nl + 1));
                }
                base /= *t;
            }
        } else if (st.op == "remove") {
            const fs::path target = file_in(dir, st.path);
            if (auto safe = no_reparse(dir, target); !safe) {
                return safe;
            }
            remove_file_clear_ro(target, ec);
            if (ec) {
                return fail(ClientErrc::disk, "usuwanie " + st.path + ": " + es::common::error_text(ec));
            }
            remove_empty_parents(target.parent_path(), dir);
        } else if (st.op == "commit") {
            const auto msha = crypto::sha256_from_hex(st.path);
            if (!msha) {
                return fail(ClientErrc::storage, "dziennik aktualizacji: zły manifest");
            }
            if (auto c = store_.commit_update(package_id, job_id, *msha, now_ms()); !c) {
                return from_db(c.error());
            }
            continue;  // dziennik usunięty razem z zadaniem
        }
        if (auto d = store_.step_done(job_id, st.seq); !d) {
            return from_db(d.error());
        }
    }
    return {};
}

ClientResult<void> PackageInstaller::recover(const InstallOptions& options) {
    auto jobs = store_.update_jobs();
    if (!jobs) {
        return from_db(jobs.error());
    }
    ClientResult<void> first;  // zajęty plik jednego pakietu nie wstrzymuje pozostałych
    for (const auto& job : *jobs) {
        if (!job.journaled) {
            // Pliki `.es-new` przerwanej budowy zostają: następna aktualizacja tworzy je od zera,
            // deinstalacja usuwa.
            if (auto d = store_.drop_job(job.id); !d) {
                return from_db(d.error());
            }
            continue;
        }
        if (auto r = finish_journal(job.package_id, job.id, options); !r && first) {
            first = std::move(r);
        }
    }
    return first;
}

}  // namespace es::cli::app
