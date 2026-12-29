// Pobieranie gier GOG v2 (5a-4): pełne pobranie małej gry z posiadanym i nieposiadanym DLC, wznowienie,
// dedupe, R5-02/03/05/06, ścieżki, serwowanie i GC chunków `gog_chunk`, weryfikacja w tle (5b-4a). Atrapa API
// GOG z fake_gog.hpp, atrapa CDN to mapa adres → bajty.
#include "fake_gog.hpp"

#include "es/crypto/hex.hpp"
#include "es/manifest/inflate.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/app/games.hpp"
#include "es/srv/gog/gog_ingest.hpp"
#include "es/srv/gog/gog_library.hpp"
#include "es/srv/gog/gog_sync.hpp"
#include "es/srv/gog/gog_verify.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/game_store.hpp"
#include "es/srv/infra/job_store.hpp"
#include "es/srv/infra/library_store.hpp"
#include "es/srv/infra/media_store.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <windows.h>
#include <zlib.h>

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <mutex>

using namespace es_gog_test;
using es::api::ServerJobKind;
using es::api::ServerJobState;
namespace json = boost::json;

namespace {

std::string deflate_text(std::string_view data, int level = 6) {
    uLongf len = compressBound(static_cast<uLong>(data.size()));
    std::string out(len, '\0');
    REQUIRE(compress2(reinterpret_cast<Bytef*>(out.data()), &len,   // NOLINT(*-reinterpret-cast)
                      reinterpret_cast<const Bytef*>(data.data()),  // NOLINT(*-reinterpret-cast)
                      static_cast<uLong>(data.size()), level) == Z_OK);
    out.resize(len);
    return out;
}

std::string md5_hex(std::string_view s) {
    return es::crypto::to_hex(es::crypto::md5(s));
}

std::string galaxy(const std::string& h) {
    return h.substr(0, 2) + "/" + h.substr(2, 2) + "/" + h;
}

struct Chunk {
    std::string data;
    std::string z = deflate_text(data);
    std::string md5c = md5_hex(z);
    json::object entry() const {
        return {{"md5", md5_hex(data)},
                {"size", data.size()},
                {"compressedMd5", md5c},
                {"compressedSize", z.size()}};
    }
};

json::object file(const std::string& path, const std::vector<const Chunk*>& chunks,
                  const std::vector<std::string>& flags = {}) {
    json::array cs;
    for (const Chunk* c : chunks) {
        cs.push_back(c->entry());
    }
    json::object o{{"type", "DepotFile"}, {"path", path}, {"chunks", cs}};
    if (!flags.empty()) {
        o["flags"] = json::value_from(flags);
    }
    return o;
}

const std::string kPid = "10";
const std::string kBuild = "111";
const std::string kMetaHash = "0123456789abcdef0123456789abcdef";
const std::string kMetaUrl = "https://cdn.gog.com/content-system/v2/meta/" + galaxy(kMetaHash);
const std::string kSecureUrl =
    "https://content-system.gog.com/products/10/secure_link?_version=2&generation=2&path=/";
const std::string kCdnBase = "https://gog-cdn-fastly.gog.com/content-system/v2/store/10/sig=abc/";
// DLC 20 ma własny secure_link (jak Kingdom Come: podpis gry nie otwiera chunków DLC).
const std::string kSecureUrl20 =
    "https://content-system.gog.com/products/20/secure_link?_version=2&generation=2&path=/";
const std::string kCdnBase20 = "https://gog-cdn-fastly.gog.com/content-system/v2/store/20/sig=dlc/";
const std::string kM1 = "11111111111111111111111111111111";
const std::string kM2 = "22222222222222222222222222222222";
const std::string kM3 = "33333333333333333333333333333333";
const std::string kD1 = "d1d1d1d1d1d1d1d1d1d1d1d1d1d1d1d1";  // MSVC2017: instalator
const std::string kD2 = "d2d2d2d2d2d2d2d2d2d2d2d2d2d2d2d2";  // DOSBox074: pliki do katalogu gry
const std::string kD3 = "d3d3d3d3d3d3d3d3d3d3d3d3d3d3d3d3";  // ISI: internal
const std::string kDepRepoUrl = "https://gog-cdn-fastly.gog.com/content-system/v2/dependencies/meta/" +
                                galaxy("abababababababababababababababab");
const std::string kDepRepoPage = "https://content-system.gog.com/dependencies/repository?generation=2";
const std::string kDepLinkPage =
    "https://content-system.gog.com/open_link?generation=2&_version=2&path=/dependencies/store/";
const std::string kDepBase = "https://gog-cdn-fastly.gog.com/content-system/v2/dependencies/store";

std::string dep_manifest_url(const std::string& id) {
    return std::string(kDependencyMetaBase) + galaxy(id);
}

std::string manifest_url(const std::string& id) {
    return "https://gog-cdn-fastly.gog.com/content-system/v2/meta/" + galaxy(id);
}

es::net::Response range_reply(const std::string& data, const es::net::PublicRequest& r) {
    std::string range;
    for (const auto& [k, v] : r.headers) {
        if (k == "Range") {
            range = v;
        }
    }
    REQUIRE(range.starts_with("bytes="));
    const auto dash = range.find('-');
    const std::uint64_t first = std::stoull(range.substr(6, dash - 6));
    // Zakres poza końcem pliku przycinany jak w prawdziwym CDN.
    const std::uint64_t last = std::min<std::uint64_t>(std::stoull(range.substr(dash + 1)), data.size() - 1);
    REQUIRE(first <= last);
    auto res = reply(206, data.substr(first, last - first + 1));
    res.set(
        boost::beast::http::field::content_range,
        "bytes " + std::to_string(first) + "-" + std::to_string(last) + "/" + std::to_string(data.size()));
    return res;
}

struct Fixture {
    Dir dir{"es_gog_ingest_"};
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    std::int64_t clock = 100 * kDay;
    FakeGog gog;
    GogTransport transport = [this](const es::net::PublicRequest& r) { return gog(r); };
    GogAuth auth{db, secrets, transport, [this] { return clock; }};
    GogApi api{auth, transport};
    JobStore jobs{db};
    ContentStore store{dir.path / "store", db};
    std::map<std::string, std::string> cdn;  // adres → treść 200
    std::map<std::string, int> cdn_hits;
    std::set<std::string> cdn_down;            // adres → 503
    std::map<std::string, int> cdn_flaky;      // adres → ile pierwszych zapytań dostaje 429 (5d-15)
    std::set<std::string> cdn_gone;            // adres → 403: CDN nie wydaje pliku (5d-16)
    std::map<std::string, std::string> blobs;  // adres `main.bin` → treść (zapytania Range → 206)
    bool blob_no_range = false;                // CDN ignoruje Range i oddaje 200 z całością
    std::mutex cdn_mu;  // GogIngest pyta CDN z kParallel wątków; liczniki i mapy atrapy pod muteksem
    GogIngest ingest{db, api, store,
                     [this](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
                         const std::lock_guard lock(cdn_mu);
                         ++cdn_hits[r.url];
                         for (const auto& [k, v] : r.headers) {
                             CHECK(k != "Authorization");  // CDN nigdy nie dostaje tokenu
                         }
                         if (cdn_down.contains(r.url)) {
                             return reply(503, "{}");
                         }
                         if (cdn_gone.contains(r.url)) {
                             return reply(403, "{}");
                         }
                         if (auto fl = cdn_flaky.find(r.url); fl != cdn_flaky.end() && fl->second > 0) {
                             --fl->second;
                             return reply(429, "{}");
                         }
                         if (auto blob = blobs.find(r.url); blob != blobs.end() && !blob_no_range) {
                             return range_reply(blob->second, r);
                         }
                         if (blob_no_range) {
                             if (auto blob = blobs.find(r.url); blob != blobs.end()) {
                                 return reply(200, blob->second);
                             }
                         }
                         auto it = cdn.find(r.url);
                         return it == cdn.end() ? reply(404, "{}") : reply(200, it->second);
                     },
                     [this] { return clock; }};
    es::srv::app::JobExecutor executor{jobs};

    Chunk a{std::string(5000, 'a') + "koniec"};
    Chunk b{"druga czesc pliku wykonywalnego"};
    Chunk c{"tekst readme"};
    Chunk d{std::string(3000, 'd')};
    Chunk e{"nieposiadane dlc"};
    json::object meta{
        {"installDirectory", "Gra Testowa"},
        {"clientId", "123"},
        {"clientSecret", "sekret-gry"},
        {"dependencies", json::array{"MSVC2017"}},
        {"products", json::array{json::object{{"productId", "10"}, {"name", "Gra"}},
                                 json::object{{"productId", "20"}, {"name", "Dodatek"}}}},
        {"depots",
         json::array{
             json::object{{"productId", "10"},
                          {"languages", json::array{"*"}},
                          {"manifest", kM1},
                          {"osBitness", json::array{"64"}}},
             json::object{{"productId", "20"}, {"languages", json::array{"en-US"}}, {"manifest", kM2}},
             json::object{{"productId", "30"}, {"languages", json::array{"*"}}, {"manifest", kM3}},
         }}};
    json::array items1{file("bin\\game.exe", {&a, &b}), file("readme.txt", {&c}, {"support"}),
                       json::object{{"type", "DepotFile"}, {"path", "empty.dat"}, {"chunks", json::array{}}},
                       json::object{{"type", "DepotDirectory"}, {"path", "saves"}}};
    json::array items2{file("dlc/data.pak", {&d, &a})};
    json::array items3{file("dlc30/x.pak", {&e})};
    Chunk msvc{"instalator msvc 2017"};
    Chunk dos{"dosbox.exe z zaleznosci"};
    json::array dep_items1{file("__redist/MSVC2017/vcredist_x86.exe", {&msvc})};
    json::array dep_items2{file("DOSBOX/dosbox.exe", {&dos})};
    json::array dep_repo{
        json::object{{"dependencyId", "MSVC2017"},
                     {"manifest", kD1},
                     {"internal", true},  // flaga ignorowana (QuickTime, AdobeAir też ją mają)
                     {"executable",
                      json::object{{"path", "__redist/MSVC2017/vcredist_x86.exe"}, {"arguments", "/q"}}}},
        json::object{{"dependencyId", "DOSBox074"},
                     {"manifest", kD2},
                     {"internal", true},
                     {"executable", json::object{{"path", ""}}}},
        json::object{{"dependencyId", "ISI"},
                     {"manifest", kD3},
                     {"internal", true},
                     {"executable", json::object{{"path", "__redist/ISI/scriptinterpreter.exe"}}}}};
    json::array sfc1;                 // chunki kontenera SFC depotu 1 (puste = brak)
    std::vector<const Chunk*> extra;  // dodatkowe chunki w atrapie CDN

    Fixture() {
        REQUIRE(GogIngest::create_store(dir.path / "store" / "gog"));
        store.set_gog_root(dir.path / "store" / "gog");
        executor.on(ServerJobKind::gog_ingest,
                    [this](es::srv::app::JobContext& ctx) { return ingest.ingest(ctx); });
        exec("INSERT INTO gog_products(product_id, kind, owned) VALUES('10', 'game', 1)");
        exec(
            "INSERT INTO gog_products(product_id, kind, owned, base_product_id) VALUES('20', 'dlc', 1, "
            "'99')");  // 5c-9: DLC przypięte w bibliotece do pakietu sklepu, nie do gry
        exec(
            "INSERT INTO gog_products(product_id, kind, owned, base_product_id) VALUES('30', 'dlc', 0, "
            "'10')");
        exec(
            "INSERT INTO gog_builds_seen(product_id, os, build_id, generation, state) "
            "VALUES('10', 'windows', '111', 2, 'new')");
        gog.pages[builds_url(kPid)] =
            R"({"items":[{"build_id":"111","generation":2,"date_published":"2024-01-02T03:04:05+0000",)"
            R"("version_name":"1.0.2","link":")" +
            kMetaUrl + R"("}]})";
        gog.pages[kSecureUrl] =
            R"({"urls":[{"endpoint_name":"akamai","url_format":"http://x.gog.com/{path}","parameters":{"path":"/"}},)"
            R"({"endpoint_name":"fastly","url_format":"{base_url}/sig=abc{path}","parameters":)"
            R"({"base_url":"https://gog-cdn-fastly.gog.com/content-system/v2/store/10","path":"/"}}]})";
        gog.pages[kSecureUrl20] =
            R"({"urls":[{"endpoint_name":"fastly","url_format":"{base_url}/sig=dlc{path}","parameters":)"
            R"({"base_url":"https://gog-cdn-fastly.gog.com/content-system/v2/store/20","path":"/"}}]})";
        gog.pages[kDepRepoPage] = R"({"repository_manifest":")" + kDepRepoUrl + R"(","generation":2})";
        gog.pages[kDepLinkPage] =
            R"({"urls":[{"endpoint_name":"fastly","url_format":")" + kDepBase + R"(","parameters":{}}]})";
        publish();
    }
    // Atrapa CDN z bieżącymi meta i manifestami (meta skompresowana, manifest 1 czysty JSON).
    void publish() {
        cdn[kMetaUrl] = deflate_text(json::serialize(meta));
        json::object depot1{{"items", items1}, {"secure_link", "x"}};
        if (!sfc1.empty()) {
            depot1["smallFilesContainer"] = json::object{{"chunks", sfc1}};
        }
        json::object m1{{"version", 2}, {"depot", depot1}};
        cdn[manifest_url(kM1)] = json::serialize(m1);
        cdn[manifest_url(kM2)] =
            deflate_text(json::serialize(json::object{{"depot", json::object{{"items", items2}}}}));
        cdn[manifest_url(kM3)] =
            deflate_text(json::serialize(json::object{{"depot", json::object{{"items", items3}}}}));
        for (const Chunk* ch : {&a, &b, &c, &e}) {
            cdn[kCdnBase + "/" + galaxy(ch->md5c)] = ch->z;
        }
        cdn[kCdnBase20 + "/" + galaxy(d.md5c)] = d.z;  // chunk tylko z DLC 20
        for (const Chunk* ch : extra) {
            cdn[kCdnBase + "/" + galaxy(ch->md5c)] = ch->z;
        }
        cdn[kDepRepoUrl] = json::serialize(json::object{{"depots", dep_repo}});
        cdn[dep_manifest_url(kD1)] =
            deflate_text(json::serialize(json::object{{"depot", json::object{{"items", dep_items1}}}}));
        cdn[dep_manifest_url(kD2)] =
            json::serialize(json::object{{"depot", json::object{{"items", dep_items2}}}});
        for (const Chunk* ch : {&msvc, &dos}) {
            cdn[kDepBase + "/" + galaxy(ch->md5c)] = ch->z;
        }
    }
    void login() {
        const auto s = auth.start();
        REQUIRE(s.has_value());
        REQUIRE(auth.finish({s->login_id, std::nullopt, std::string("kod")}, kActor).has_value());
    }
    void exec(es::db::Sql sql) {
        auto s = db.prepare(sql);
        REQUIRE(s.has_value());
        REQUIRE(s->step().has_value());
    }
    std::string col(es::db::Sql sql) {
        auto s = db.prepare(sql);
        REQUIRE(s.has_value());
        REQUIRE(s->step().value());
        return s->column_is_null(0) ? "NULL" : s->column_text(0);
    }
    es::srv::domain::Id start() {
        auto id = jobs.enqueue(ServerJobKind::gog_ingest, kPid, 0, clock, clock);
        REQUIRE(id.has_value());
        return *id;
    }
    void drain() {
        for (int n = 0;; ++n) {
            REQUIRE(n < 1000);
            auto r = executor.run_one(clock);
            REQUIRE(r.has_value());
            if (!*r) {
                return;
            }
        }
    }
    JobRecord job(es::srv::domain::Id id) {
        auto j = jobs.find(id);
        REQUIRE(j.has_value());
        REQUIRE(j->has_value());
        UNSCOPED_INFO(
            "zadanie: "
            << (*j)->error.value_or("-") << ", produkt: "
            << col("SELECT coalesce((SELECT last_error FROM gog_products WHERE product_id = '10'), '-')"));
        return **j;
    }
    es::manifest::EsIndex index() {
        auto sha = store.current_index("gog:10");
        REQUIRE(sha.has_value());
        REQUIRE(sha->has_value());
        auto bytes = store.read_index(**sha);
        REQUIRE(bytes.has_value());
        auto idx = es::manifest::parse_index(*bytes);
        REQUIRE(idx.has_value());
        return *idx;
    }
};

}  // namespace

