#include "es/srv/gog/gog_ingest.hpp"

#include "es/crypto/hex.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/app/db_lock.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <tuple>
#include <utility>

namespace es::srv::gog {
namespace {

namespace json = boost::json;
namespace fs = std::filesystem;
using app::JobOutcome;
using app::JobStep;

constexpr std::string_view kStoreFormat = "es-server-gog-store";

JobStep retry(std::string why) {
    return {JobOutcome::retry, std::move(why)};
}

JobStep more() {
    return {JobOutcome::more, {}};
}

std::span<const std::uint8_t> as_u8(std::string_view s) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};  // NOLINT(*-reinterpret-cast)
}

std::optional<std::string> read_all(const fs::path& p, std::uintmax_t max) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
    if (size < 0 || static_cast<std::uintmax_t>(size) > max) {
        return std::nullopt;
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    in.seekg(0);
    if (!in.read(out.data(), size)) {
        return std::nullopt;
    }
    return out;
}

fs::path manifest_rel(const std::string& id) {
    return fs::path("manifests") / "depot" / id.substr(0, 2) / id.substr(2, 2) / (id + ".json");
}

std::string hex_of(const crypto::Md5Digest& d) {
    return crypto::to_hex(d);
}

constexpr std::size_t kRecord =
    1 + sizeof(crypto::Sha256Digest);  // `files.bin`: 0 chunki / 1 wycinek SFC + SHA-256

// Wynik pracy nad jednym brakującym chunkiem bez bazy.
struct Fetched {
    std::optional<infra::GogChunk> chunk;
    api::ErrorCode error = api::ErrorCode::upstream_unavailable;
    std::string what;
};

}  // namespace

GogIngest::GogIngest(infra::Database& db, GogApi& api, infra::ContentStore& store, GogTransport cdn,
                     std::function<std::int64_t()> now)
    : gog_(db), api_(&api), store_(&store), cdn_(std::move(cdn)), now_(std::move(now)) {}

bool GogIngest::store_ready(const fs::path& root) {
    const auto text = read_all(root / "archive.json", 4096);
    if (!text) {
        return false;
    }
    boost::system::error_code ec;
    const json::value v = json::parse(*text, ec);
    const json::object* o = ec ? nullptr : v.if_object();
    const json::value* format = o == nullptr ? nullptr : o->if_contains("format");
    const json::value* version = o == nullptr ? nullptr : o->if_contains("version");
    return format != nullptr && format->is_string() && format->get_string() == kStoreFormat &&
           version != nullptr && version->is_int64() && version->get_int64() == 1;
}

bool GogIngest::create_store(const fs::path& root) {
    std::error_code ec;
    fs::create_directories(root, ec);
    std::ofstream out(root / "archive.json", std::ios::binary | std::ios::trunc);
    out << R"({"format":"es-server-gog-store","version":1})";
    out.close();
    return out.good() && store_ready(root);
}

bool GogIngest::ready() const {
    return store_->gog_root() && store_ready(*store_->gog_root());
}

fs::path GogIngest::work_dir(const std::string& pid) const {
    return *store_->gog_root() / "work" / pid;
}

JobStep GogIngest::fail(const std::string& pid, api::ErrorCode code, const std::string& what) {
    if (code == api::ErrorCode::upstream_unavailable) {
        return retry("GOG niedostępny: " + what);
    }
    work_.reset();
    if (auto r = gog_.set_error(pid, what); !r) {
        return retry("baza: " + r.error().message);
    }
    if (code == api::ErrorCode::gog_auth_required) {
        return {JobOutcome::fatal, "konto GOG wymaga logowania"};
    }
    return {JobOutcome::fatal, what};
}

JobStep GogIngest::ingest(app::JobContext& ctx) {
    const std::string pid = ctx.job().target;
    if (!ready()) {
        return {JobOutcome::fatal, "brak magazynu GOG"};
    }
    auto phase = ctx.checkpoint("phase");
    if (!phase) {
        return retry("baza: " + phase.error().message);
    }
    if (!*phase) {
        return start(ctx, pid);
    }
    if (**phase == "chunks") {
        return chunks(ctx, pid);
    }
    return finish(ctx, pid);
}

