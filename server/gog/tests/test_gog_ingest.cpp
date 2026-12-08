// Pobieranie gier GOG v2 (5a-4): pełne pobranie małej gry z posiadanym i nieposiadanym DLC, wznowienie,
// dedupe, R5-02/03/05/06, ścieżki, serwowanie i GC chunków `gog_chunk`. Atrapa API GOG z fake_gog.hpp, atrapa
// CDN to mapa adres → bajty.
#include "fake_gog.hpp"

#include "es/crypto/hex.hpp"
#include "es/manifest/manifest.hpp"
#include "es/srv/gog/gog_ingest.hpp"
#include "es/srv/infra/content_store.hpp"
#include "es/srv/infra/job_store.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <zlib.h>

#include <cstdlib>
#include <fstream>
#include <iostream>

using namespace es_gog_test;
using es::api::ServerJobKind;
using es::api::ServerJobState;
namespace json = boost::json;

namespace {

std::string deflate_text(std::string_view data) {
    uLongf len = compressBound(static_cast<uLong>(data.size()));
    std::string out(len, '\0');
    REQUIRE(compress2(reinterpret_cast<Bytef*>(out.data()), &len,   // NOLINT(*-reinterpret-cast)
                      reinterpret_cast<const Bytef*>(data.data()),  // NOLINT(*-reinterpret-cast)
                      static_cast<uLong>(data.size()), 6) == Z_OK);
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
const std::string kM1 = "11111111111111111111111111111111";
const std::string kM2 = "22222222222222222222222222222222";
const std::string kM3 = "33333333333333333333333333333333";

std::string manifest_url(const std::string& id) {
    return "https://gog-cdn-fastly.gog.com/content-system/v2/meta/" + galaxy(id);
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
    std::set<std::string> cdn_down;  // adres → 503
    GogIngest ingest{db, api, store,
                     [this](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
                         ++cdn_hits[r.url];
                         for (const auto& [k, v] : r.headers) {
                             CHECK(k != "Authorization");  // CDN nigdy nie dostaje tokenu
                         }
                         if (cdn_down.contains(r.url)) {
                             return reply(503, "{}");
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
        {"products", json::array{json::object{{"productId", "10"}, {"name", "Gra"}}}},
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

    Fixture() {
        REQUIRE(GogIngest::create_store(dir.path / "store" / "gog"));
        store.set_gog_root(dir.path / "store" / "gog");
        executor.on(ServerJobKind::gog_ingest,
                    [this](es::srv::app::JobContext& ctx) { return ingest.ingest(ctx); });
        exec("INSERT INTO gog_products(product_id, kind, owned) VALUES('10', 'game', 1)");
        exec(
            "INSERT INTO gog_products(product_id, kind, owned, base_product_id) VALUES('20', 'dlc', 1, "
            "'10')");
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
        publish();
    }
    // Atrapa CDN z bieżącymi meta i manifestami (meta skompresowana, manifest 1 czysty JSON).
    void publish() {
        cdn[kMetaUrl] = deflate_text(json::serialize(meta));
        json::object m1{{"version", 2}, {"depot", json::object{{"items", items1}, {"secure_link", "x"}}}};
        cdn[manifest_url(kM1)] = json::serialize(m1);
        cdn[manifest_url(kM2)] =
            deflate_text(json::serialize(json::object{{"depot", json::object{{"items", items2}}}}));
        cdn[manifest_url(kM3)] =
            deflate_text(json::serialize(json::object{{"depot", json::object{{"items", items3}}}}));
        for (const Chunk* ch : {&a, &b, &c, &d, &e}) {
            cdn[kCdnBase + "/" + galaxy(ch->md5c)] = ch->z;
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
    CHECK(f.col("SELECT COUNT(*) FROM chunks WHERE loc_kind = 'gog_chunk'") == "4");
    CHECK(f.col("SELECT COUNT(*) FROM chunk_md5c") == "4");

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
          "build v1: pobieranie w kroku 5a-6");
    CHECK(f.col("SELECT state FROM gog_builds_seen WHERE build_id = '111'") == "new");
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
    REQUIRE(f.store.record_gog_chunk(*checked).has_value());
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
    CHECK(f.col("SELECT COUNT(*) FROM chunks WHERE loc_kind = 'gog_chunk'") == "4");
    CHECK(f.col("SELECT COUNT(*) FROM chunk_md5c") == "4");
    CHECK(std::filesystem::exists(f.dir.path / "store" / "gog" / "chunks" / galaxy(f.a.md5c)));

    Fixture g;
    g.store.set_gog_root(g.dir.path / "brak");
    g.login();
    const auto id2 = g.start();
    g.drain();
    CHECK(g.job(id2).state == ServerJobState::failed);
    CHECK(g.job(id2).error.value_or("") == "brak magazynu GOG");
}

// Ręcznie: meta, manifesty i kilka chunków jednej gry z prawdziwego GOG do katalogu tymczasowego (nic nie
// trafia do magazynu serwera). Uruchomienie: tools\gog-live-test.ps1 -Filter "[.live][ingest]".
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
        auto files = parse_depot_manifest(strip_secrets(*man_doc));
        if (!files) {
            std::cout << "manifest depotu: blad " << static_cast<int>(files.error())
                      << " (SFC bez chunkow?)\n";
        }
        REQUIRE(files.has_value());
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
        return;
    }
    FAIL("brak posiadanej gry z buildem v2");
}