TEST_CASE("GogIngest: pelne pobranie gry z posiadanym DLC, bez nieposiadanego", "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    const auto id = f.start();
    f.drain();
    CHECK(f.job(id).state == ServerJobState::completed);
    CHECK(f.col("SELECT current_build_id FROM gog_products WHERE product_id = '10'") == "111");
    CHECK(f.col("SELECT state FROM gog_builds_seen WHERE build_id = '111'") == "ingested");

    const auto idx = f.index();
    CHECK(idx.release_label == "1.0.2");
    CHECK(idx.install_dir == "Gra Testowa");
    CHECK(idx.source_fields.at("build_id").as_string() == "111");
    // 5c-8: nazwy DLC obecnych w pakiecie (30 nieposiadane: brak), bez gry i zależności.
    CHECK(idx.source_fields.at("dlc_names") == json::value(json::object{{"20", "Dodatek"}}));
    REQUIRE(idx.units.size() == 2);  // gra i DLC 20; DLC 30 nieposiadane
    std::map<std::string, es::manifest::EsManifest> by_product;
    for (const auto& u : idx.units) {
        auto bytes = f.store.read_manifest(u.manifest);
        REQUIRE(bytes.has_value());
        auto m = es::manifest::parse_manifest(*bytes);
        REQUIRE(m.has_value());
        by_product[*u.product_id] = *m;
    }
    REQUIRE(by_product.contains("10"));
    REQUIRE(by_product.contains("20"));
    const auto& game = by_product["10"];
    REQUIRE(game.files.size() == 3);
    const auto exe = std::ranges::find(game.files, std::string("bin/game.exe"), &es::manifest::File::path);
    REQUIRE(exe != game.files.end());
    CHECK(exe->sha256 == es::crypto::sha256(f.a.data + f.b.data));  // SHA-256 całego pliku z treści chunków
    CHECK(exe->chunks.size() == 2);
    CHECK(exe->chunks[1].offset == f.a.data.size());
    const auto readme = std::ranges::find(game.files, std::string("readme.txt"), &es::manifest::File::path);
    REQUIRE(readme != game.files.end());
    CHECK(readme->has_flag(es::api::FileFlag::support));

    // Dedupe: chunk `a` (gra i DLC) pobrany raz; DLC 30 nie pobierane wcale.
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.a.md5c)] == 1);
    CHECK(f.cdn_hits[manifest_url(kM3)] == 0);
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.e.md5c)] == 0);
    CHECK(f.col("SELECT COUNT(*) FROM chunks WHERE loc_kind = 'gog_chunk'") ==
          "5");  // a, b, c, d i instalator MSVC2017
    CHECK(f.col("SELECT COUNT(*) FROM chunk_md5c") == "5");

    // R5-05: zapisane meta i manifest bez sekretów; stan pobierania usunięty.
    const auto gog_root = f.dir.path / "store" / "gog";
    std::ifstream man(gog_root / "manifests" / "depot" / "11" / "11" / (kM1 + ".json"));
    const std::string saved((std::istreambuf_iterator<char>(man)), std::istreambuf_iterator<char>());
    CHECK(saved.find("secure_link") == std::string::npos);
    CHECK(saved.find("game.exe") != std::string::npos);
    CHECK_FALSE(std::filesystem::exists(gog_root / "work" / "10"));

    // Serwowanie `gog_chunk`: plik w `<gog_root>/chunks/` po md5c, odczyt sprawdza SHA-256.
    auto found = f.store.find_chunk(exe->chunks[0].sha256);
    REQUIRE(found.has_value());
    REQUIRE(found->has_value());
    CHECK((*found)->location == es::api::ChunkLocation::gog_chunk);
    CHECK((*found)->path == gog_root / "chunks" / galaxy(f.a.md5c));
    auto opened = f.store.open_chunk(**found);
    REQUIRE(opened.has_value());
    CHECK(opened->csize == f.a.z.size());
    auto data = f.store.read_chunk_data(**found);
    REQUIRE(data.has_value());
    CHECK(std::string(data->begin(), data->end()) == f.a.data);

    // Bez magazynu GOG chunk nie jest serwowany.
    f.store.set_gog_root(std::nullopt);
    auto gone = f.store.find_chunk(exe->chunks[0].sha256);
    REQUIRE(gone.has_value());
    CHECK_FALSE(gone->has_value());
}

TEST_CASE("GogIngest: kilka paczek, skroty poprzedniej liczone w tle - kolejnosc plikow zachowana",
          "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    // Ponad dwie paczki plików (`kBatchFiles`); chunk pliku na przemian a, b, c: zła kolejność zapisów do
    // `files.bin` dałaby plikowi skrót innego.
    const std::size_t n = (2 * GogIngest::kBatchFiles) + 52;
    const std::array<const Chunk*, 3> rot{&f.a, &f.b, &f.c};
    for (std::size_t i = 0; i < n; ++i) {
        f.items1.push_back(file("many/f" + std::to_string(i) + ".bin", {rot[i % 3]}));
    }
    f.publish();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    const auto idx = f.index();
    const auto game =
        std::ranges::find(idx.units, std::optional<std::string>("10"), &es::manifest::IndexUnit::product_id);
    REQUIRE(game != idx.units.end());
    auto bytes = f.store.read_manifest(game->manifest);
    REQUIRE(bytes.has_value());
    auto m = es::manifest::parse_manifest(*bytes);
    REQUIRE(m.has_value());
    std::size_t seen = 0;
    for (const auto& file : m->files) {
        if (!file.path.starts_with("many/f")) {
            continue;
        }
        const std::size_t i = std::stoul(file.path.substr(6, file.path.size() - 10));
        CHECK(file.sha256 == es::crypto::sha256(rot[i % 3]->data));
        ++seen;
    }
    CHECK(seen == n);
}

TEST_CASE("GogIngest 5d-14: plik z chunkami w kilku oknach skrotow - skrot calego pliku",
          "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    const std::array<const Chunk*, 3> rot{&f.a, &f.b, &f.c};
    std::vector<const Chunk*> parts;
    std::string whole;
    for (std::size_t i = 0; i < 100; ++i) {  // > 3 okna po 32 chunki
        parts.push_back(rot[i % 3]);
        whole += rot[i % 3]->data;
    }
    f.items1.push_back(file("big/one.bin", parts));
    f.items1.push_back(file("big/two.bin", {&f.b}));
    f.publish();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    const auto idx = f.index();
    const auto game =
        std::ranges::find(idx.units, std::optional<std::string>("10"), &es::manifest::IndexUnit::product_id);
    REQUIRE(game != idx.units.end());
    auto m = es::manifest::parse_manifest(f.store.read_manifest(game->manifest).value());
    REQUIRE(m.has_value());
    const auto one = std::ranges::find(m->files, std::string("big/one.bin"), &es::manifest::File::path);
    REQUIRE(one != m->files.end());
    CHECK(one->sha256 == es::crypto::sha256(whole));
    const auto two = std::ranges::find(m->files, std::string("big/two.bin"), &es::manifest::File::path);
    REQUIRE(two != m->files.end());
    CHECK(two->sha256 == es::crypto::sha256(f.b.data));
}

TEST_CASE("GogIngest 5a-9: po publikacji gra w bibliotece z opisem, druga publikacja jej nie dubluje",
          "[fast][gog][ingest][descriptions]") {
    Fixture f;
    LibraryStore library{f.db};
    GameStore games_store{f.db};
    MediaStore media{f.dir.path / "media", f.db};
    es::srv::app::GameService games{library, games_store, media, {}, [&] { return f.clock; }};
    GogLibrary lib{f.db, f.api, games, [&] { return f.clock; }};
    f.ingest.set_library(&lib);
    f.gog.pages["https://api.gog.com/products/10?expand=description&locale=en-US"] =
        R"({"description":{"full":"<p>Opis gry</p>"}})";
    f.login();
    (void)f.start();
    f.drain();
    const auto game = games_store.game_by_ext_id(es::api::GameSource::gog, "10").value();
    REQUIRE(game.has_value());
    CHECK(library.find_game(*game).value()->title == "Gra");  // tytuł produktu, nie katalog instalacji
    const auto details = games.details(*game).value();
    REQUIRE(details->description.has_value());
    CHECK(details->description->lang == "en");
    CHECK(lib.ensure_game("10", "Gra Testowa").value() == *game);
    CHECK(f.col("SELECT COUNT(*) FROM games") == "1");
}

TEST_CASE("GogIngest 5c-27: logo gry w magazynie od pierwszego kroku pobierania, nie po nim",
          "[fast][gog][ingest][media]") {
    Fixture f;
    LibraryStore library{f.db};
    GameStore games_store{f.db};
    MediaStore media{f.dir.path / "media", f.db};
    es::srv::app::GameService games{library, games_store, media, {}, [&] { return f.clock; }};
    GogLibrary lib{f.db, f.api, games, [&] { return f.clock; }};
    const std::string logo_url = "https://images.gog-statics.com/abc_logo.png";
    lib.set_media(GogMedia{
        &media, [](const std::string&) -> GogResult<std::string> { return std::string("logo"); },
        [](std::span<const std::uint8_t> in) -> es::srv::infra::MediaResult<es::srv::infra::ReencodedImage> {
            es::srv::infra::ReencodedImage img;
            img.source_sha256 = es::crypto::sha256(std::string("logo"));
            img.mime = "image/png";
            img.w = 4;
            img.h = 2;
            img.variants.push_back(
                {es::api::MediaVariant::orig, std::vector<std::uint8_t>(in.begin(), in.end())});
            return img;
        }});
    f.ingest.set_library(&lib);
    f.gog.pages["https://api.gog.com/v2/games/10?locale=en-US"] = boost::json::serialize(boost::json::object{
        {"_links", boost::json::object{{"logo", boost::json::object{{"href", logo_url}}}}}});
    f.login();
    const auto id = f.start();
    REQUIRE(f.executor.run_one(f.clock).value().has_value());  // pierwszy krok
    CHECK(f.job(id).state != ServerJobState::completed);
    REQUIRE(media.gog_logo("10").value().has_value());
    CHECK(f.col("SELECT COUNT(*) FROM games") == "0");  // gra w bibliotece dopiero po pobraniu
    f.drain();
    CHECK(f.job(id).state == ServerJobState::completed);
    const auto game = games_store.game_by_ext_id(es::api::GameSource::gog, "10").value();
    REQUIRE(game.has_value());
    CHECK(media.default_source(*game, es::api::MediaKind::logo).value() == es::api::MediaSource::gog);
}

TEST_CASE("GogIngest: wznowienie po bledzie CDN bez ponownego pobierania gotowych", "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    const std::string url_b = kCdnBase + "/" + galaxy(f.b.md5c);
    f.cdn_down.insert(url_b);
    const auto id = f.start();
    f.drain();
    CHECK(f.job(id).state == ServerJobState::retry_wait);
    CHECK(f.cdn_hits[kMetaUrl] == 1);
    f.cdn_down.clear();
    f.clock += kDay;
    f.drain();
    CHECK(f.job(id).state == ServerJobState::completed);
    CHECK(f.cdn_hits[kMetaUrl] == 1);  // meta i manifesty z punktu kontrolnego
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.c.md5c)] == 1);
}

TEST_CASE("GogIngest: chunk z pliku w magazynie bez CDN, R5-06 ten sam md5c z innym rozmiarem",
          "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    const auto gog_root = f.dir.path / "store" / "gog";
    std::filesystem::create_directories((gog_root / "chunks" / galaxy(f.a.md5c)).parent_path());
    std::ofstream(gog_root / "chunks" / galaxy(f.a.md5c), std::ios::binary) << f.a.z;
    const auto id = f.start();
    f.drain();
    CHECK(f.job(id).state == ServerJobState::completed);
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.a.md5c)] == 0);

    // Nowy build: manifest podaje dla tego samego md5c inny rozmiar (R5-06) → weryfikacja odrzuca.
    Fixture g;
    g.login();
    auto fake = g.a.entry();
    fake["size"] = g.a.data.size() + 1;
    g.items1 =
        json::array{json::object{{"type", "DepotFile"}, {"path", "x.bin"}, {"chunks", json::array{fake}}}};
    g.publish();
    const auto id2 = g.start();
    g.drain();
    CHECK(g.job(id2).state == ServerJobState::failed);
    CHECK(g.col("SELECT last_error FROM gog_products WHERE product_id = '10'").starts_with("chunk "));
    CHECK(g.col("SELECT state FROM gog_builds_seen WHERE build_id = '111'") == "new");
}

TEST_CASE("GogIngest R5-02/R5-03: zle MD5 z CDN, sam http w secure_link, limit dokumentu",
          "[fast][gog][ingest]") {
    {
        Fixture f;
        f.login();
        std::string bad = f.c.z;  // ten sam rozmiar, inne MD5
        bad[bad.size() / 2] = static_cast<char>(bad[bad.size() / 2] ^ 1);
        f.cdn[kCdnBase + "/" + galaxy(f.c.md5c)] = bad;
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::failed);
        CHECK(f.col("SELECT COUNT(*) FROM package_versions") == "0");
    }
    {
        Fixture f;
        f.login();
        f.gog.pages[kSecureUrl] =
            R"({"urls":[{"endpoint_name":"fastly","url_format":"http://gog-cdn-fastly.gog.com{path}","parameters":{"path":"/"}}]})";
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::failed);
        CHECK(f.col("SELECT last_error FROM gog_products WHERE product_id = '10'") ==
              "secure_link bez adresu https");
    }
    // R5-03: dokument ponad limit po dekompresji; czysty JSON ponad limit.
    const std::string big(1001, ' ');
    const std::string z = deflate_text("{" + big + "}");
    CHECK_FALSE(
        decode_document({reinterpret_cast<const std::uint8_t*>(z.data()), z.size()}, 1000));  // NOLINT
    const std::string plain = "{" + big + "}";
    CHECK_FALSE(decode_document({reinterpret_cast<const std::uint8_t*>(plain.data()), plain.size()},
                                1000));  // NOLINT
    // R5-03: chunk o rozmiarze ponad 32 MiB w manifeście odrzucany przed pobraniem.
    json::object huge{
        {"depot",
         json::object{
             {"items", json::array{json::object{
                           {"type", "DepotFile"},
                           {"path", "a.bin"},
                           {"chunks", json::array{json::object{{"md5", kM1},
                                                               {"size", (std::uint64_t{32} << 20U) + 1},
                                                               {"compressedMd5", kM2},
                                                               {"compressedSize", 100}}}}}}}}}};
    CHECK_FALSE(parse_depot_manifest(huge));
}

TEST_CASE("GogCdn: depoty innych wersji Windows pominiete, jezyk z podkresleniem jako BCP 47",
          "[fast][gog]") {
    const auto depot = [](char id, json::array languages, json::array os) {
        json::object d{
            {"productId", "7"}, {"manifest", std::string(32, id)}, {"languages", std::move(languages)}};
        if (!os.empty()) {
            d["os"] = std::move(os);
        }
        return d;
    };
    const auto meta = parse_meta(json::value(json::object{
        {"installDirectory", "Gra"},
        {"depots",
         json::array{depot('a', {"zh_Hans", "zh-Hans", "klingon (old)", "?"}, {}),
                     depot('b', {"*"}, {"winxp"}), depot('c', {"*"}, {"win10"}),
                     depot('d', {"*"}, {"win8", "win81"}), depot('e', {"*"}, {"win10", "win7"})}}}));
    REQUIRE(meta);
    REQUIRE(meta->depots.size() == 3);
    CHECK(meta->depots[0].languages == std::vector<std::string>{"und", "und-klingono", "zh-Hans"});
    CHECK(meta->depots[1].manifest == std::string(32, 'c'));
    CHECK(meta->depots[2].manifest == std::string(32, 'e'));
}

TEST_CASE("GogIngest: sciezki, SFC bez chunkow, build v1, klucz jednostki", "[fast][gog][ingest]") {
    const auto manifest_of = [](json::object item) {
        return json::value(json::object{{"depot", json::object{{"items", json::array{std::move(item)}}}}});
    };
    auto up = parse_depot_manifest(manifest_of({{"type", "DepotFile"}, {"path", "..\\evil.dll"}}));
    REQUIRE_FALSE(up);
    CHECK(up.error() == es::api::ErrorCode::validation_failed);
    CHECK_FALSE(parse_depot_manifest(manifest_of({{"type", "DepotFile"}, {"path", "C:\\x.dll"}})));
    CHECK_FALSE(parse_depot_manifest(manifest_of(
        {{"type", "DepotFile"}, {"path", "a.txt"}, {"sfcRef", json::object{{"offset", 0}, {"size", 5}}}})));
    auto meta =
        parse_meta(json::value(json::object{{"installDirectory", "../x"}, {"depots", json::array{}}}));
    CHECK_FALSE(meta);
    // 5c-13: meta z wieloma DLC ze sklepu (Dying Light: 1107 wpisów) przyjęte; ponad limit odrzucone.
    const auto many = [](std::size_t n) {
        json::array depots;
        for (std::size_t i = 0; i < n; ++i) {
            depots.push_back(json::object{{"productId", std::to_string(10 + (i % 32))}, {"manifest", kM1}});
        }
        return json::value(json::object{{"installDirectory", "Dying Light"}, {"depots", std::move(depots)}});
    };
    CHECK(parse_meta(many(1107)).value().depots.size() == 1107);
    CHECK_FALSE(parse_meta(many(es::srv::gog::kMaxMetaDepots + 1)));

    MetaDepot d1{"10", {"en-US"}, {"64"}, false, kM1};
    MetaDepot d2{"10", {"de-DE"}, {"64"}, false, kM2};
    CHECK(unit_key(d1) != unit_key(d2));
    CHECK(unit_key(d1).starts_with("10:"));
    CHECK(strip_secrets(json::value(json::object{{"a", json::object{{"Access_Token", "t"}, {"b", 1}}}})) ==
          json::value(json::object{{"a", json::object{{"b", 1}}}}));

    Fixture f;
    f.login();
    f.gog.pages[builds_url(kPid)] =
        R"({"items":[{"build_id":"111","generation":1,"link":")" + kMetaUrl + R"("}]})";
    const auto id = f.start();
    f.drain();
    CHECK(f.job(id).state == ServerJobState::failed);
    CHECK(f.col("SELECT last_error FROM gog_products WHERE product_id = '10'") ==
          "repository.json buildu v1");  // adres meta v2 zamiast `repository.json`
    CHECK(f.col("SELECT state FROM gog_builds_seen WHERE build_id = '111'") == "new");
}