// ------------------------------------------------------------------------------------------------- start
JobStep GogIngest::start(app::JobContext& ctx, const std::string& pid) {
    work_.reset();
    auto product = gog_.product(pid);
    if (!product) {
        return retry("baza: " + product.error().message);
    }
    if (!*product || !(*product)->owned || (*product)->kind != "game") {
        return {JobOutcome::fatal, "produkt nie jest posiadaną grą"};
    }
    auto build_id = gog_.new_build(pid);
    if (!build_id) {
        return retry("baza: " + build_id.error().message);
    }
    if (!*build_id) {
        return {JobOutcome::done, {}};  // nic nowego do pobrania
    }
    auto builds = api_->builds(pid);
    if (!builds) {
        return fail(pid, builds.error(), "lista buildów");
    }
    const auto build = std::ranges::find(*builds, **build_id, &infra::GogBuild::build_id);
    if (build == builds->end()) {
        return fail(pid, api::ErrorCode::unsupported_format, "build zniknął z listy GOG");
    }
    if (build->generation == 1) {
        return fail(pid, api::ErrorCode::unsupported_format, "build v1: pobieranie w kroku 5a-6");
    }
    const auto meta_path = galaxy_path(std::string_view(build->link).substr(build->link.rfind('/') + 1));
    if (!meta_path || build->link != std::string(kMetaPrefix) + *meta_path) {
        return fail(pid, api::ErrorCode::unsupported_format, "niepoprawny adres meta buildu");
    }
    auto dlcs = gog_.owned_dlcs(pid);
    if (!dlcs) {
        return retry("baza: " + dlcs.error().message);
    }

    // Sieć i dysk bez blokady: meta, manifesty depotów, zapis do magazynu.
    struct Fetch {
        std::optional<BuildMeta> meta;
        std::string meta_text;
        std::vector<std::string> depots;  // wybrane manifesty
        api::ErrorCode error = api::ErrorCode::upstream_unavailable;
        std::string what;
    };
    const Fetch got = app::DbLock::unlocked([&]() -> Fetch {
        Fetch f;
        const auto get = [&](const std::string& url, std::size_t limit) -> GogResult<json::value> {
            net::PublicRequest req;
            req.url = url;
            auto res = cdn_(req);
            if (!res || res->result_int() != 200) {
                return std::unexpected(api::ErrorCode::upstream_unavailable);
            }
            return decode_document(as_u8(res->body()), limit);
        };
        auto meta_doc = get(build->link, kMaxMetaBytes);
        if (!meta_doc) {
            f.error = meta_doc.error();
            f.what = "meta buildu";
            return f;
        }
        const json::value clean_meta = strip_secrets(*meta_doc);
        auto meta = parse_meta(clean_meta);
        if (!meta) {
            f.error = meta.error();
            f.what = "meta buildu";
            return f;
        }
        for (const MetaDepot& d : meta->depots) {
            const bool mine = d.product_id == pid || std::ranges::binary_search(*dlcs, d.product_id);
            if (mine && std::ranges::find(f.depots, d.manifest) == f.depots.end()) {
                f.depots.push_back(d.manifest);
            }
        }
        for (const std::string& id : f.depots) {
            auto doc = get(std::string(kManifestBase) + *galaxy_path(id), kMaxDepotManifestBytes);
            if (!doc) {
                f.error = doc.error();
                f.what = "manifest depotu " + id;
                return f;
            }
            const json::value clean = strip_secrets(*doc);
            if (auto files = parse_depot_manifest(clean); !files) {
                f.error = files.error();
                f.what = "manifest depotu " + id;
                return f;
            }
            const std::string text = json::serialize(clean);
            if (!store_->write_gog_file(manifest_rel(id), as_u8(text))) {
                f.error = api::ErrorCode::internal;
                f.what = "zapis manifestu depotu";
                return f;
            }
        }
        f.meta_text = json::serialize(clean_meta);
        f.meta = std::move(*meta);
        return f;
    });
    if (!got.meta) {
        return fail(pid, got.error, got.what);
    }
    const fs::path work = work_dir(pid);
    std::error_code ec;
    fs::remove_all(work, ec);
    if (!store_->write_gog_file(fs::path("work") / pid / "meta.json", as_u8(got.meta_text))) {
        return retry("zapis stanu pobierania");
    }
    std::string list;
    for (const std::string& id : got.depots) {
        list += list.empty() ? id : "," + id;
    }
    for (const auto& [k, v] : {std::pair<std::string_view, std::string_view>{"build", **build_id},
                               {"depots", list},
                               {"label", build->version_name},
                               {"phase", "chunks"}}) {
        if (auto r = ctx.set_checkpoint(k, v); !r) {
            return retry("baza: " + r.error().message);
        }
    }
    return more();
}