// 5b-1a: w archiwum GOG części kontenera SFC mają do ~100 MiB; ścieżka `/plik` w katalogu gry.
TEST_CASE("GogIngest: chunk SFC ponad 32 MiB, wiodacy ukosnik w sciezce", "[fast][gog][ingest]") {
    const json::object big{
        {"md5", kM1}, {"size", std::uint64_t{40} << 20U}, {"compressedMd5", kM2}, {"compressedSize", 100}};
    const auto depot = [](json::object d) { return json::value(json::object{{"depot", std::move(d)}}); };
    auto sfc = parse_depot_manifest(depot(
        {{"items", json::array{}}, {"smallFilesContainer", json::object{{"chunks", json::array{big}}}}}));
    REQUIRE(sfc);
    CHECK(sfc->sfc.size() == 1);
    CHECK_FALSE(parse_depot_manifest(
        depot({{"items", json::array{json::object{
                             {"type", "DepotFile"}, {"path", "a.bin"}, {"chunks", json::array{big}}}}}})));
    auto lead = parse_depot_manifest(
        depot({{"items", json::array{json::object{{"type", "DepotFile"}, {"path", "/a.bin"}}}}}));
    REQUIRE(lead);
    CHECK(lead->files.at(0).path == "a.bin");
    CHECK_FALSE(parse_depot_manifest(
        depot({{"items", json::array{json::object{{"type", "DepotFile"}, {"path", "a//b.bin"}}}}})));

    const Chunk part{std::string(std::size_t{40} << 20U, 'x')};
    auto checked = ContentStore::verify_gog_chunk(
        {reinterpret_cast<const std::uint8_t*>(part.z.data()), part.z.size()},  // NOLINT(*-reinterpret-cast)
        es::crypto::md5(part.z), part.data.size(), std::nullopt);
    REQUIRE(checked.has_value());
    CHECK(checked->size == part.data.size());
}

TEST_CASE("GogIngest: bez magazynu GOG zadanie konczy sie bledem, GC usuwa nieuzywane gog_chunk",
          "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);

    // Chunk GOG spoza wersji: wiersze i plik znikają; chunki wersji `current` zostają.
    const Chunk orphan{"porzucony chunk"};
    auto md5c = es::crypto::md5(orphan.z);
    auto checked = ContentStore::verify_gog_chunk(
        {reinterpret_cast<const std::uint8_t*>(orphan.z.data()), orphan.z.size()}, md5c,  // NOLINT
        orphan.data.size(), std::nullopt);
    REQUIRE(checked.has_value());
    REQUIRE(f.store
                .write_gog_chunk(md5c, {reinterpret_cast<const std::uint8_t*>(orphan.z.data()),
                                        orphan.z.size()})  // NOLINT
                .has_value());
    REQUIRE(f.store.record_gog_chunk(*checked, 0).has_value());
    const auto orphan_file = f.dir.path / "store" / "gog" / "chunks" / galaxy(orphan.md5c);
    REQUIRE(std::filesystem::exists(orphan_file));
    auto run = f.store.gc_freeze(f.clock);
    REQUIRE(run.has_value());
    std::optional<GcRun> cur = *run;
    while (cur) {
        auto next = f.store.gc_delete(*cur, 100);
        REQUIRE(next.has_value());
        cur = *next;
    }
    REQUIRE(f.store.gc_finish(run->run_id, f.clock).has_value());
    CHECK_FALSE(std::filesystem::exists(orphan_file));
    CHECK(f.col("SELECT COUNT(*) FROM chunks WHERE loc_kind = 'gog_chunk'") == "5");
    CHECK(f.col("SELECT COUNT(*) FROM chunk_md5c") == "5");
    CHECK(std::filesystem::exists(f.dir.path / "store" / "gog" / "chunks" / galaxy(f.a.md5c)));

    Fixture g;
    g.store.set_gog_root(g.dir.path / "brak");
    g.login();
    const auto id2 = g.start();
    g.drain();
    CHECK(g.job(id2).state == ServerJobState::failed);
    CHECK(g.job(id2).error.value_or("") == "brak magazynu GOG");
}

namespace {

// Depot 1 z kontenerem SFC: dwa małe pliki (z mikrochunkami) i plik pusty w kontenerze.
struct SfcGame {
    Chunk s1{"maly plik pierwszy"};
    Chunk s2{"drugi maly plik, troche dluzszy"};
    std::string box_data = s1.data + s2.data;
    Chunk box{box_data};
    static json::object small(const std::string& path, const Chunk* micro, std::uint64_t offset,
                              std::uint64_t size) {
        json::object o{{"type", "DepotFile"},
                       {"path", path},
                       {"sfcRef", json::object{{"offset", offset}, {"size", size}}}};
        o["chunks"] = micro == nullptr ? json::array{} : json::array{micro->entry()};
        return o;
    }
    void install(Fixture& f) {
        f.items1.push_back(small("data/s1.txt", &s1, 0, s1.data.size()));
        f.items1.push_back(small("data/s2.txt", &s2, s1.data.size(), s2.data.size()));
        f.items1.push_back(small("data/empty.txt", nullptr, 0, 0));
        f.sfc1 = json::array{box.entry()};
        f.extra = {&s1, &s2, &box};
        f.publish();
    }
};

}  // namespace

TEST_CASE("GogIngest SFC: pobierany tylko kontener, maly plik jako wycinek comp none",
          "[fast][gog][ingest][sfc]") {
    Fixture f;
    SfcGame g;
    g.install(f);
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    CHECK(f.job(id).progress_phase == "finish");  // bez folderu extras faza extras pominięta (5b-5)
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(g.box.md5c)] == 1);
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(g.s1.md5c)] == 0);  // mikrochunki nie są pobierane
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(g.s2.md5c)] == 0);
    CHECK(f.col("SELECT COUNT(*) FROM chunks WHERE loc_kind = 'sfc_slice'") == "2");
    CHECK(f.col("SELECT COUNT(*) FROM sfc_containers") == "1");

    const auto idx = f.index();
    const auto game =
        std::ranges::find(idx.units, std::optional<std::string>("10"), &es::manifest::IndexUnit::product_id);
    REQUIRE(game != idx.units.end());
    auto m = es::manifest::parse_manifest(f.store.read_manifest(game->manifest).value());
    REQUIRE(m.has_value());
    const auto s2 = std::ranges::find(m->files, std::string("data/s2.txt"), &es::manifest::File::path);
    REQUIRE(s2 != m->files.end());
    CHECK(s2->sha256 == es::crypto::sha256(g.s2.data));
    REQUIRE(s2->chunks.size() == 1);
    CHECK(s2->chunks[0].comp == es::api::ChunkCompression::none);
    CHECK(s2->chunks[0].csize == g.s2.data.size());
    const auto empty = std::ranges::find(m->files, std::string("data/empty.txt"), &es::manifest::File::path);
    REQUIRE(empty != m->files.end());
    CHECK(empty->chunks.empty());

    // Serwowanie: wycinek z kontenera rozpakowanego w pamięci, SHA-256 sprawdzony.
    auto found = f.store.find_chunk(s2->chunks[0].sha256);
    REQUIRE(found.has_value());
    REQUIRE(found->has_value());
    CHECK((*found)->location == es::api::ChunkLocation::sfc_slice);
    CHECK((*found)->offset == g.s1.data.size());
    auto opened = f.store.open_chunk(**found);
    REQUIRE(opened.has_value());
    CHECK(opened->csize == g.s2.data.size());
    std::string sent(g.s2.data.size(), '\0');
    REQUIRE(opened->in->read(sent.data(), static_cast<std::streamsize>(sent.size())));
    CHECK(sent == g.s2.data);

    // Uszkodzony plik chunka kontenera: wycinek nie jest wysyłany (SHA-256 nie przejdzie).
    ContentStore fresh{f.dir.path / "store", f.db};  // bez pamięci podręcznej
    fresh.set_gog_root(f.dir.path / "store" / "gog");
    std::string broken = g.box.z;
    broken[broken.size() / 2] = static_cast<char>(broken[broken.size() / 2] ^ 1);
    std::ofstream(f.dir.path / "store" / "gog" / "chunks" / galaxy(g.box.md5c),
                  std::ios::binary | std::ios::trunc)
        << broken;
    auto again = fresh.find_chunk(s2->chunks[0].sha256);
    REQUIRE(again.has_value());
    REQUIRE(again->has_value());
    CHECK_FALSE(fresh.open_chunk(**again).has_value());
}

TEST_CASE("GogIngest SFC: kontener malych plikow czytany z dysku raz na wiele paczek",
          "[fast][gog][ingest][sfc]") {
    Fixture f;
    SfcGame g;
    for (std::size_t i = 0; i < (2 * GogIngest::kBatchFiles) + 10; ++i) {
        f.items1.push_back(SfcGame::small("many/s" + std::to_string(i) + ".txt", &g.s1, 0, g.s1.data.size()));
    }
    g.install(f);
    f.login();
    const auto id = f.start();
    for (int n = 0; f.col("SELECT COUNT(*) FROM sfc_containers") == "0"; ++n) {
        REQUIRE(n < 1000);
        REQUIRE(f.executor.run_one(f.clock).has_value());
    }
    // Pierwsza paczka gotowa; bez pliku kontenera następne mogą powstać tylko z pamięci.
    REQUIRE(f.job(id).state != ServerJobState::completed);
    REQUIRE(std::filesystem::remove(f.dir.path / "store" / "gog" / "chunks" / galaxy(g.box.md5c)));
    f.drain();
    CHECK(f.job(id).state == ServerJobState::completed);
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(g.box.md5c)] == 1);
}

TEST_CASE("GogIngest SFC 5c-22: tresc wycinka zapisana juz jako zlib - manifest opisuje zlib",
          "[fast][gog][ingest][sfc]") {
    Fixture f;
    SfcGame g;
    const Chunk before{g.s2.data};  // ta sama treść wcześniej jako chunk GOG (np. z innej gry)
    const std::span<const std::uint8_t> raw{reinterpret_cast<const std::uint8_t*>(before.z.data()),  // NOLINT
                                            before.z.size()};
    REQUIRE(f.store
                .put_chunk({es::crypto::sha256(g.s2.data), 0, g.s2.data.size(), before.z.size(),
                            es::api::ChunkCompression::zlib},
                           raw)
                .has_value());
    g.install(f);
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    const auto idx = f.index();
    const auto game =
        std::ranges::find(idx.units, std::optional<std::string>("10"), &es::manifest::IndexUnit::product_id);
    REQUIRE(game != idx.units.end());
    auto m = es::manifest::parse_manifest(f.store.read_manifest(game->manifest).value());
    REQUIRE(m.has_value());
    const auto s2 = std::ranges::find(m->files, std::string("data/s2.txt"), &es::manifest::File::path);
    REQUIRE(s2 != m->files.end());
    REQUIRE(s2->chunks.size() == 1);
    CHECK(s2->chunks[0].comp == es::api::ChunkCompression::zlib);  // tak, jak serwer go wyśle
    CHECK(s2->chunks[0].csize == before.z.size());
    auto found = f.store.find_chunk(s2->chunks[0].sha256);
    REQUIRE(found.has_value());
    REQUIRE(found->has_value());
    CHECK((*found)->csize == s2->chunks[0].csize);
}

TEST_CASE("GogIngest SFC: wycinek niezgodny z mikrochunkiem - plik pobierany osobno",
          "[fast][gog][ingest][sfc]") {
    Fixture f;
    SfcGame g;
    // Kontener z innym bajtem w s1: wycinek nie pasuje do MD5 mikrochunka s1, s2 pasuje.
    std::string other = g.box_data;
    other[0] = 'X';
    g.box = Chunk{other};
    g.install(f);
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(g.s1.md5c)] == 1);  // zapas: mikrochunk s1
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(g.s2.md5c)] == 0);
    const auto idx = f.index();
    const auto game =
        std::ranges::find(idx.units, std::optional<std::string>("10"), &es::manifest::IndexUnit::product_id);
    REQUIRE(game != idx.units.end());
    auto m = es::manifest::parse_manifest(f.store.read_manifest(game->manifest).value());
    REQUIRE(m.has_value());
    const auto s1 = std::ranges::find(m->files, std::string("data/s1.txt"), &es::manifest::File::path);
    REQUIRE(s1 != m->files.end());
    CHECK(s1->sha256 == es::crypto::sha256(g.s1.data));
    REQUIRE(s1->chunks.size() == 1);
    CHECK(s1->chunks[0].comp == es::api::ChunkCompression::zlib);

    // Bez MD5 nie da się wykryć niezgodności: plik z samym `sfcRef` przechodzi, więc ten przypadek sprawdza
    // `slice_matches` wprost.
    CdnFile bare;
    bare.sfc = SfcRef{5, 100};
    CHECK_FALSE(slice_matches(bare, std::vector<std::uint8_t>(50)));
    bare.sfc = SfcRef{0, 50};
    CHECK(slice_matches(bare, std::vector<std::uint8_t>(50)));
}

TEST_CASE("GogIngest SFC R5-03: kontener ponad limit, za duzo malych plikow, sfcRef poza kontenerem",
          "[fast][gog][ingest][sfc]") {
    const auto chunk = [](std::uint64_t size) {
        return json::object{{"compressedMd5", kM1}, {"compressedSize", 100}, {"size", size}};
    };
    const auto depot = [](json::array items, json::array sfc) {
        return json::value(json::object{
            {"depot", json::object{{"items", std::move(items)},
                                   {"smallFilesContainer", json::object{{"chunks", std::move(sfc)}}}}}});
    };
    // Kontener: 9 chunków po 30 MiB = 270 MiB > 256 MiB.
    json::array big;
    for (int i = 0; i < 9; ++i) {
        big.push_back(chunk(std::uint64_t{30} << 20U));
    }
    CHECK_FALSE(parse_depot_manifest(depot({}, big)));
    // sfcRef poza kontenerem i plik z sfcRef bez kontenera.
    const json::object out_of_box{
        {"type", "DepotFile"}, {"path", "a"}, {"sfcRef", json::object{{"offset", 90}, {"size", 20}}}};
    CHECK_FALSE(parse_depot_manifest(depot({out_of_box}, {chunk(100)})));
    CHECK_FALSE(parse_depot_manifest(
        json::value(json::object{{"depot", json::object{{"items", json::array{out_of_box}}}}})));
    // Ponad kMaxSfcFiles małych plików w jednym kontenerze.
    json::array many;
    many.reserve(kMaxSfcFiles + 1);
    for (std::size_t i = 0; i <= kMaxSfcFiles; ++i) {
        many.push_back(json::object{{"type", "DepotFile"},
                                    {"path", "f" + std::to_string(i)},
                                    {"sfcRef", json::object{{"offset", 0}, {"size", 1}}}});
    }
    CHECK_FALSE(parse_depot_manifest(depot(std::move(many), {chunk(100)})));
}

TEST_CASE("SfcCache: najdawniej uzywany wypada po przekroczeniu limitu", "[fast][gog][sfc]") {
    SfcCache cache{100};
    const auto bytes = [](std::size_t n) { return std::make_shared<const std::vector<std::uint8_t>>(n); };
    const auto id = [](char c) { return es::crypto::sha256(std::string(1, c)); };
    cache.put(id('a'), bytes(40));
    cache.put(id('b'), bytes(40));
    CHECK(cache.get(id('a')) != nullptr);  // a teraz najnowszy
    cache.put(id('c'), bytes(40));         // 120 > 100: wypada b
    CHECK(cache.get(id('b')) == nullptr);
    CHECK(cache.get(id('a')) != nullptr);
    CHECK(cache.get(id('c')) != nullptr);
    CHECK(cache.bytes() == 80);
    cache.put(id('d'), bytes(101));  // większy niż limit: nie trafia do pamięci
    CHECK(cache.get(id('d')) == nullptr);
}

TEST_CASE("GogIngest SFC: GC trzyma chunki kontenera zywego wycinka, usuwa martwy kontener",
          "[fast][gog][ingest][sfc]") {
    Fixture f;
    SfcGame g;
    g.install(f);
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);

    // Martwy kontener z jednym wycinkiem poza wszystkimi wersjami.
    const Chunk dead{"martwy kontener z jednym plikiem"};
    const auto md5c = es::crypto::md5(dead.z);
    const std::span<const std::uint8_t> raw{reinterpret_cast<const std::uint8_t*>(dead.z.data()),
                                            dead.z.size()};  // NOLINT
    auto checked = ContentStore::verify_gog_chunk(raw, md5c, dead.data.size(), std::nullopt);
    REQUIRE(checked.has_value());
    REQUIRE(f.store.write_gog_chunk(md5c, raw).has_value());
    REQUIRE(f.store.record_gog_chunk(*checked, 0).has_value());
    const auto dead_id = es::crypto::sha256(dead.data);
    const SfcSlice slice{es::crypto::sha256(dead.data.substr(0, 6)), 0, 6};
    REQUIRE(f.store.record_sfc(dead_id, dead.data.size(), std::vector{checked->sha256}, std::vector{slice})
                .has_value());

    auto run = f.store.gc_freeze(f.clock);
    REQUIRE(run.has_value());
    std::optional<GcRun> cur = *run;
    while (cur) {
        auto next = f.store.gc_delete(*cur, 100);
        REQUIRE(next.has_value());
        cur = *next;
    }
    REQUIRE(f.store.gc_finish(run->run_id, f.clock).has_value());
    CHECK(f.col("SELECT COUNT(*) FROM chunks WHERE loc_kind = 'sfc_slice'") == "2");
    CHECK(f.col("SELECT COUNT(*) FROM sfc_containers") == "1");
    const auto gog_root = f.dir.path / "store" / "gog";
    CHECK(std::filesystem::exists(gog_root / "chunks" / galaxy(g.box.md5c)));  // żywy przez wycinki
    CHECK_FALSE(std::filesystem::exists(gog_root / "chunks" / galaxy(dead.md5c)));
}

namespace {

const std::string kV1Link = std::string(kV1Prefix) + "10/windows/777/repository.json";
const std::string kV1Base = std::string(kV1Prefix) + "10/windows/777";
const std::string kV1Blob =
    "https://gog-cdn-fastly.gog.com/content-system/v1/depots/sig=abc/windows/777/10/main.bin";

// Gra v1: dwa małe pliki obok siebie (jedno zapytanie), plik większy niż kV1Span (kilka zapytań), plik pusty,
// plik support z prefiksem produktu, katalog; depot redist i depot Mac pominięte.
struct V1Game {
    std::string s1 = "pierwszy plik gry v1";
    std::string s2 = "drugi plik, support";
    std::string big;
    std::string bin;
    std::uint64_t o2 = 0;
    std::uint64_t ob = 0;
    json::array files;

    V1Game() {
        big.resize(static_cast<std::size_t>(kV1Span + (std::uint64_t{3} << 20U) + 123));
        for (std::size_t i = 0; i < big.size(); ++i) {
            big[i] = static_cast<char>('a' + ((i * 7) + (i >> 12U)) % 26);
        }
        bin = s1 + std::string(100, '#');
        o2 = bin.size();
        bin += s2 + std::string(300 * 1024, '#');
        ob = bin.size();
        bin += big;
        files = json::array{
            entry("/data/s1.txt", s1, 0),
            json::object{{"path", "/10/support/s2.txt"},
                         {"support", true},
                         {"size", s2.size()},
                         {"offset", o2},
                         {"hash", md5_hex(s2)},
                         {"url", "10/main.bin"}},
            json::object{{"path", "/empty.txt"}, {"size", 0}},
            json::object{{"path", "/saves"}, {"directory", true}},
            entry("/big.dat", big, ob),
        };
    }
    static json::object entry(const std::string& path, const std::string& data, std::uint64_t offset) {
        return {{"path", path},
                {"size", data.size()},
                {"offset", offset},
                {"hash", md5_hex(data)},
                {"url", "10/main.bin"}};
    }
    void install(Fixture& f, bool missing_depot = false) const {
        const json::object repo{
            {"product",
             json::object{
                 {"timestamp", 777},
                 {"installDirectory", "Gra V1"},
                 {"gameIDs",
                  json::array{json::object{{"gameID", "10"}, {"name", json::object{{"en", "Gra V1"}}}}}},
                 {"depots", json::array{json::object{{"languages", json::array{"English", "Polish"}},
                                                     {"gameIDs", json::array{"10"}},
                                                     {"systems", json::array{"Windows"}},
                                                     {"manifest", "d1.json"}},
                                        json::object{{"redist", "DOSBox074"}, {"targetDir", "dosbox"}},
                                        json::object{{"languages", json::array{"Neutral"}},
                                                     {"gameIDs", json::array{"10"}},
                                                     {"systems", json::array{"Mac"}},
                                                     {"manifest", "mac.json"}}}}}}};
        json::object doc = repo;
        if (missing_depot) {
            doc["product"].as_object()["depots"].as_array().push_back(
                json::object{{"languages", json::array{"English"}},
                             {"gameIDs", json::array{"10"}},
                             {"systems", json::array{"Windows"}},
                             {"manifest", "brak.json"}});
        }
        f.cdn[kV1Link] = deflate_text(json::serialize(doc));
        f.cdn[kV1Base + "/d1.json"] =
            deflate_text(json::serialize(json::object{{"depot", json::object{{"files", files}}}}));
        f.blobs[kV1Blob] = bin;
        f.gog.pages[builds_url(kPid)] =
            R"({"items":[{"build_id":"111","generation":1,"version_name":"1.0","link":")" + kV1Link +
            R"("}]})";
        f.gog.pages
            ["https://content-system.gog.com/products/10/secure_link?_version=2&type=depot&path=/windows/"
             "777/"] =
            R"({"urls":[{"endpoint_name":"fastly","url_format":"{base_url}/sig=abc{path}","parameters":)"
            R"({"base_url":"https://gog-cdn-fastly.gog.com/content-system/v1/depots","path":"/windows/777/"}}]})";
    }
};

}  // namespace

TEST_CASE("GogIngest v1: main.bin przez Range na chunki 1 MiB, EsManifest jak v2",
          "[fast][gog][ingest][v1]") {
    Fixture f;
    const V1Game g;
    g.install(f);
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    CHECK(f.col("SELECT state FROM gog_builds_seen WHERE build_id = '111'") == "ingested");
    // próba wariantu `main.bin` (404), próba `10/main.bin`, małe pliki razem, duży plik w dwóch zapytaniach
    CHECK(f.cdn_hits[kV1Blob] == 4);

    const auto idx = f.index();
    CHECK(idx.release_label == "1.0");
    CHECK(idx.install_dir == "Gra V1");
    REQUIRE(idx.units.size() == 2);  // gra i redist v1 DOSBox074 (pliki już pod `targetDir` dosbox)
    CHECK(idx.units[1].key == "dep:DOSBox074");
    auto dm = es::manifest::parse_manifest(f.store.read_manifest(idx.units[1].manifest).value());
    REQUIRE(dm.has_value());
    CHECK(dm->files.at(0).path == "DOSBOX/dosbox.exe");
    auto m = es::manifest::parse_manifest(f.store.read_manifest(idx.units[0].manifest).value());
    REQUIRE(m.has_value());
    REQUIRE(m->files.size() == 4);  // bez katalogu
    const auto find = [&](const std::string& path) {
        const auto it = std::ranges::find(m->files, path, &es::manifest::File::path);
        REQUIRE(it != m->files.end());
        return *it;
    };
    const auto big = find("big.dat");
    CHECK(big.sha256 == es::crypto::sha256(g.big));
    CHECK(big.size == g.big.size());
    REQUIRE(big.chunks.size() == 20);  // 16 + 3 MiB i reszta
    for (const auto& c : big.chunks) {
        CHECK(c.size <= kV1Chunk);
        CHECK(c.comp == es::api::ChunkCompression::zlib);
    }
    CHECK(find("data/s1.txt").sha256 == es::crypto::sha256(g.s1));
    const auto s2 = find("support/s2.txt");  // prefiks produktu zdjęty
    CHECK(s2.sha256 == es::crypto::sha256(g.s2));
    CHECK(std::ranges::find(s2.flags, es::api::FileFlag::support) != s2.flags.end());
    CHECK(find("empty.txt").chunks.empty());

    // Chunk 1 MiB serwowany jak chunk GOG v2.
    auto found = f.store.find_chunk(big.chunks[0].sha256);
    REQUIRE(found.has_value());
    REQUIRE(found->has_value());
    CHECK((*found)->location == es::api::ChunkLocation::gog_chunk);
    auto data = f.store.read_chunk_data(**found);
    REQUIRE(data.has_value());
    CHECK(std::string(data->begin(), data->end()) == g.big.substr(0, kV1Chunk));
}

TEST_CASE("GogSync v1: sprawdzenie pobranej gry nie wraca do pelnego rozmiaru do pobrania",
          "[fast][gog][ingest][v1]") {
    Fixture f;
    const V1Game g;
    g.install(f);
    f.login();
    GogSync sync{f.db, f.auth, f.api, f.jobs, [&f] { return f.clock; }};
    sync.set_cdn_transport([&f](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
        const auto it = f.cdn.find(r.url);
        return it == f.cdn.end() ? reply(404, "{}") : reply(200, it->second);
    });
    f.executor.on(ServerJobKind::gog_check, [&sync](es::srv::app::JobContext& c) { return sync.check(c); });
    const auto plan = [&f, &g] {
        const auto job = f.jobs.enqueue(ServerJobKind::gog_check, kPid, 0, f.clock, f.clock);
        REQUIRE(job.has_value());
        f.drain();
        const auto total = std::to_string(g.s1.size() + g.s2.size() + g.big.size());
        const auto out = f.col(
            "SELECT plan_download_bytes || '/' || plan_reused_bytes FROM gog_products "
            "WHERE product_id = '10'");
        return out == total + "/0" ? "calosc" : out == "0/" + total ? "nic" : out;
    };
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    CHECK(plan() == "nic");
    // Naprawa: build znów czeka na pobranie.
    REQUIRE(es::srv::infra::GogStore(f.db).reingest("10").value());
    CHECK(plan() == "calosc");
}

TEST_CASE("GogSync 8-23: baza jest wolna, gdy plan pobierania czeka na siec", "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    std::mutex mu;
    std::atomic<int> asked{0};
    std::atomic<int> blocked{0};
    bool closing = false;
    GogSync sync{f.db, f.auth, f.api, f.jobs, [&f] { return f.clock; }};
    sync.set_stopping([&closing] { return closing; });
    sync.set_cdn_transport([&](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
        return es::srv::app::DbLock::unlocked([&]() -> es::net::NetResult<es::net::Response> {
            ++asked;
            const bool is_free = std::async(std::launch::async, [&mu] {
                                     const std::unique_lock probe(mu, std::try_to_lock);
                                     return probe.owns_lock();
                                 }).get();
            blocked += is_free ? 0 : 1;
            const auto it = f.cdn.find(r.url);
            return it == f.cdn.end() ? reply(404, "{}") : reply(200, it->second);
        });
    });
    const auto check = [&] {
        const es::srv::app::DbLock lock(mu);
        return sync.check_game("10", f.clock, std::nullopt).outcome;
    };
    CHECK(check() == es::srv::app::JobOutcome::done);
    CHECK(asked > 1);  // opis buildu i manifesty depotów
    CHECK(blocked == 0);
    closing = true;  // zamykanie serwera: gra zostaje do sprawdzenia
    CHECK(check() == es::srv::app::JobOutcome::retry);
}

TEST_CASE("GogSync v2: pobrana gra z nieposiadanym DLC nie ma nic do pobrania", "[fast][gog][ingest]") {
    Fixture f;  // DLC 30 w buildzie, nieposiadane
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    GogSync sync{f.db, f.auth, f.api, f.jobs, [&f] { return f.clock; }};
    sync.set_cdn_transport([&f](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
        const auto it = f.cdn.find(r.url);
        return it == f.cdn.end() ? reply(404, "{}") : reply(200, it->second);
    });
    f.executor.on(ServerJobKind::gog_check, [&sync](es::srv::app::JobContext& c) { return sync.check(c); });
    const auto plan = [&f] {
        REQUIRE(f.jobs.enqueue(ServerJobKind::gog_check, kPid, 0, f.clock, f.clock).has_value());
        f.drain();
        return f.col(
            "SELECT plan_download_bytes || '/' || (plan_total_bytes > 0) FROM gog_products WHERE product_id "
            "= "
            "'10'");
    };
    CHECK(plan() == "0/1");
    // Kupione DLC: dopiero teraz jest co pobrać.
    f.exec("UPDATE gog_products SET owned = 1 WHERE product_id = '30'");
    CHECK(plan() == std::to_string(f.e.z.size()) + "/1");
}

TEST_CASE("GogIngest v1: zly MD5 pliku, CDN bez 206, wznowienie z zapisanej paczki",
          "[fast][gog][ingest][v1]") {
    SECTION("MD5 pliku z main.bin niezgodny z manifestem: blad zadania") {
        Fixture f;
        V1Game g;
        g.files[0].as_object()["hash"] = md5_hex("inna tresc");
        g.install(f);
        f.login();
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::failed);
        CHECK(f.col("SELECT last_error FROM gog_products WHERE product_id = '10'").starts_with("MD5 pliku"));
    }
    SECTION("CDN oddaje 200 zamiast 206: nic nie jest przyjete, zadanie czeka na ponowienie") {
        Fixture f;
        const V1Game g;
        g.install(f);
        f.blob_no_range = true;
        f.login();
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::retry_wait);
        CHECK(f.col("SELECT COUNT(*) FROM chunks") == "0");
    }
    SECTION("paczka zapisana na dysku: dalsze kroki nie pytaja CDN o te zakresy") {
        Fixture f;
        const V1Game g;
        g.install(f);
        f.login();
        const auto id = f.start();
        const auto done = f.dir.path / "store" / "gog" / "work" / "10" / "v1" / "done-0.json";
        for (int n = 0; !std::filesystem::exists(done); ++n) {
            REQUIRE(n < 10);
            auto r = f.executor.run_one(f.clock);
            REQUIRE(r.has_value());
            REQUIRE(*r);
        }
        f.cdn_hits.clear();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::completed);
        CHECK(f.cdn_hits[kV1Blob] == 0);
    }
}

TEST_CASE("GogIngest v1 R5-03: nakladajace sie zakresy, falszywe rozmiary, jezyki, laczenie zapytan",
          "[fast][gog][ingest][v1]") {
    const auto manifest = [](json::array files) {
        return json::value(json::object{{"depot", json::object{{"files", std::move(files)}}}});
    };
    const auto file = [](std::uint64_t offset, std::uint64_t size) {
        return json::object{{"path", "f" + std::to_string(offset)}, {"size", size}, {"offset", offset}};
    };
    CHECK(parse_v1_manifest(manifest({file(0, 10), file(10, 10), file(0, 10)}),
                            "10"));  // ten sam zakres dozwolony
    CHECK_FALSE(parse_v1_manifest(manifest({file(0, 10), file(5, 10)}), "10"));
    CHECK_FALSE(parse_v1_manifest(manifest({file(0, es::manifest::kMaxFileSize + 1)}), "10"));
    CHECK_FALSE(parse_v1_manifest(manifest({file(UINT64_MAX - 5, 10)}), "10"));
    CHECK_FALSE(
        parse_v1_manifest(manifest({json::object{{"path", "a"}, {"size", 5}}}), "10"));  // bez offsetu
    CHECK_FALSE(parse_v1_manifest(
        manifest({json::object{{"path", "a"}, {"size", 0}, {"hash", md5_hex("x")}}}), "10"));
    CHECK_FALSE(parse_v1_manifest(
        manifest({json::object{{"path", "a"}, {"size", 1}, {"offset", 0}, {"url", "../main.bin"}}}), "10"));
    auto up = parse_v1_manifest(manifest({json::object{{"path", "/../x.dll"}, {"size", 0}}}), "10");
    REQUIRE_FALSE(up);
    CHECK(up.error() == es::api::ErrorCode::validation_failed);

    CHECK(v1_language("Polish") == "pl");
    CHECK(v1_language("Brazilian Portuguese") == "pt-BR");
    CHECK(v1_language("Neutral") == "*");
    CHECK(v1_language("Klingon") == "klingon");
    CHECK(v1_manifest_id("10", "777", "d1.json") == md5_hex("gog-cs-v1:10:777:d1.json"));

    const auto units = v1_units({{"10", 0, 10},
                                 {"10", 20, 10},
                                 {"10", 20, 10},
                                 {"10", 30 + kV1Gap + 1, 5},
                                 {"20", 0, 3},
                                 {"10", 1'000'000, kV1Span + 1},
                                 {"10", 0, 0}});
    REQUIRE(units.size() == 4);
    CHECK(units[0].files.size() == 2);                    // 0 i 20: przerwa ≤ kV1Gap
    CHECK(units[1].files.size() == 1);                    // przerwa > kV1Gap
    CHECK(units[2].files.front().second == kV1Span + 1);  // duży plik sam
    CHECK(units[3].gid == "20");

    const json::value repo{
        {"product",
         json::object{{"timestamp", "777"},
                      {"installDirectory", "X"},
                      {"depots",
                       json::array{json::object{{"gameIDs", json::array{"20", "10"}}, {"manifest", "d.json"}},
                                   json::object{{"gameIDs", json::array{"30"}}, {"manifest", "e.json"}}}}}}};
    auto r = parse_v1_repository(repo, kV1Link, "10");
    REQUIRE(r.has_value());
    auto meta = parse_meta(json::value(r->meta));
    REQUIRE(meta.has_value());
    REQUIRE(meta->depots.size() == 2);
    CHECK(meta->depots[0].product_id == "10");  // pid w gameIDs
    CHECK(meta->depots[1].product_id == "30");
    CHECK(r->manifests.at(meta->depots[0].manifest) == "d.json");
    CHECK(parse_v1_repository(repo, std::string(kV1PrefixFastly) + "10/windows/777/repository.json", "10"));
    const std::string spaced = "\n{\"product\":1}";  // `repository.json` v1 z CDN zaczyna się od nowej linii
    CHECK(decode_document({reinterpret_cast<const std::uint8_t*>(spaced.data()), spaced.size()},  // NOLINT
                          kMaxMetaBytes));
    CHECK_FALSE(parse_v1_repository(repo, "https://example.com/repository.json", "10"));
    CHECK_FALSE(parse_v1_repository(repo, std::string(kV1Prefix) + "10/../repository.json", "10"));
    json::value bad_name = repo;
    bad_name.at("product").at("depots").as_array()[0].as_object()["manifest"] = "../d.json";
    CHECK_FALSE(parse_v1_repository(bad_name, kV1Link, "10"));
}