// --------------------------------------------------------------------------------------- stan z dysku
GogResult<const GogIngest::Work*> GogIngest::load(app::JobContext& ctx, const std::string& pid) {
    if (work_ && work_->job == ctx.job().id) {
        return &*work_;
    }
    work_.reset();
    auto build = ctx.checkpoint("build");
    auto depots = ctx.checkpoint("depots");
    if (!build || !depots || !*build || !*depots) {
        return std::unexpected(api::ErrorCode::internal);
    }
    Work w;
    w.job = ctx.job().id;
    w.build = **build;
    auto loaded = app::DbLock::unlocked([&]() -> GogResult<void> {
        const auto meta_text = read_all(work_dir(pid) / "meta.json", kMaxMetaBytes);
        boost::system::error_code ec;
        const json::value meta_doc = meta_text ? json::parse(*meta_text, ec) : json::value{};
        auto meta =
            meta_text && !ec ? parse_meta(meta_doc) : std::unexpected(api::ErrorCode::unsupported_format);
        if (!meta) {
            return std::unexpected(meta.error());
        }
        w.install_dir = meta->install_dir;
        w.title = pid;
        for (const auto& [p, name] : meta->product_names) {
            if (p == pid && !name.empty()) {
                w.title = name;
            }
        }
        std::map<std::string, Unit> units;
        std::string_view rest = **depots;
        while (!rest.empty()) {
            const std::string id(rest.substr(0, rest.find(',')));
            rest = rest.find(',') == std::string_view::npos ? std::string_view{}
                                                            : rest.substr(rest.find(',') + 1);
            const auto d = std::ranges::find(meta->depots, id, &MetaDepot::manifest);
            const auto text = read_all(*store_->gog_root() / manifest_rel(id), kMaxDepotManifestBytes);
            if (d == meta->depots.end() || !text) {
                return std::unexpected(api::ErrorCode::unsupported_format);
            }
            const json::value doc = json::parse(*text, ec);
            auto content =
                ec ? std::unexpected(api::ErrorCode::unsupported_format) : parse_depot_manifest(doc);
            if (!content) {
                return std::unexpected(content.error());
            }
            const std::size_t box = w.containers.size();
            if (!content->sfc.empty()) {
                w.containers.push_back(std::move(content->sfc));
            }
            for (CdnFile& f : content->files) {
                f.container = box;  // każdy depot ma własny kontener (offsety `sfcRef` wskazują w niego)
            }
            const std::string key = unit_key(*d);
            auto [it, fresh] = units.try_emplace(key);
            if (fresh) {
                it->second.depot = *d;
                it->second.key = key;
            }
            std::ranges::move(content->files, std::back_inserter(it->second.files));
        }
        for (auto& [k, u] : units) {
            w.units.push_back(std::move(u));
        }
        for (std::size_t i = 0; i < w.units.size(); ++i) {
            for (std::size_t j = 0; j < w.units[i].files.size(); ++j) {
                w.order.emplace_back(i, j);
            }
        }
        return {};
    });
    if (!loaded) {
        return std::unexpected(loaded.error());
    }
    work_ = std::move(w);
    return &*work_;
}