TEST_CASE(
    "GogIngest redist: instalator jako gogr w requires, pliki w jednostce dependency, internal pominiete",
    "[fast][gog][ingest][redist]") {
    Fixture f;
    f.meta["dependencies"] = json::array{"MSVC2017", "DOSBox074", "ISI"};
    f.publish();
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    CHECK(f.cdn_hits[dep_manifest_url(kD3)] == 0);  // ISI (narzędzie Galaxy): ani manifest, ani chunki
    CHECK(f.cdn_hits[kDepBase + "/" + galaxy(f.msvc.md5c)] == 1);

    const auto idx = f.index();
    REQUIRE(idx.requires_ == std::vector<std::string>{"gogr:MSVC2017"});
    const auto dos =
        std::ranges::find(idx.units, std::string("dep:DOSBox074"), &es::manifest::IndexUnit::key);
    REQUIRE(dos != idx.units.end());
    CHECK(dos->kind == es::api::UnitKind::dependency);
    CHECK_FALSE(dos->product_id.has_value());
    auto dm = es::manifest::parse_manifest(f.store.read_manifest(dos->manifest).value());
    REQUIRE(dm.has_value());
    REQUIRE(dm->files.size() == 1);
    CHECK(dm->files[0].path == "DOSBOX/dosbox.exe");

    auto sha = f.store.current_index("gogr:MSVC2017");
    REQUIRE(sha.has_value());
    REQUIRE(sha->has_value());
    auto redist = es::manifest::parse_index(f.store.read_index(**sha).value());
    REQUIRE(redist.has_value());
    CHECK(redist->package_kind == es::api::PackageKind::gog_redist);
    REQUIRE(redist->units.size() == 1);
    CHECK(redist->units[0].kind == es::api::UnitKind::dependency);
    auto rm = es::manifest::parse_manifest(f.store.read_manifest(redist->units[0].manifest).value());
    REQUIRE(rm.has_value());
    CHECK(rm->files[0].path == "__redist/MSVC2017/vcredist_x86.exe");
    CHECK(rm->files[0].sha256 == es::crypto::sha256(f.msvc.data));

    // Drugi build gry z tą samą zależnością: `gogr:MSVC2017` bez nowej wersji.
    f.exec("UPDATE gog_builds_seen SET state = 'ingested'");
    f.exec(
        "INSERT INTO gog_builds_seen(product_id, os, build_id, generation, state) "
        "VALUES('10', 'windows', '112', 2, 'new')");
    f.gog.pages[builds_url(kPid)] =
        R"({"items":[{"build_id":"112","generation":2,"version_name":"1.0.3","link":")" + kMetaUrl +
        R"("}]})";
    f.items1.push_back(file("nowy.txt", {&f.c}));
    f.publish();
    const auto id2 = f.start();
    f.drain();
    REQUIRE(f.job(id2).state == ServerJobState::completed);
    CHECK(f.index().release_label == "1.0.3");
    CHECK(f.col("SELECT COUNT(*) FROM package_versions WHERE package_id = 'gogr:MSVC2017'") == "1");
}

TEST_CASE("GogIngest redist: zaleznosc nieznana w repozytorium, sciezka .. w manifescie zaleznosci",
          "[fast][gog][ingest][redist]") {
    SECTION("nieznana zaleznosc: blad zadania") {
        Fixture f;
        f.meta["dependencies"] = json::array{"NieMaTakiej"};
        f.publish();
        f.login();
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::failed);
        CHECK(f.col("SELECT last_error FROM gog_products WHERE product_id = '10'") ==
              "zależność NieMaTakiej nieznana w repozytorium GOG");
    }
    SECTION("sciezka .. w manifescie zaleznosci") {
        Fixture f;
        f.dep_items2 = json::array{json::object{{"type", "DepotFile"}, {"path", "..\\evil.dll"}}};
        f.meta["dependencies"] = json::array{"DOSBox074"};
        f.publish();
        f.login();
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::failed);
        CHECK(f.col("SELECT last_error FROM gog_products WHERE product_id = '10'") ==
              "manifest zależności DOSBox074");
    }
    SECTION("v1: zaleznosc plikowa przeniesiona pod targetDir, repozytorium bez redist v1 odrzuca zle id") {
        const json::value repo{
            {"product", json::object{{"timestamp", "777"},
                                     {"installDirectory", "X"},
                                     {"depots", json::array{json::object{{"redist", "DOSBox074"},
                                                                         {"targetDir", "\\dosbox\\"}},
                                                            json::object{{"redist", "dotNet4"}}}}}}};
        auto r = parse_v1_repository(repo, kV1Link, "10");
        REQUIRE(r.has_value());
        CHECK(r->redist.at("DOSBox074") == "dosbox");
        CHECK(r->redist.at("dotNet4").empty());
        auto meta = parse_meta(json::value(r->meta));
        REQUIRE(meta.has_value());
        CHECK(meta->dependencies == std::vector<std::string>{"DOSBox074", "dotNet4"});
        json::value bad = repo;
        bad.at("product").at("depots").as_array()[0].as_object()["redist"] = "../x";
        CHECK_FALSE(parse_v1_repository(bad, kV1Link, "10"));

        std::vector<CdnFile> files(2);
        files[0].path = "DOSBOX/a.exe";
        files[1].path = "dosbox/b.conf";
        move_under(files, "dosbox");  // już pod katalogiem: bez zmian
        CHECK(files[0].path == "DOSBOX/a.exe");
        files[1].path = "b.conf";
        move_under(files, "dosbox");
        CHECK(files[0].path == "dosbox/DOSBOX/a.exe");
        CHECK(files[1].path == "dosbox/b.conf");
    }
}

// Ręcznie: meta, manifesty i kilka chunków jednej gry z prawdziwego GOG do katalogu tymczasowego (nic nie
// trafia do magazynu serwera). Uruchomienie: tools\gog-live-test.ps1 -Filter "[.live][ingest]".
namespace {

const std::string kExtrasPage = "https://api.gog.com/products/10?expand=downloads";

std::string x_link(const std::string& id) {
    return "https://api.gog.com/products/10/downlink/product_extra/" + id;
}

std::string x_cdn(const std::string& name) {
    return "https://gog-cdn-fastly.gog.com/secure/extras/" + name + "?t=podpis";
}

// Extras gry 10: instrukcja (3 chunki), soundtrack, pakiet z instalatorem (.exe) i patch (wykluczony z
// nazwy).
void extras_fixture(Fixture& f, std::string& manual) {
    manual.clear();
    for (int i = 0; manual.size() < (std::size_t{5} << 19U); ++i) {  // 2,5 MiB
        manual += "strona " + std::to_string(i) + " instrukcji\n";
    }
    const auto ex = [](const std::string& id, const std::string& name, const std::string& type) {
        // Rozmiar z API mały: reguła „≥ 25% gry” (5c-12) nie dotyczy (gra testowa ma kilka bajtów… KiB).
        json::object file{{"id", "en1" + id}, {"size", 1}, {"downlink", x_link(id)}};
        return json::object{
            {"id", std::stoll(id)}, {"name", name}, {"type", type}, {"files", json::array{file}}};
    };
    f.gog.pages[kExtrasPage] = json::serialize(json::object{
        {"downloads",
         json::object{{"bonus_content",
                       json::array{ex("1", "Manual", "manuals"), ex("2", "Soundtrack", "audio"),
                                   ex("3", "Goodies pack", "goodies"), ex("4", "Patch 1.1", "goodies"),
                                   ex("5", "Gra Legacy 1.63", "game add-ons"),
                                   ex("6", "Pusty pakiet DLC", "game add-ons")}}}}});  // bez strony: GOG 404
    f.gog.pages[x_link("1")] = R"({"downlink":")" + x_cdn("manual%20EN.pdf") + R"(","checksum":""})";
    f.gog.pages[x_link("2")] = R"({"downlink":")" + x_cdn("ost.zip") + R"("})";
    f.gog.pages[x_link("3")] = R"({"downlink":")" + x_cdn("setup_goodies.exe") + R"("})";
    f.gog.pages[x_link("4")] = R"({"downlink":")" + x_cdn("patch.zip") + R"("})";
    f.blobs[x_cdn("manual%20EN.pdf")] = manual;
    f.blobs[x_cdn("ost.zip")] = "muzyka";
    f.blobs[x_cdn("setup_goodies.exe")] = "MZ";
    f.blobs[x_cdn("patch.zip")] = "latka";
    // 5b-5: folder extras wybrany przez administratora, slug gry z GOG.
    std::filesystem::create_directories(f.dir.path / "extras");
    const std::u8string folder = (f.dir.path / "extras").u8string();
    REQUIRE(es::srv::infra::GogStore{f.db}
                .set_extras_folder(std::string(folder.begin(), folder.end()), 0)
                .has_value());
    f.exec("UPDATE gog_products SET slug = 'gra_testowa' WHERE product_id = '10'");
}

std::filesystem::path extras_dir(const Fixture& f) {
    return f.dir.path / "extras" / "gra_testowa";
}

}  // namespace

TEST_CASE("GogIngest extras: dodatki jako root_file w gogx, instalatory i patche pominiete, zmiana pliku 404",
          "[fast][gog][ingest][extras]") {
    Fixture f;
    std::string manual;
    extras_fixture(f, manual);
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    // 5c-12: instalator (.exe) i łatka pobierane jak reszta; nic nie jest pomijane z automatu.
    CHECK(f.gog.count(x_link("4")) == 1);
    CHECK(f.col("SELECT class || '/' || decision FROM gog_extras WHERE extra_id = '3'") == "goodies/include");
    CHECK(f.col("SELECT class || '/' || decision FROM gog_extras WHERE extra_id = '4'") == "patch/include");
    // Stara wersja gry: czeka na decyzję administratora, bez pobierania.
    CHECK(f.col("SELECT decision FROM gog_extras WHERE extra_id = '5'") == "pending");
    CHECK(f.gog.count(x_link("5")) == 0);
    CHECK(f.col("SELECT class FROM gog_extras WHERE extra_id = '1'") == "manual");
    // 5c-14: GOG nie wydaje pliku → pozycja oznaczona, reszta opublikowana; bez ponawiania przy kolejnym
    // przebiegu.
    CHECK(f.col("SELECT unavailable FROM gog_extras WHERE extra_id = '6'") == "1");
    CHECK(f.gog.count(x_link("6")) == 1);

    auto sha = f.store.current_index("gogx:10");
    REQUIRE(sha.has_value());
    REQUIRE(sha->has_value());
    auto idx = es::manifest::parse_index(f.store.read_index(**sha).value());
    REQUIRE(idx.has_value());
    CHECK(idx->package_kind == es::api::PackageKind::gog_extras);
    CHECK(idx->install_dir == f.index().install_dir);
    REQUIRE(idx->units.size() == 1);
    CHECK(idx->units[0].kind == es::api::UnitKind::extras);
    auto m = es::manifest::parse_manifest(f.store.read_manifest(idx->units[0].manifest).value());
    REQUIRE(m.has_value());
    REQUIRE(m->files.size() == 4);  // 5c-12: instrukcja, soundtrack, instalator i łatka
    const auto& man = m->files[0].path == "extras/manual EN.pdf" ? m->files[0] : m->files[1];
    CHECK(man.path == "extras/manual EN.pdf");
    CHECK(man.sha256 == es::crypto::sha256(manual));
    REQUIRE(man.chunks.size() == 3);
    CHECK(std::filesystem::exists(extras_dir(f) / "manual EN.pdf"));
    CHECK_FALSE(std::filesystem::exists(f.dir.path / "store" / "gog" / "extras"));

    // Serwowanie chunka `root_file`: zakres pliku, SHA-256 sprawdzony.
    auto stored = f.store.find_chunk(man.chunks[1].sha256);
    REQUIRE(stored.has_value());
    REQUIRE(stored->has_value());
    CHECK((*stored)->location == es::api::ChunkLocation::root_file);
    auto file = f.store.open_chunk(**stored);
    REQUIRE(file.has_value());
    std::string got(std::istreambuf_iterator<char>(*file->in), {});
    CHECK(got == manual.substr(std::size_t{1} << 20U, std::size_t{1} << 20U));

    // Ta sama lista: bez pobierania i bez nowej wersji `gogx:10`.
    const int hits = f.cdn_hits[x_cdn("manual%20EN.pdf")];
    const auto id2 = f.start();
    f.drain();
    REQUIRE(f.job(id2).state == ServerJobState::completed);
    CHECK(f.cdn_hits[x_cdn("manual%20EN.pdf")] == hits);
    CHECK(f.col("SELECT COUNT(*) FROM package_versions WHERE package_id = 'gogx:10'") == "1");
    CHECK(f.gog.count(x_link("6")) == 1);

    // Plik zmieniony poza serwerem: zakres nie przechodzi, po oznaczeniu chunk nie jest serwowany.
    {
        std::ofstream out(extras_dir(f) / "manual EN.pdf", std::ios::binary | std::ios::in | std::ios::out);
        out.seekp(static_cast<std::streamoff>((std::size_t{1} << 20U) + 5));
        out << "ZMIANA";
    }
    auto again = f.store.open_chunk(**stored);
    REQUIRE_FALSE(again.has_value());
    CHECK(again.error().code == es::srv::infra::ContentErrc::invalid);
    REQUIRE(f.store.mark_root_file_changed((*stored)->file_object).has_value());
    CHECK_FALSE(f.store.find_chunk(man.chunks[1].sha256).value().has_value());
}

TEST_CASE("8-103: przerwanie na koncu pobierania nie psuje dobrej gry ani dodatkow",
          "[fast][gog][ingest][extras]") {
    Fixture f;
    std::string manual;
    extras_fixture(f, manual);
    f.login();
    const auto id = f.start();
    SECTION("wstrzymane, gdy gra jest juz opublikowana") {
        REQUIRE(f.db.execute("CREATE TRIGGER przerwa AFTER UPDATE OF current_build_id ON gog_products BEGIN "
                             "UPDATE jobs SET state = 'paused' WHERE kind = 'gog_ingest'; END")
                    .has_value());
        f.drain();
        REQUIRE(f.job(id).state == ServerJobState::paused);
        REQUIRE(f.db.execute("DROP TRIGGER przerwa").has_value());
        REQUIRE(f.jobs.resume(id, f.clock).value());
    }
    SECTION("lista dodatkow zniknela przed zapisaniem konca") {
        while (!f.jobs.checkpoint(id, "xpos").value()) {
            REQUIRE(f.executor.run_one(f.clock).value().has_value());
        }
        std::filesystem::remove_all(f.dir.path / "store" / "gog" / "work" / "10");
    }
    f.drain();
    CHECK(f.job(id).state == ServerJobState::completed);
    CHECK_FALSE(f.job(id).error.has_value());
    CHECK(f.store.current_index("gogx:10").value().has_value());
}

TEST_CASE("GogIngest extras 5c-11: extras posiadanych DLC gry, nieposiadane pominiete",
          "[fast][gog][ingest][extras]") {
    Fixture f;
    std::string manual;
    extras_fixture(f, manual);
    // DLC 20 (posiadane, soundtrack) i 30 (nieposiadane) w `expanded_dlcs` gry; ta sama nazwa pliku co w
    // grze.
    f.gog.pages["https://api.gog.com/products/10?expand=expanded_dlcs"] = json::serialize(
        json::object{{"game_type", "game"},
                     {"expanded_dlcs", json::array{json::object{{"id", 20}}, json::object{{"id", 30}}}}});
    const auto dlc_page = [](const std::string& pid, const std::string& id) {
        const std::string link = "https://api.gog.com/products/" + pid + "/downlink/product_extra/" + id;
        json::object file{{"id", "en1" + id}, {"size", 6}, {"downlink", link}};
        return std::pair{
            link,
            json::serialize(json::object{
                {"downloads",
                 json::object{{"bonus_content", json::array{json::object{{"id", std::stoll(id)},
                                                                         {"name", "Soundtrack (MP3)"},
                                                                         {"type", "audio"},
                                                                         {"files", json::array{file}}}}}}}})};
    };
    const auto [l20, p20] = dlc_page("20", "21");
    const auto [l30, p30] = dlc_page("30", "31");
    f.gog.pages["https://api.gog.com/products/20?expand=downloads"] = p20;
    f.gog.pages["https://api.gog.com/products/30?expand=downloads"] = p30;
    f.gog.pages[l20] = R"({"downlink":")" + x_cdn("ost.zip") + R"("})";  // nazwa jak soundtrack gry
    f.login();
    const auto id = f.start();
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    CHECK(f.col("SELECT class FROM gog_extras WHERE extra_id = '21'") == "soundtrack");
    CHECK(f.col("SELECT COUNT(*) FROM gog_extras WHERE extra_id = '31'") == "0");
    CHECK(f.gog.count("https://api.gog.com/products/30?expand=downloads") == 0);
    auto sha = f.store.current_index("gogx:10");
    REQUIRE(sha.has_value());
    REQUIRE(sha->has_value());
    auto idx = es::manifest::parse_index(f.store.read_index(**sha).value());
    REQUIRE(idx.has_value());
    auto m = es::manifest::parse_manifest(f.store.read_manifest(idx->units[0].manifest).value());
    REQUIRE(m.has_value());
    CHECK(m->files.size() ==
          5);  // 4 pliki gry (5c-12: z instalatorem i łatką) + soundtrack DLC pod inną nazwą
    CHECK(std::filesystem::exists(extras_dir(f) / "ost.zip"));
    CHECK(std::ranges::count_if(std::filesystem::directory_iterator(extras_dir(f)), [](const auto& e) {
              return e.path().filename().string().ends_with("_ost.zip");
          }) == 1);
}

TEST_CASE("GogIngest extras: wznowienie czesciowego pliku i nazwa .. z CDN", "[fast][gog][ingest][extras]") {
    SECTION("czesc pliku na dysku: pobierana tylko reszta") {
        Fixture f;
        std::string manual;
        extras_fixture(f, manual);
        const auto dir = extras_dir(f);
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "manual EN.pdf.part", std::ios::binary) << manual.substr(0, 1000);
        std::ofstream(dir / "manual EN.pdf.part.tag", std::ios::binary) << manual.size() << ' ';
        std::string& page = f.gog.pages[kExtrasPage];
        page.replace(page.find(R"("size":1)"), 8, R"("size":7)");
        f.login();
        const auto id = f.start();
        f.drain();
        REQUIRE(f.job(id).state == ServerJobState::completed);
        // 5d-26: postęp to suma rozmiarów z API (7 za instrukcję), nie liczba plików.
        CHECK(f.job(id).progress_phase == "extras");
        CHECK(f.job(id).progress_total >= 7);
        CHECK(f.job(id).progress_done == f.job(id).progress_total);
        CHECK(f.cdn_hits[x_cdn("manual%20EN.pdf")] == 1);
        std::ifstream in(dir / "manual EN.pdf", std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == manual);
    }
    SECTION("8-112: czesc innej wersji pliku - pobrany od nowa, nie sklejony") {
        Fixture f;
        std::string manual;
        extras_fixture(f, manual);
        const auto dir = extras_dir(f);
        std::filesystem::create_directories(dir);
        std::ofstream(dir / "manual EN.pdf.part", std::ios::binary) << std::string(1000, '?');
        std::ofstream(dir / "manual EN.pdf.part.tag", std::ios::binary) << manual.size() - 1 << ' ';
        f.login();
        const auto id = f.start();
        f.drain();
        f.clock += kDay;
        f.drain();
        REQUIRE(f.job(id).state == ServerJobState::completed);
        std::ifstream in(dir / "manual EN.pdf", std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == manual);
        CHECK_FALSE(std::filesystem::exists(dir / "manual EN.pdf.part.tag"));
    }
    SECTION("nazwa pliku z .. w adresie CDN: blad zadania") {
        Fixture f;
        std::string manual;
        extras_fixture(f, manual);
        f.gog.pages[x_link("1")] = R"({"downlink":")" + x_cdn("%2E%2E%2Fevil.pdf") + R"("})";
        f.login();
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::failed);
        CHECK(f.col("SELECT last_error FROM gog_products WHERE product_id = '10'") == "nazwa pliku extras 1");
    }
}

TEST_CASE("GogIngest [.live]: meta, manifesty i chunki gry z prawdziwego GOG", "[.live][gog][ingest]") {
    const char* url = std::getenv("ES_GOG_REDIRECT_URL");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(url != nullptr);
    Dir dir{"es_gog_ingest_live_"};
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    es::net::PublicHttpsOptions api_opt;
    api_opt.allowed_hosts = {"auth.gog.com", "embed.gog.com", "api.gog.com", "content-system.gog.com"};
    api_opt.min_interval = std::chrono::milliseconds{1000};
    es::net::PublicHttpsClient http(std::move(api_opt));
    es::net::PublicHttpsOptions cdn_opt;
    cdn_opt.allowed_hosts = {"cdn.gog.com", "gog-cdn-fastly.gog.com", "gog-cdn.gcdn.co"};
    cdn_opt.max_response_bytes = std::size_t{64} << 20U;
    es::net::PublicHttpsClient cdn_http(std::move(cdn_opt));
    GogTransport transport = [&](const es::net::PublicRequest& r) { return http.send(r); };
    const auto now = [] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    };
    GogAuth auth{db, secrets, transport, now};
    GogApi api{auth, transport};
    const auto s = auth.start();
    REQUIRE(s.has_value());
    REQUIRE(auth.finish({s->login_id, std::string(url), std::nullopt}, kActor).has_value());

    auto owned = api.owned();
    REQUIRE(owned.has_value());
    // Pierwsza posiadana gra z buildem v2.
    for (const std::string& pid : *owned) {
        auto builds = api.builds(pid);
        if (!builds) {
            continue;
        }
        const auto* b = GogApi::pick(*builds);
        if (b == nullptr || b->generation != 2) {
            continue;
        }
        std::cout << "gra " << pid << ", build v2, etykieta '" << b->version_name << "'\n";
        auto meta_res = cdn_http.send({boost::beast::http::verb::get, b->link, {}, {}, {}});
        REQUIRE(meta_res.has_value());
        REQUIRE(meta_res->result_int() == 200);
        auto meta_doc = decode_document({reinterpret_cast<const std::uint8_t*>(meta_res->body().data()),
                                         meta_res->body().size()},  // NOLINT
                                        kMaxMetaBytes);
        REQUIRE(meta_doc.has_value());
        auto meta = parse_meta(strip_secrets(*meta_doc));
        REQUIRE(meta.has_value());
        std::cout << "depoty: " << meta->depots.size() << ", zaleznosci: " << meta->dependencies.size()
                  << '\n';
        REQUIRE_FALSE(meta->depots.empty());
        const MetaDepot& depot = meta->depots.front();
        auto man_res = cdn_http.send({boost::beast::http::verb::get,
                                      std::string(kManifestBase) + *galaxy_path(depot.manifest),
                                      {},
                                      {},
                                      {}});
        REQUIRE(man_res.has_value());
        REQUIRE(man_res->result_int() == 200);
        auto man_doc = decode_document({reinterpret_cast<const std::uint8_t*>(man_res->body().data()),
                                        man_res->body().size()},  // NOLINT
                                       kMaxDepotManifestBytes);
        REQUIRE(man_doc.has_value());
        auto content = parse_depot_manifest(strip_secrets(*man_doc));
        if (!content) {
            std::cout << "manifest depotu: blad " << static_cast<int>(content.error()) << '\n';
        }
        REQUIRE(content.has_value());
        const std::vector<CdnFile>* files = &content->files;
        std::cout << "pliki w pierwszym depocie: " << files->size() << '\n';
        auto links = api.secure_link(pid);
        REQUIRE(links.has_value());
        REQUIRE_FALSE(links->empty());
        for (const std::string& l : *links) {
            const auto host_end = l.find('/', 8);
            std::cout << "host CDN: " << l.substr(8, host_end - 8) << '\n';  // bez ścieżki z podpisem
        }
        int got = 0;
        for (const CdnFile& cf : *files) {
            for (const CdnChunk& c : cf.chunks) {
                if (got == 3) {
                    break;
                }
                const std::string hex = es::crypto::to_hex(c.md5c);
                auto res = cdn_http.send(
                    {boost::beast::http::verb::get, links->front() + "/" + *galaxy_path(hex), {}, {}, {}});
                REQUIRE(res.has_value());
                if (res->result_int() != 200) {
                    std::cout << "chunk: status " << res->result_int() << '\n';
                }
                REQUIRE(res->result_int() == 200);
                auto ok = ContentStore::verify_gog_chunk(
                    {reinterpret_cast<const std::uint8_t*>(res->body().data()), res->body().size()},
                    c.md5c,  // NOLINT
                    c.size, c.md5);
                REQUIRE(ok.has_value());
                ++got;
            }
        }
        std::cout << "chunki sprawdzone: " << got << '\n';
        CHECK(got > 0);

        // 5a-5: pierwszy depot gry z kontenerem SFC; kontener pobrany, wycinki porównane z mikrochunkami.
        const auto fetch = [&](const CdnChunk& c) {
            const std::string hex = es::crypto::to_hex(c.md5c);
            auto res = cdn_http.send(
                {boost::beast::http::verb::get, links->front() + "/" + *galaxy_path(hex), {}, {}, {}});
            REQUIRE(res.has_value());
            REQUIRE(res->result_int() == 200);
            const std::span<const std::uint8_t> raw{reinterpret_cast<const std::uint8_t*>(res->body().data()),
                                                    res->body().size()};  // NOLINT(*-reinterpret-cast)
            REQUIRE(ContentStore::verify_gog_chunk(raw, c.md5c, c.size, c.md5).has_value());
            auto data = es::manifest::inflate_chunk(raw, c.size);
            REQUIRE(data.has_value());
            return *data;
        };
        for (const MetaDepot& d : meta->depots) {
            auto res = cdn_http.send({boost::beast::http::verb::get,
                                      std::string(kManifestBase) + *galaxy_path(d.manifest),
                                      {},
                                      {},
                                      {}});
            REQUIRE(res.has_value());
            REQUIRE(res->result_int() == 200);
            auto doc = decode_document(
                {reinterpret_cast<const std::uint8_t*>(res->body().data()), res->body().size()},  // NOLINT
                kMaxDepotManifestBytes);
            REQUIRE(doc.has_value());
            auto dc = parse_depot_manifest(strip_secrets(*doc));
            REQUIRE(dc.has_value());
            if (dc->sfc.empty()) {
                continue;
            }
            std::vector<std::uint8_t> box;
            for (const CdnChunk& c : dc->sfc) {
                const auto part = fetch(c);
                box.insert(box.end(), part.begin(), part.end());
            }
            std::size_t small = 0;
            std::size_t ok = 0;
            std::size_t with_md5 = 0;
            for (const CdnFile& f : dc->files) {
                if (f.sfc) {
                    ++small;
                    ok += slice_matches(f, box) ? 1 : 0;
                    with_md5 +=
                        std::ranges::any_of(f.chunks, [](const CdnChunk& c) { return c.md5.has_value(); })
                            ? 1
                            : 0;
                }
            }
            std::cout << "SFC: kontener " << box.size() << " B w " << dc->sfc.size()
                      << " chunkach, male pliki " << small << ", zgodne wycinki " << ok
                      << ", z MD5 mikrochunka " << with_md5 << '\n';
            CHECK(ok == small);
            return;
        }
        std::cout << "SFC: zaden depot tej gry nie ma kontenera\n";
        return;
    }
    FAIL("brak posiadanej gry z buildem v2");
}

// Ręcznie: pierwsza posiadana gra, której wybrany build to v1 (albo `ES_GOG_V1_PID`): repository.json,
// manifest depotu, wariant adresu `main.bin`, kilka plików z MD5 zapytaniami Range. Uruchamianie:
// tools/gog-live-test.ps1 -Filter "[.live][gog][v1]".
TEST_CASE("GogIngest [.live]: build v1 z prawdziwego GOG, pliki z main.bin przez Range", "[.live][gog][v1]") {
    const char* url = std::getenv("ES_GOG_REDIRECT_URL");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(url != nullptr);
    const char* only = std::getenv("ES_GOG_V1_PID");  // NOLINT(concurrency-mt-unsafe)
    Dir dir{"es_gog_v1_live_"};
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    es::net::PublicHttpsOptions api_opt;
    api_opt.allowed_hosts = {"auth.gog.com", "embed.gog.com", "api.gog.com", "content-system.gog.com"};
    api_opt.min_interval = std::chrono::milliseconds{1000};
    es::net::PublicHttpsClient http(std::move(api_opt));
    es::net::PublicHttpsOptions cdn_opt;
    cdn_opt.allowed_hosts = {"cdn.gog.com", "gog-cdn-fastly.gog.com", "gog-cdn.gcdn.co"};
    cdn_opt.max_response_bytes = std::size_t{64} << 20U;
    es::net::PublicHttpsClient cdn_http(std::move(cdn_opt));
    GogTransport transport = [&](const es::net::PublicRequest& r) { return http.send(r); };
    const auto now = [] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    };
    GogAuth auth{db, secrets, transport, now};
    GogApi api{auth, transport};
    const auto s = auth.start();
    REQUIRE(s.has_value());
    REQUIRE(auth.finish({s->login_id, std::string(url), std::nullopt}, kActor).has_value());
    const auto get_doc = [&](const std::string& u, std::size_t limit) {
        auto res = cdn_http.send({boost::beast::http::verb::get, u, {}, {}, {}});
        REQUIRE(res.has_value());
        if (res->result_int() != 200) {
            std::cout << "status " << res->result_int() << " dla dokumentu v1\n";
        }
        REQUIRE(res->result_int() == 200);
        auto doc = decode_document(
            {reinterpret_cast<const std::uint8_t*>(res->body().data()), res->body().size()},  // NOLINT
            limit);
        REQUIRE(doc.has_value());
        return strip_secrets(*doc);
    };

    std::vector<std::string> pids;
    if (only != nullptr) {
        pids.emplace_back(only);
    } else {
        auto owned = api.owned();
        REQUIRE(owned.has_value());
        pids = *owned;
    }
    std::size_t checked = 0;
    for (const std::string& pid : pids) {
        if (++checked % 50 == 0) {
            std::cout << "sprawdzono " << checked << " z " << pids.size() << " produktow\n";
        }
        auto builds = api.builds(pid);
        if (!builds) {
            continue;
        }
        const auto* b = GogApi::pick(*builds);
        if (b == nullptr || b->generation != 1) {
            continue;
        }
        std::cout << "gra " << pid << ", build v1, etykieta '" << b->version_name << "'\n";
        const bool link_ok = (b->link.starts_with(kV1Prefix) || b->link.starts_with(kV1PrefixFastly)) &&
                             b->link.ends_with("/repository.json");
        // Adres bez zapytania (tam mógłby być podpis): host i ścieżka.
        std::cout << "repository.json: " << b->link.substr(0, b->link.find('?'))
                  << (b->link.find('?') == std::string::npos ? "" : " (+ zapytanie)") << '\n';
        REQUIRE(link_ok);
        auto repo = parse_v1_repository(get_doc(b->link, kMaxMetaBytes), b->link, pid);
        REQUIRE(repo.has_value());
        auto meta = parse_meta(json::value(repo->meta));
        REQUIRE(meta.has_value());
        std::cout << "depoty Windows bez redist: " << meta->depots.size() << ", katalog '"
                  << meta->install_dir << "'\n";
        REQUIRE_FALSE(meta->depots.empty());
        const MetaDepot& depot = meta->depots.front();
        std::cout << "jezyki pierwszego depotu:";
        for (const std::string& l : depot.languages) {
            std::cout << ' ' << l;
        }
        std::cout << '\n';
        auto files = parse_v1_manifest(
            get_doc(repo->base + "/" + repo->manifests.at(depot.manifest), kMaxDepotManifestBytes),
            depot.product_id);
        REQUIRE(files.has_value());
        std::cout << "pliki w pierwszym depocie: " << files->size() << '\n';

        // Wariant adresu `main.bin`: próba 1 bajtu.
        std::string blob;
        const auto& first = *std::ranges::find_if(*files, [](const V1File& f) { return f.size > 0; });
        for (const std::string& tail : {std::string("main.bin"), first.gid + "/main.bin"}) {
            auto links = api.secure_link_v1(first.gid, repo->timestamp, tail);
            REQUIRE(links.has_value());
            for (const std::string& l : *links) {
                es::net::PublicRequest req{
                    boost::beast::http::verb::get, l, {{"Range", "bytes=0-0"}}, {}, {}};
                auto res = cdn_http.send(req);
                const std::string host = l.substr(8, l.find('/', 8) - 8);
                std::cout << "wariant '" << (tail == "main.bin" ? "main.bin" : "<gid>/main.bin") << "' host "
                          << host << ": "
                          << (res ? std::to_string(res->result_int()) : std::string("blad sieci/allowlisty"))
                          << '\n';
                if (blob.empty() && res && res->result_int() == 206) {
                    blob = l;
                }
            }
        }
        REQUIRE_FALSE(blob.empty());
        int verified = 0;
        for (const V1File& f : *files) {
            if (f.size == 0 || f.size > kV1Span || !f.md5 || f.gid != first.gid || verified == 3) {
                continue;
            }
            const std::string want = std::to_string(f.offset) + "-" + std::to_string(f.offset + f.size - 1);
            es::net::PublicRequest req{
                boost::beast::http::verb::get, blob, {{"Range", "bytes=" + want}}, {}, {}};
            auto res = cdn_http.send(req);
            REQUIRE(res.has_value());
            REQUIRE(res->result_int() == 206);
            CHECK(std::string_view((*res)[boost::beast::http::field::content_range])
                      .starts_with("bytes " + want + "/"));
            CHECK(es::crypto::md5(res->body()) == *f.md5);
            ++verified;
        }
        std::cout << "pliki z main.bin sprawdzone MD5: " << verified << '\n';
        CHECK(verified > 0);
        return;
    }
    FAIL("brak posiadanej gry z buildem v1");
}