// ------------------------------------------------------------------------------------------------ chunki
std::optional<JobStep> GogIngest::ensure(const std::string& pid, const std::vector<CdnChunk>& want,
                                         std::map<ChunkKey, infra::StoredChunk>& known) {
    // Pod blokadą: co już jest w bazie, czego brak.
    std::vector<CdnChunk> missing;
    for (const CdnChunk& c : want) {
        if (known.contains(key_of(c)) || std::ranges::find(missing, key_of(c), [](const CdnChunk& m) {
                                             return key_of(m);
                                         }) != missing.end()) {
            continue;
        }
        auto sha = store_->find_gog_chunk(c.md5c, c.csize, c.size);
        if (!sha) {
            return retry("baza: " + sha.error().message);
        }
        auto stored =
            *sha ? store_->find_chunk(**sha) : infra::ContentResult<std::optional<infra::StoredChunk>>{};
        if (!stored) {
            return retry("baza: " + stored.error().message);
        }
        if (*stored) {
            known.emplace(key_of(c), **stored);
        } else {
            missing.push_back(c);
        }
    }
    if (missing.empty()) {
        return std::nullopt;
    }
    auto links = api_->secure_link(pid);
    if (!links) {
        return fail(pid, links.error(), "secure_link");
    }
    if (links->empty()) {
        return fail(pid, api::ErrorCode::unsupported_format, "secure_link bez adresu https");
    }
    const std::vector<std::string> bases = std::move(*links);

    // Bez blokady: plik w magazynie albo CDN, weryfikacja, zapis; do `kParallel` naraz.
    std::vector<Fetched> fetched = app::DbLock::unlocked([&] {
        const auto one = [&](const CdnChunk& c) -> Fetched {
            Fetched f;
            const std::string hex = hex_of(c.md5c);
            if (const auto local =
                    read_all(*store_->gog_root() / infra::ContentStore::gog_chunk_rel(c.md5c), c.csize)) {
                if (auto ok = infra::ContentStore::verify_gog_chunk(as_u8(*local), c.md5c, c.size, c.md5)) {
                    f.chunk = *ok;
                    return f;
                }
            }
            for (const std::string& base : bases) {
                net::PublicRequest req;
                req.url = base + "/" + *galaxy_path(hex);
                auto res = cdn_(req);
                if (!res || res->result_int() != 200) {
                    continue;
                }
                if (res->body().size() != c.csize) {
                    f.error = api::ErrorCode::unsupported_format;
                    f.what = "chunk " + hex + ": rozmiar niezgodny z manifestem";
                    return f;
                }
                auto ok = infra::ContentStore::verify_gog_chunk(as_u8(res->body()), c.md5c, c.size, c.md5);
                if (!ok) {
                    f.error = api::ErrorCode::unsupported_format;
                    f.what = "chunk " + hex + ": " + ok.error().message;
                    return f;
                }
                if (!store_->write_gog_chunk(c.md5c, as_u8(res->body()))) {
                    f.error = api::ErrorCode::internal;
                    f.what = "zapis chunka " + hex;
                    return f;
                }
                f.chunk = *ok;
                return f;
            }
            f.what = "chunk " + hex;
            return f;
        };
        std::vector<Fetched> out(missing.size());
        for (std::size_t i = 0; i < missing.size(); i += kParallel) {
            std::vector<std::future<Fetched>> group;
            for (std::size_t j = i; j < std::min(missing.size(), i + kParallel); ++j) {
                group.push_back(std::async(std::launch::async, one, std::cref(missing[j])));
            }
            for (std::size_t j = 0; j < group.size(); ++j) {
                out[i + j] = group[j].get();
            }
        }
        return out;
    });
    for (std::size_t i = 0; i < fetched.size(); ++i) {
        if (!fetched[i].chunk) {
            return fail(pid, fetched[i].error, fetched[i].what);
        }
        const infra::GogChunk got = *fetched[i].chunk;
        if (auto r = store_->record_gog_chunk(got); !r) {
            return retry("baza: " + r.error().message);
        }
        auto stored = store_->find_chunk(got.sha256);
        if (!stored || !*stored) {
            return retry("baza: chunk po zapisie");
        }
        known.emplace(key_of(missing[i]), **stored);
    }
    return std::nullopt;
}