// Ręcznie: repozytorium zależności GOG, manifest i chunk jednej zależności-instalatora (bez logowania do
// CDN).
TEST_CASE("GogIngest [.live]: repozytorium zaleznosci GOG, manifest i chunk", "[.live][gog][redist]") {
    const char* url = std::getenv("ES_GOG_REDIRECT_URL");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(url != nullptr);
    Dir dir{"es_gog_redist_live_"};
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    es::net::PublicHttpsOptions api_opt;
    api_opt.allowed_hosts = {"auth.gog.com", "embed.gog.com", "api.gog.com", "content-system.gog.com"};
    api_opt.min_interval = std::chrono::milliseconds{1000};
    es::net::PublicHttpsClient http(std::move(api_opt));
    es::net::PublicHttpsOptions cdn_opt;
    cdn_opt.allowed_hosts = {"cdn.gog.com", "gog-cdn-fastly.gog.com", "gog-cdn.gcdn.co"};
    cdn_opt.max_response_bytes = std::size_t{64} << 20U;
    es::net::PublicHttpsClient cdn_http(std::move(cdn_opt));
    GogTransport transport = [&](const es::net::PublicRequest& r) { return http.send(r); };
    const auto now = [] {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::system_clock::now().time_since_epoch())
            .count();
    };
    GogAuth auth{db, secrets, transport, now};
    GogApi api{auth, transport};
    const auto s = auth.start();
    REQUIRE(s.has_value());
    REQUIRE(auth.finish({s->login_id, std::string(url), std::nullopt}, kActor).has_value());

    auto repo_url = api.dependency_repository();
    REQUIRE(repo_url.has_value());
    std::cout << "repozytorium: host " << repo_url->substr(8, repo_url->find('/', 8) - 8) << '\n';
    auto res = cdn_http.send({boost::beast::http::verb::get, *repo_url, {}, {}, {}});
    REQUIRE(res.has_value());
    REQUIRE(res->result_int() == 200);
    auto doc =
        decode_document({reinterpret_cast<const std::uint8_t*>(res->body().data()), res->body().size()},
                        kMaxMetaBytes);  // NOLINT
    REQUIRE(doc.has_value());
    auto deps = parse_dependency_repository(strip_secrets(*doc));
    REQUIRE(deps.has_value());
    const auto installers = std::ranges::count_if(*deps, [](const Dependency& d) { return d.installer; });
    const auto files = std::ranges::count_if(*deps, [](const Dependency& d) { return !d.installer; });
    std::cout << "zaleznosci: " << deps->size() << " (instalatory " << installers << ", pliki " << files
              << ")\n";
    for (std::string_view tool : kGalaxyTools) {
        std::cout << "  narzedzie Galaxy (pomijane) " << tool << ": "
                  << (std::ranges::contains(*deps, tool, &Dependency::id) ? "jest" : "brak") << '\n';
    }
    const auto msvc = std::ranges::find(*deps, std::string("MSVC2017_x64"), &Dependency::id);
    REQUIRE(msvc != deps->end());
    CHECK(msvc->installer);
    auto mres = cdn_http.send({boost::beast::http::verb::get,
                               std::string(kDependencyMetaBase) + *galaxy_path(msvc->manifest),
                               {},
                               {},
                               {}});
    REQUIRE(mres.has_value());
    REQUIRE(mres->result_int() == 200);
    auto mdoc =
        decode_document({reinterpret_cast<const std::uint8_t*>(mres->body().data()), mres->body().size()},
                        kMaxDepotManifestBytes);  // NOLINT
    REQUIRE(mdoc.has_value());
    auto content = parse_depot_manifest(strip_secrets(*mdoc));
    REQUIRE(content.has_value());
    REQUIRE_FALSE(content->files.empty());
    std::cout << "MSVC2017_x64: plikow " << content->files.size() << ", pierwszy " << content->files[0].path
              << '\n';
    auto links = api.dependency_links();
    REQUIRE(links.has_value());
    REQUIRE_FALSE(links->empty());
    for (const std::string& l : *links) {
        std::cout << "host chunkow: " << l.substr(8, l.find('/', 8) - 8) << '\n';
    }
    const CdnChunk& c = content->files[0].chunks.at(0);
    auto cres = cdn_http.send({boost::beast::http::verb::get,
                               links->front() + "/" + *galaxy_path(es::crypto::to_hex(c.md5c)),
                               {},
                               {},
                               {}});
    REQUIRE(cres.has_value());
    REQUIRE(cres->result_int() == 200);
    CHECK(ContentStore::verify_gog_chunk(
              {reinterpret_cast<const std::uint8_t*>(cres->body().data()), cres->body().size()},
              c.md5c,  // NOLINT
              c.size, c.md5)
              .has_value());
    std::cout << "chunk zaleznosci sprawdzony\n";
}

TEST_CASE("GogVerify: przeglad katalogow, MD5 chunkow, naprawa ponownym pobraniem, bramka",
          "[fast][gog][verify]") {
    Fixture f;
    f.login();
    f.start();
    f.drain();
    es::srv::gog::GogVerify verify{f.db, f.store, f.jobs, [&f] { return f.clock; }};
    f.executor.on(ServerJobKind::gog_verify, [&](es::srv::app::JobContext& c) { return verify.step(c); });
    const auto chunks = f.dir.path / "store" / "gog" / "chunks";
    const auto put = [](const std::filesystem::path& p, std::string_view data, std::ios::openmode mode) {
        std::filesystem::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary | mode) << data;
    };
    const std::string orphan = md5_hex("stary build");
    put(chunks / galaxy(orphan), "sierota", std::ios::trunc);   // plik bez wiersza: tylko liczony
    put(chunks / "ab" / "cd" / "x.tmp", "x", std::ios::trunc);  // nazwa nie-MD5: pomijana
    std::string broken = f.b.z;
    broken[0] = static_cast<char>(broken[0] ^ 1);
    put(chunks / galaxy(f.b.md5c), broken, std::ios::trunc);  // ten sam rozmiar, zła treść → `content`
    put(chunks / galaxy(f.d.md5c), "+", std::ios::app);       // zły rozmiar → `scan`

    // Chunki sprawdzone przy pobraniu (5d-7: `verified_at`) wracają do weryfikacji po `gog.verify_interval`.
    CHECK(verify.status().value().chunks_verified == 5);
    f.clock += std::int64_t{91} * 24 * 3600 * 1000;
    const std::int64_t started = f.clock;
    // Weryfikacja czeka (`kWaitMs`), dopóki trwa naprawa `gog_ingest` — zegar przesuwany do końca.
    const auto settle = [&] {
        f.drain();
        while (f.col("SELECT count(*) FROM jobs WHERE kind = 'gog_verify' AND state = 'queued'") != "0") {
            f.clock += es::srv::gog::GogVerify::kWaitMs;
            f.drain();
        }
    };
    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_verify, "", 0, f.clock, f.clock).has_value());
    settle();  // weryfikacja, w trakcie naprawa: `gog_ingest` tej samej gry
    {
        const auto vj = f.jobs.list(std::nullopt, ServerJobKind::gog_verify, 1).value().at(0);
        CHECK(vj.progress_phase == "content");  // postęp fazy treści: sprawdzone z wszystkich chunków
        CHECK(vj.progress_total > 0);
        CHECK(vj.progress_done == vj.progress_total);
    }

    auto s = verify.status().value();
    CHECK(s.bad_total == 2);
    CHECK(s.last_bad_at.value_or(0) >= started);
    CHECK(s.orphan_files == 1);
    CHECK(s.orphan_bytes == 7);
    CHECK(s.scanned_at.value_or(0) >= started);
    CHECK_FALSE(s.job_state.has_value());
    CHECK(s.chunks_total == 5);
    CHECK(s.chunks_verified == 5);  // b i d pobrane od nowa przy naprawie: sprawdzone przy pobraniu
    CHECK(std::filesystem::exists(chunks / galaxy(orphan)));
    CHECK(std::filesystem::exists(chunks / "ab" / "cd" / "x.tmp"));
    // Naprawa: tylko złe chunki z CDN, ten sam build znowu `ingested`.
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.b.md5c)] == 2);
    CHECK(f.cdn_hits[kCdnBase20 + "/" + galaxy(f.d.md5c)] == 2);
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.c.md5c)] == 1);
    CHECK(f.col("SELECT state FROM gog_builds_seen WHERE build_id = '111'") == "ingested");
    std::ifstream fixed(chunks / galaxy(f.b.md5c), std::ios::binary);
    CHECK(std::string(std::istreambuf_iterator<char>(fixed), {}) == f.b.z);

    // Drugi przebieg w tym samym okresie: nic do sprawdzenia, bez nowych złych.
    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_verify, "", 0, f.clock, f.clock).has_value());
    settle();
    s = verify.status().value();
    CHECK(s.bad_total == 2);
    CHECK(s.chunks_verified == 5);

    // Bramka: trwa wysyłka chunka do klienta → zadanie czeka `kWaitMs`, nic nie sprawdza.
    const auto lease = f.store.lease(es::crypto::Sha256Digest{});
    const auto id = f.jobs.enqueue(ServerJobKind::gog_verify, "", 0, f.clock, f.clock).value();
    REQUIRE(f.executor.run_one(f.clock).value().has_value());
    CHECK(f.job(id).state == ServerJobState::queued);
    CHECK(f.col("SELECT next_run_at FROM jobs WHERE kind = 'gog_verify' AND state = 'queued'") ==
          std::to_string(f.clock + es::srv::gog::GogVerify::kWaitMs));
    CHECK_FALSE(f.executor.run_one(f.clock).value().has_value());  // przed terminem nic nie rusza
}

TEST_CASE("GogVerify 8-112: zajety plik nie jest kasowany ani pobierany od nowa", "[fast][gog][verify]") {
    Fixture f;
    f.login();
    f.start();
    f.drain();
    es::srv::gog::GogVerify verify{f.db, f.store, f.jobs, [&f] { return f.clock; }};
    f.executor.on(ServerJobKind::gog_verify, [&](es::srv::app::JobContext& c) { return verify.step(c); });
    const auto file = f.dir.path / "store" / "gog" / "chunks" / galaxy(f.b.md5c);
    f.clock += std::int64_t{91} * kDay;
    const HANDLE busy = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(busy != INVALID_HANDLE_VALUE);
    const auto id = f.jobs.enqueue(ServerJobKind::gog_verify, "", 0, f.clock, f.clock).value();
    f.drain();
    CloseHandle(busy);
    CHECK(f.job(id).state == ServerJobState::retry_wait);
    CHECK(verify.status().value().bad_total == 0);
    CHECK(verify.status().value().chunks_verified == 4);
    f.clock += kDay;
    f.drain();
    CHECK(f.job(id).state == ServerJobState::completed);
    CHECK(verify.status().value().bad_total == 0);
    CHECK(verify.status().value().chunks_verified == 5);
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.b.md5c)] == 1);
}

TEST_CASE("GogSync 8-112 v1: brak jednego opisu nie zaniza rozmiaru", "[fast][gog][ingest][v1]") {
    Fixture f;
    const V1Game g;
    g.install(f, true);
    f.login();
    GogSync sync{f.db, f.auth, f.api, f.jobs, [&f] { return f.clock; }};
    sync.set_cdn_transport([&f](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
        const auto it = f.cdn.find(r.url);
        return it == f.cdn.end() ? reply(404, "{}") : reply(200, it->second);
    });
    std::ignore = sync.check_game("10", f.clock, std::nullopt);
    CHECK(f.col("SELECT COALESCE(plan_total_bytes, 0) FROM gog_products WHERE product_id = '10'") == "0");
}

TEST_CASE("GogIngest 8-112: uszkodzona kopia na jednym serwerze CDN - dane z nastepnego",
          "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    std::string& page = f.gog.pages[kSecureUrl];
    REQUIRE(page.starts_with(R"({"urls":[)"));
    page.insert(9, R"({"endpoint_name":"inny","url_format":"https://gog-cdn-inny.gog.com{path}",)"
                   R"("parameters":{"path":"/x"}},)");
    std::string bad = f.b.z;
    bad[bad.size() / 2] = static_cast<char>(bad[bad.size() / 2] ^ 1);
    const std::string other = "https://gog-cdn-inny.gog.com/x/" + galaxy(f.b.md5c);
    f.cdn[other] = f.b.z;
    f.cdn[kCdnBase + "/" + galaxy(f.b.md5c)] = bad;  // fastly jest pytany pierwszy
    const auto id = f.start();
    f.drain();
    CHECK(f.job(id).state == ServerJobState::completed);
    CHECK(f.cdn_hits[other] == 1);
}

TEST_CASE("GogVerify 5d-7: czeka, gdy trwa pobieranie GOG (ten sam dysk)", "[fast][gog][verify]") {
    Fixture f;
    f.login();
    f.start();
    f.drain();
    es::srv::gog::GogVerify verify{f.db, f.store, f.jobs, [&f] { return f.clock; }};
    f.executor.on(ServerJobKind::gog_verify, [&](es::srv::app::JobContext& c) { return verify.step(c); });
    // Pobieranie zaczęte i odłożone (termin w przyszłości, żeby nie ruszyło w teście).
    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_ingest, "999", 0, f.clock + 86'400'000, f.clock).has_value());
    REQUIRE(f.db.execute("UPDATE jobs SET progress_phase = 'chunks' WHERE target = '999'").has_value());
    const auto id = f.jobs.enqueue(ServerJobKind::gog_verify, "", 0, f.clock, f.clock).value();
    f.drain();  // weryfikacja wraca do kolejki z terminem `kWaitMs`
    const JobRecord j = f.job(id);
    CHECK(j.state == ServerJobState::queued);
    CHECK(j.next_run_at == f.clock + es::srv::gog::GogVerify::kWaitMs);
    CHECK(j.progress_phase.empty());  // nic nie sprawdzało
}

TEST_CASE("GogVerify 5c-24: ta sama tresc w dwoch kompresjach GOG nie jest zlym chunkiem",
          "[fast][gog][verify]") {
    Fixture f;
    es::srv::gog::GogVerify verify{f.db, f.store, f.jobs, [&f] { return f.clock; }};
    f.executor.on(ServerJobKind::gog_verify, [&](es::srv::app::JobContext& c) { return verify.step(c); });
    // GOG kompresuje tę samą treść różnie w różnych grach: jeden SHA-256, dwa pliki md5c o innych rozmiarach.
    std::string data;
    for (int i = 0; i < 200; ++i) {
        data += "wspolna tresc " + std::to_string(i % 7);
    }
    for (const int level : {9, 0}) {
        const std::string z = deflate_text(data, level);
        const auto md5c = es::crypto::md5(z);
        const std::span<const std::uint8_t> bytes{reinterpret_cast<const std::uint8_t*>(z.data()),  // NOLINT
                                                  z.size()};
        auto checked = ContentStore::verify_gog_chunk(bytes, md5c, data.size(), std::nullopt);
        REQUIRE(checked.has_value());
        REQUIRE(f.store.write_gog_chunk(md5c, bytes).has_value());
        REQUIRE(f.store.record_gog_chunk(*checked, 0).has_value());
    }
    const auto batch = f.store.gog_verify_batch(f.clock, 100, std::uint64_t{1} << 30U).value();
    REQUIRE(batch.size() == 2);
    CHECK(batch[0].csize != batch[1].csize);  // każdy plik ze swoim rozmiarem

    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_verify, "", 0, f.clock, f.clock).has_value());
    f.drain();
    CHECK(verify.status().value().bad_total == 0);
    CHECK(f.jobs.list(std::nullopt, ServerJobKind::gog_ingest, 10).value().empty());  // bez pętli pobierania
}

TEST_CASE("GogVerify 5b-4b: mikrochunek GogGui z trescia w SFC usuniety, inne sieroty zostaja",
          "[fast][gog][verify][sfc]") {
    Fixture f;
    SfcGame g;
    g.install(f);
    f.login();
    f.start();
    f.drain();
    es::srv::gog::GogVerify verify{f.db, f.store, f.jobs, [&f] { return f.clock; }};
    f.executor.on(ServerJobKind::gog_verify, [&](es::srv::app::JobContext& c) { return verify.step(c); });
    const auto chunks = f.dir.path / "store" / "gog" / "chunks";
    const auto put = [](const std::filesystem::path& p, std::string_view data) {
        std::filesystem::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << data;
    };
    // Mikrochunki z archiwum GogGui (serwer ich nie pobrał): s1 i s2 mają treść w kontenerze.
    put(chunks / galaxy(g.s1.md5c), g.s1.z);
    put(chunks / galaxy(g.s2.md5c), g.s2.z);
    const Chunk other{"stary build, inna tresc"};
    put(chunks / galaxy(other.md5c), other.z);  // zlib, ale nie wycinek: zostaje
    const std::string not_zlib = md5_hex("nie zlib");
    put(chunks / galaxy(not_zlib), "nie zlib");  // zły strumień: zostaje
    const Chunk big{std::string(70 * 1024, 'q') + "x"};
    put(chunks / galaxy(big.md5c), big.z + std::string(70 * 1024, 'z'));  // ponad 64 KiB: nieczytany, zostaje

    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_verify, "", 0, f.clock, f.clock).has_value());
    f.drain();
    auto s = verify.status().value();
    CHECK(s.micro_deleted == 2);
    CHECK(s.micro_bytes == static_cast<std::int64_t>(g.s1.z.size() + g.s2.z.size()));
    CHECK(s.orphan_files == 3);
    CHECK(s.bad_total == 0);
    CHECK_FALSE(std::filesystem::exists(chunks / galaxy(g.s1.md5c)));
    CHECK_FALSE(std::filesystem::exists(chunks / galaxy(g.s2.md5c)));
    CHECK(std::filesystem::exists(chunks / galaxy(other.md5c)));
    CHECK(std::filesystem::exists(chunks / galaxy(not_zlib)));
    CHECK(std::filesystem::exists(chunks / galaxy(big.md5c)));
    CHECK(std::filesystem::exists(chunks / galaxy(g.box.md5c)));  // kontener z wierszem nietknięty
    // Wycinek nadal serwowany z kontenera.
    auto slice = f.store.find_chunk(es::crypto::sha256(g.s2.data));
    REQUIRE(slice.has_value());
    REQUIRE(slice->has_value());
    CHECK((*slice)->location == es::api::ChunkLocation::sfc_slice);

    REQUIRE(f.jobs.enqueue(ServerJobKind::gog_verify, "", 0, f.clock, f.clock).has_value());
    f.drain();
    s = verify.status().value();
    CHECK(s.micro_deleted == 2);  // drugi przegląd nic nie usuwa
    CHECK(s.orphan_files == 3);
}

TEST_CASE("GogIngest extras 5b-5: bez folderu extras pominiete, plik GogGui zastapiony, obce pliki zostaja",
          "[fast][gog][ingest][extras]") {
    SECTION("folder nie wybrany: gra gotowa, extras nie pobierane") {
        Fixture f;
        std::string manual;
        extras_fixture(f, manual);
        REQUIRE(es::srv::infra::GogStore{f.db}.set_extras_folder(std::nullopt, 0).has_value());
        f.login();
        const auto id = f.start();
        f.drain();
        REQUIRE(f.job(id).state == ServerJobState::completed);
        CHECK(f.cdn_hits[x_cdn("manual%20EN.pdf")] == 0);
        CHECK_FALSE(f.store.current_index("gogx:10").value().has_value());
        CHECK(f.store.current_index("gog:10").value().has_value());
    }
    SECTION("plik o tej nazwie z GogGui: pobierany od nowa; inne pliki w folderze nietkniete") {
        Fixture f;
        std::string manual;
        extras_fixture(f, manual);
        std::filesystem::create_directories(extras_dir(f));
        std::ofstream(extras_dir(f) / "manual EN.pdf", std::ios::binary) << "stara kopia GogGui";
        std::ofstream(extras_dir(f) / "notatki.txt", std::ios::binary) << "obcy plik";
        f.login();
        const auto id = f.start();
        f.drain();
        REQUIRE(f.job(id).state == ServerJobState::completed);
        CHECK(f.cdn_hits[x_cdn("manual%20EN.pdf")] == 1);
        std::ifstream in(extras_dir(f) / "manual EN.pdf", std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == manual);
        std::ifstream other(extras_dir(f) / "notatki.txt", std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>(other), {}) == "obcy plik");
    }
    SECTION("brak bezpiecznego sluga: folder = numer gry") {
        Fixture f;
        std::string manual;
        extras_fixture(f, manual);
        f.exec("UPDATE gog_products SET slug = NULL WHERE product_id = '10'");
        f.login();
        const auto id = f.start();
        f.drain();
        REQUIRE(f.job(id).state == ServerJobState::completed);
        CHECK(std::filesystem::exists(f.dir.path / "extras" / "10" / "manual EN.pdf"));
    }
}

TEST_CASE("safe_slug: regula GogGui i nazwy urzadzen Windows", "[fast][gog]") {
    using es::srv::gog::safe_slug;
    CHECK(safe_slug("the_witcher_3_wild_hunt"));
    CHECK(safe_slug("a-b"));
    CHECK_FALSE(safe_slug(""));
    CHECK_FALSE(safe_slug("_x"));
    CHECK_FALSE(safe_slug("Gra"));
    CHECK_FALSE(safe_slug("a/b"));
    CHECK_FALSE(safe_slug(".."));
    CHECK_FALSE(safe_slug("con"));
    CHECK_FALSE(safe_slug("com1"));
    CHECK(safe_slug("com"));
    CHECK_FALSE(safe_slug(std::string(122, 'a')));
}

TEST_CASE("GogStore games: stany listy gier GOG, rozmiar pobranej, DLC i nieposiadane pominiete",
          "[fast][gog][ingest]") {
    Fixture f;
    using St = es::api::GogGameState;
    es::srv::infra::GogStore gs{f.db};
    f.exec("INSERT INTO gog_products(product_id, title, kind, owned) VALUES('40', 'alfa', 'game', 1)");
    f.exec(
        "INSERT INTO gog_products(product_id, title, kind, owned, last_error) "
        "VALUES('50', 'Beta', 'game', 1, 'brak buildu Windows')");
    f.exec("INSERT INTO gog_products(product_id, title, kind, owned) VALUES('60', 'Zeta', 'game', 0)");
    f.exec("UPDATE gog_products SET title = 'Gamma' WHERE product_id = '10'");

    const auto by_id = [&](const std::string& pid) {
        es::srv::infra::GogGameRow found;  // brak gry: puste id, sprawdzenia niżej nie przejdą
        for (auto& g : gs.games(100).value()) {
            if (g.product_id == pid) {
                found = std::move(g);
            }
        }
        return found;
    };
    auto list = gs.games(100).value();
    REQUIRE(list.size() == 3);  // DLC 20/30 i nieposiadana 60 pominięte
    CHECK(list[0].title == "alfa");
    CHECK(list[1].title == "Beta");
    CHECK(list[2].title == "Gamma");
    CHECK(by_id("40").state == St::not_ingested);
    CHECK(by_id("50").state == St::failed);
    CHECK(by_id("50").error == "brak buildu Windows");
    CHECK(by_id("10").state == St::update_available);  // build 111 `new`, jeszcze nie pobrany
    CHECK_FALSE(by_id("10").size.has_value());
    CHECK(gs.games(2).value().size() == 2);

    f.login();
    const auto id = f.start();
    CHECK(by_id("10").state == St::queued);
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    const auto done = by_id("10");
    CHECK(done.state == St::ingested);
    CHECK(done.build_id == "111");
    REQUIRE(done.size.has_value());
    CHECK(*done.size > 0);
}

TEST_CASE("GogIngest 5d-15: chunk ponawiany przy odmowie CDN, po rundach powod w bledzie",
          "[fast][gog][ingest]") {
    SECTION("dwie odmowy 429, trzecia runda udana - pobieranie konczy sie") {
        Fixture f;
        f.login();
        f.cdn_flaky[kCdnBase + "/" + galaxy(f.b.md5c)] = 2;
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::completed);
        CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.b.md5c)] == 3);
    }
    SECTION("odmowa we wszystkich rundach - ponowienie zadania z kodem HTTP i hostem") {
        Fixture f;
        f.login();
        f.cdn_flaky[kCdnBase + "/" + galaxy(f.b.md5c)] = 1000;
        const auto id = f.start();
        f.drain();
        const auto j = f.job(id);
        CHECK(j.state == ServerJobState::retry_wait);
        CHECK(j.error.value_or("").find("HTTP 429") != std::string::npos);
        CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.b.md5c)] == GogIngest::kChunkAttempts);
    }
}

TEST_CASE("GogIngest 8-23: zamykanie serwera - bez ponowien, zadanie wraca do kolejki",
          "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    bool closing = false;
    f.ingest.set_stopping([&closing] { return closing; });
    f.cdn_flaky[kCdnBase + "/" + galaxy(f.b.md5c)] = 1000;
    closing = true;
    const auto id = f.start();
    f.drain();
    CHECK(f.job(id).state == ServerJobState::retry_wait);
    CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(f.b.md5c)] == 0);
    closing = false;
    f.cdn_flaky.clear();
    f.clock += 7 * 86'400'000LL;
    f.drain();
    CHECK(f.job(id).state == ServerJobState::completed);
}

TEST_CASE("GogIngest 5d-16: depot jezyka bez pliku na CDN pominiety, gra gotowa w innych jezykach",
          "[fast][gog][ingest]") {
    const std::string kEn = "44444444444444444444444444444444";
    const std::string kPl = "55555555555555555555555555555555";
    const Chunk en{"tekst angielski gry"};
    const Chunk pl{"tekst polski gry"};
    const auto with_languages = [&](Fixture& f, const std::string& pl_lang) {
        f.meta["depots"].as_array().push_back(
            json::object{{"productId", "10"}, {"languages", json::array{"en-US"}}, {"manifest", kEn}});
        f.meta["depots"].as_array().push_back(json::object{
            {"productId", "10"}, {"languages", json::array{json::string(pl_lang)}}, {"manifest", kPl}});
        f.publish();
        f.cdn[manifest_url(kEn)] = deflate_text(json::serialize(
            json::object{{"depot", json::object{{"items", json::array{file("lang/en.txt", {&en})}}}}}));
        f.cdn[manifest_url(kPl)] = deflate_text(json::serialize(
            json::object{{"depot", json::object{{"items", json::array{file("lang/pl.txt", {&pl})}}}}}));
        f.cdn[kCdnBase + "/" + galaxy(en.md5c)] = en.z;
        f.cdn_gone.insert(kCdnBase + "/" + galaxy(pl.md5c));
    };
    SECTION("polski niedostepny, angielski jest - wersja bez polskiego") {
        Fixture f;
        f.login();
        with_languages(f, "pl-PL");
        const auto id = f.start();
        f.drain();
        REQUIRE(f.job(id).state == ServerJobState::completed);
        const auto idx = f.index();
        CHECK(std::ranges::none_of(idx.units, [](const es::manifest::IndexUnit& u) {
            return u.languages == std::vector<std::string>{"pl-PL"};
        }));
        CHECK(std::ranges::any_of(idx.units, [](const es::manifest::IndexUnit& u) {
            return u.languages == std::vector<std::string>{"en-US"};
        }));
        CHECK(f.cdn_hits[kCdnBase + "/" + galaxy(pl.md5c)] ==
              GogIngest::kChunkAttempts);  // raz, bez powtórki
    }
    SECTION("depot wspolny (*) niedostepny - bez pomijania, ponowienie zadania") {
        Fixture f;
        f.login();
        with_languages(f, "pl-PL");
        f.cdn_gone.insert(kCdnBase + "/" + galaxy(f.c.md5c));  // readme z depotu `*`
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::retry_wait);
        CHECK(f.job(id).error.value_or("").find("HTTP 403") != std::string::npos);
    }
}

TEST_CASE("v2_meta_url: dowolny host https, stala sciezka i skrot; cdn.gog.com bez zmian, reszta na fastly",
          "[fast][gog]") {
    const std::string path = "content-system/v2/meta/" + galaxy(kMetaHash);
    CHECK(v2_meta_url("https://cdn.gog.com/" + path) == "https://cdn.gog.com/" + path);
    CHECK(v2_meta_url("https://gog-cdn-cp77.gcdn.co/" + path) ==
          std::string(kManifestBase) + galaxy(kMetaHash));
    CHECK(v2_meta_url("https://gog-cdn-fastly-cp77.gog.com/" + path) ==
          std::string(kManifestBase) + galaxy(kMetaHash));
    CHECK_FALSE(v2_meta_url("http://cdn.gog.com/" + path).has_value());
    CHECK_FALSE(v2_meta_url("https:///" + path).has_value());
    CHECK_FALSE(v2_meta_url("https://cdn.gog.com/content-system/v2/meta/ab/cd/xyz").has_value());
    CHECK_FALSE(v2_meta_url("https://cdn.gog.com/content-system/v2/meta/00/00/" + kMetaHash).has_value());
}

TEST_CASE("GogIngest 5d-10: po pobraniu plan gry - nic do pobrania, calosc ponownie uzyta",
          "[fast][gog][ingest]") {
    Fixture f;
    f.login();
    const auto id = f.start();
    f.exec(
        "UPDATE gog_products SET plan_download_bytes = 500, plan_reused_bytes = 0, plan_total_bytes = 500 "
        "WHERE product_id = '10'");
    f.drain();
    REQUIRE(f.job(id).state == ServerJobState::completed);
    CHECK(f.col("SELECT plan_download_bytes || '/' || plan_reused_bytes FROM gog_products WHERE product_id = "
                "'10'") == "0/500");
    // Audyt 5d: naprawa (`reingest`) — plan nieznany do następnego sprawdzenia, nie „0 do pobrania”.
    REQUIRE(es::srv::infra::GogStore(f.db).reingest("10").value());
    CHECK(f.col("SELECT coalesce(plan_download_bytes, -1) || '/' || coalesce(plan_reused_bytes, -1) FROM "
                "gog_products WHERE product_id = '10'") == "-1/-1");
}

TEST_CASE("GogIngest: meta buildu z dowolnego hosta CDN pobierane ze stalego fastly, zly ksztalt odrzucony",
          "[fast][gog][ingest]") {
    const std::string fastly = "https://gog-cdn-fastly.gog.com/content-system/v2/meta/" + galaxy(kMetaHash);
    const auto with_link = [&](Fixture& f, const std::string& link) {
        f.gog.pages[builds_url(kPid)] =
            R"({"items":[{"build_id":"111","generation":2,"date_published":"2024-01-02T03:04:05+0000",)"
            R"("version_name":"1.0.2","link":")" +
            link + R"("}]})";
        f.cdn[link] = f.cdn[kMetaUrl];
    };
    {
        Fixture f;
        with_link(f, fastly);
        f.login();
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::completed);
        CHECK(f.cdn_hits[fastly] == 1);
        CHECK(f.col("SELECT current_build_id FROM gog_products WHERE product_id = '10'") == "111");
    }
    // Cyberpunk 2077: meta na hoście gry — `*.gog.com`, od 2026-12-21 także `gog-cdn-cp77.gcdn.co` (5d-7);
    // pobranie idzie na stały host fastly, nie na host z odpowiedzi, więc host nie jest sprawdzany (jak w
    // GogGui).
    for (const std::string& other :
         {"https://gog-cdn-fastly-cp77.gog.com/content-system/v2/meta/" + galaxy(kMetaHash),
          "https://gog-cdn-cp77.gcdn.co/content-system/v2/meta/" + galaxy(kMetaHash),
          "https://inny.example/content-system/v2/meta/" + galaxy(kMetaHash)}) {
        Fixture f;
        with_link(f, other);
        f.cdn[fastly] = f.cdn[kMetaUrl];
        f.login();
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::completed);
        CHECK(f.cdn_hits[fastly] == 1);
        CHECK(f.cdn_hits[other] == 0);
    }
    for (const std::string& bad :
         {"https:///content-system/v2/meta/" + galaxy(kMetaHash),
          "https://gog-cdn-fastly.gog.com/x/content-system/v2/meta/" + galaxy(kMetaHash),
          "http://gog-cdn-fastly.gog.com/content-system/v2/meta/" + galaxy(kMetaHash),
          "https://gog-cdn-fastly.gog.com/content-system/v1/meta/" + galaxy(kMetaHash)}) {
        Fixture f;
        with_link(f, bad);
        f.login();
        const auto id = f.start();
        f.drain();
        CHECK(f.job(id).state == ServerJobState::failed);
        CHECK(f.job(id).error == "niepoprawny adres meta buildu");
    }
}

TEST_CASE("GogIngest 5c-1c: prepare_store zaklada magazyn przy pierwszym POBIERZ", "[fast][gog][ingest]") {
    Fixture f;
    const auto root = f.dir.path / "nowy" / "gog";
    f.store.set_gog_root(root);
    CHECK_FALSE(std::filesystem::exists(root / "archive.json"));
    CHECK(f.ingest.prepare_store());
    CHECK(f.ingest.ready());
    CHECK(f.ingest.prepare_store());  // istniejący magazyn zostaje
    f.store.set_gog_root(std::nullopt);
    CHECK_FALSE(f.ingest.prepare_store());
}

TEST_CASE("gog_rel 5c-28: nazwa od GOG w NFD sprowadzona do NFC, niebezpieczna odrzucona", "[fast][gog]") {
    CHECK(es::srv::gog::gog_rel("Maps/[HotA] Le Mai\xCC\x82tre.h3m") ==
          std::optional<std::string>("Maps/[HotA] Le Ma\xC3\xAEtre.h3m"));
    CHECK_FALSE(es::srv::gog::gog_rel("../x").has_value());
    CHECK_FALSE(es::srv::gog::gog_rel("\xC3").has_value());
}