JobStep GogIngest::chunks(app::JobContext& ctx, const std::string& pid) {
    auto loaded = load(ctx, pid);
    if (!loaded) {
        return fail(pid, loaded.error(), "stan pobierania");
    }
    const Work& w = **loaded;
    const auto file_at = [&w](std::size_t i) -> const CdnFile& {
        return w.units[w.order[i].first].files[w.order[i].second];
    };
    const fs::path results = work_dir(pid) / "files.bin";
    std::string done =
        read_all(results, std::uintmax_t{manifest::kMaxFiles} * kRecord).value_or(std::string{});
    if (done.size() % kRecord != 0) {  // urwany zapis: ostatni plik liczony od nowa
        done.resize(done.size() - (done.size() % kRecord));
        std::ofstream(results, std::ios::binary | std::ios::trunc)
            .write(done.data(), static_cast<std::streamsize>(done.size()));
    }
    const std::size_t pos = done.size() / kRecord;
    const std::size_t total = w.order.size();
    std::size_t end = pos;
    std::uint64_t bytes = 0;
    while (end < total && end - pos < kBatchFiles && (end == pos || bytes < kBatchBytes)) {
        if (!file_at(end).sfc) {
            for (const CdnChunk& c : file_at(end).chunks) {
                bytes += c.csize;
            }
        }
        ++end;
    }

    // Chunki zwykłych plików i kontenerów SFC paczki (mikrochunki plików z `sfcRef` nie są pobierane).
    std::vector<std::size_t> boxes;
    std::vector<CdnChunk> want;
    for (std::size_t i = pos; i < end; ++i) {
        const CdnFile& f = file_at(i);
        if (!f.sfc) {
            want.insert(want.end(), f.chunks.begin(), f.chunks.end());
        } else if (f.sfc->size > 0 && std::ranges::find(boxes, f.container) == boxes.end()) {
            boxes.push_back(f.container);
            want.insert(want.end(), w.containers[f.container].begin(), w.containers[f.container].end());
        }
    }
    std::map<ChunkKey, infra::StoredChunk> known;
    if (auto failed = ensure(pid, want, known)) {
        return *failed;
    }

    // Bez blokady: kontener po kontenerze rozpakowany w pamięci, wycinki sprawdzone z manifestem.
    struct Box {
        crypto::Sha256Digest id{};
        std::uint64_t size = 0;
        std::vector<crypto::Sha256Digest> parts;
        std::vector<infra::SfcSlice> slices;
    };
    std::map<std::size_t, std::optional<crypto::Sha256Digest>>
        slice_of;  // plik → SHA-256 wycinka (brak = zapas)
    auto opened = app::DbLock::unlocked([&]() -> infra::ContentResult<std::vector<Box>> {
        std::vector<Box> out;
        for (const std::size_t b : boxes) {
            Box box;
            std::vector<std::uint8_t> data;
            for (const CdnChunk& c : w.containers[b]) {
                const infra::StoredChunk& sc = known.at(key_of(c));
                auto part = store_->read_chunk_data(sc);
                if (!part) {
                    return std::unexpected(part.error());
                }
                box.parts.push_back(sc.sha256);
                data.insert(data.end(), part->begin(), part->end());
            }
            box.size = data.size();
            box.id = crypto::sha256(data);
            for (std::size_t i = pos; i < end; ++i) {
                const CdnFile& f = file_at(i);
                if (!f.sfc || f.sfc->size == 0 || f.container != b) {
                    continue;
                }
                if (!slice_matches(f, data)) {
                    slice_of[i] = std::nullopt;
                    continue;
                }
                const auto sha = crypto::sha256(std::span(data).subspan(f.sfc->offset, f.sfc->size));
                box.slices.push_back({sha, f.sfc->offset, f.sfc->size});
                slice_of[i] = sha;
            }
            out.push_back(std::move(box));
        }
        return out;
    });
    if (!opened) {
        return retry("kontener SFC: " + opened.error().message);
    }
    for (const Box& box : *opened) {
        if (box.slices.empty()) {
            continue;
        }
        if (auto r = store_->record_sfc(box.id, box.size, box.parts, box.slices); !r) {
            return retry("baza: " + r.error().message);
        }
    }
    // Wycinek niezgodny z manifestem: ten plik dostaje swoje mikrochunki (decyzja użytkownika 2026-12-08).
    std::vector<CdnChunk> spare;
    for (const auto& [i, sha] : slice_of) {
        if (sha) {
            continue;
        }
        if (file_at(i).chunks.empty()) {
            return fail(pid, api::ErrorCode::unsupported_format, "wycinek SFC niezgodny: " + file_at(i).path);
        }
        std::cerr << "es-server: GOG " << pid
                  << ": wycinek SFC niezgodny, plik pobierany osobno: " << file_at(i).path << '\n';
        spare.insert(spare.end(), file_at(i).chunks.begin(), file_at(i).chunks.end());
    }
    if (auto failed = ensure(pid, spare, known)) {
        return *failed;
    }

    // Bez blokady: rekord każdego pliku — wycinek SFC albo SHA-256 z treści chunków (sprawdzanych przy
    // odczycie).
    auto written = app::DbLock::unlocked([&]() -> infra::ContentResult<void> {
        std::string out;
        for (std::size_t i = pos; i < end; ++i) {
            const CdnFile& f = file_at(i);
            const auto slice = slice_of.find(i);
            crypto::Sha256Digest d{};
            char kind = 0;
            if (f.sfc && f.sfc->size == 0) {
                kind = 1;
                d = crypto::sha256(std::string_view{});
            } else if (slice != slice_of.end() && slice->second) {
                kind = 1;
                d = *slice->second;
            } else {
                crypto::Sha256 h;
                for (const CdnChunk& c : f.chunks) {
                    auto data = store_->read_chunk_data(known.at(key_of(c)));
                    if (!data) {
                        return std::unexpected(data.error());
                    }
                    h.update(*data);
                }
                d = h.finalize();
            }
            out.push_back(kind);
            out.append(reinterpret_cast<const char*>(d.data()), d.size());  // NOLINT(*-reinterpret-cast)
        }
        std::ofstream f(results, std::ios::binary | std::ios::app);
        f.write(out.data(), static_cast<std::streamsize>(out.size()));
        f.close();
        if (!f) {
            return std::unexpected(infra::ContentError{infra::ContentErrc::io_error, "zapis files.bin"});
        }
        return {};
    });
    if (!written) {
        return retry("chunki: " + written.error().message);
    }
    if (auto r = ctx.set_progress(static_cast<std::int64_t>(end), static_cast<std::int64_t>(total)); !r) {
        return retry("baza: " + r.error().message);
    }
    if (end == total) {
        if (auto r = ctx.set_checkpoint("phase", "finish"); !r) {
            return retry("baza: " + r.error().message);
        }
    }
    return more();
}

// ------------------------------------------------------------------------------------------------- koniec
JobStep GogIngest::finish(app::JobContext& ctx, const std::string& pid) {
    auto loaded = load(ctx, pid);
    if (!loaded) {
        return fail(pid, loaded.error(), "stan pobierania");
    }
    const Work& w = **loaded;
    const auto shas = read_all(work_dir(pid) / "files.bin", w.order.size() * kRecord);
    if (!shas || shas->size() != w.order.size() * kRecord) {
        return fail(pid, api::ErrorCode::internal, "niepełny files.bin");
    }
    std::map<ChunkKey, crypto::Sha256Digest> chunk_sha;
    manifest::EsIndex index;
    index.package_kind = api::PackageKind::gog_game;
    index.package_id = "gog:" + pid;
    auto label = ctx.checkpoint("label");
    index.release_label = label && *label && !(*label)->empty() ? **label : w.build;
    index.source_type = api::ReleaseSourceType::gog_build;
    index.source_fields = json::object{{"build_id", w.build}};
    index.install_dir = w.install_dir;
    std::size_t at = 0;
    for (const Unit& u : w.units) {
        std::vector<manifest::File> files;
        files.reserve(u.files.size());
        for (const CdnFile& cf : u.files) {
            manifest::File f;
            f.path = cf.path;
            const char* rec = shas->data() + (at++ * kRecord);       // NOLINT(*-pointer-arithmetic)
            std::memcpy(f.sha256.data(), rec + 1, f.sha256.size());  // NOLINT(*-pointer-arithmetic)
            if (cf.support) {
                f.flags.push_back(api::FileFlag::support);
            }
            if (rec[0] == 1) {  // wycinek SFC: jeden chunk `comp: none` z treścią pliku (es-manifest-v1 §3)
                f.size = cf.sfc ? cf.sfc->size : 0;
                if (f.size > 0) {
                    f.chunks.push_back({f.sha256, 0, f.size, f.size, api::ChunkCompression::none});
                }
                files.push_back(std::move(f));
                continue;
            }
            for (const CdnChunk& c : cf.chunks) {
                auto it = chunk_sha.find(key_of(c));
                if (it == chunk_sha.end()) {
                    auto sha = store_->find_gog_chunk(c.md5c, c.csize, c.size);
                    if (!sha || !*sha) {
                        return retry("baza: chunk bez wiersza");
                    }
                    it = chunk_sha.emplace(key_of(c), **sha).first;
                }
                f.chunks.push_back({it->second, f.size, c.size, c.csize, api::ChunkCompression::zlib});
                f.size += c.size;
            }
            files.push_back(std::move(f));
        }
        auto m = manifest::make_manifest({api::UnitKind::depot, u.key}, std::move(files));
        if (!m) {
            return fail(pid, api::ErrorCode::unsupported_format, "manifest jednostki: " + m.error().detail);
        }
        const std::string canonical = manifest::serialize(*m);
        if (auto r = store_->put_manifest(canonical); !r) {
            return fail(pid, api::ErrorCode::unsupported_format, "manifest jednostki: " + r.error().message);
        }
        manifest::IndexUnit unit = manifest::describe_unit(*m, canonical);
        unit.languages = u.depot.languages;
        unit.product_id = u.depot.product_id;
        unit.os = "windows";
        unit.bitness = u.depot.bitness;
        index.units.push_back(std::move(unit));
    }
    if (auto v = manifest::validate(index); !v) {
        return fail(pid, api::ErrorCode::unsupported_format, "indeks: " + v.error().detail);
    }
    const std::string canonical = manifest::serialize(index);
    const std::int64_t now = now_();
    auto version = store_->stage_version(canonical, index.package_id, w.title, now);
    if (!version) {
        return fail(pid, api::ErrorCode::unsupported_format, "wersja: " + version.error().message);
    }
    auto current = store_->current_index(index.package_id);
    if (!current) {
        return retry("baza: " + current.error().message);
    }
    // Ponowienie po udanym `commit_version` (stage zwraca istniejącą wersję): drugi commit byłby `invalid`.
    if (*current != manifest::document_hash(canonical)) {
        if (auto r = store_->commit_version(*version, now, kGraceMs); !r) {
            return retry("wersja: " + r.error().message);
        }
    }
    if (auto r = gog_.finish_ingest(pid, w.build); !r) {
        return retry("baza: " + r.error().message);
    }
    work_.reset();
    std::error_code ec;
    fs::remove_all(work_dir(pid), ec);
    return {JobOutcome::done, {}};
}

}  // namespace es::srv::gog
