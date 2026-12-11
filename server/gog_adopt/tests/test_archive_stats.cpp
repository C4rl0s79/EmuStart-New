// Pomiar archiwum GogGui samym odczytem: chunki bieżących buildów, tylko starszych, niczyje, brakujące.
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/gog_adopt/archive_stats.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace json = boost::json;
using namespace es::srv::gog_adopt;

namespace {

struct Dir {
    Dir() : path(fs::temp_directory_path() / ("es_stats_" + std::to_string(std::random_device{}()))) {
        fs::create_directories(path);
    }
    Dir(const Dir&) = delete;
    Dir& operator=(const Dir&) = delete;
    ~Dir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    fs::path path;
};

void write(const fs::path& p, std::string_view text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

std::string hex(std::string_view s) {
    return es::crypto::to_hex(es::crypto::md5(s));
}

// Chunk = treść pliku w `chunks/`; nazwa = MD5 treści (pomiar nie sprawdza bajtów).
struct Chunk {
    std::string body;
    std::string md5c = hex(body);
};

void record(const fs::path& root, const std::string& pid, const std::string& build, bool complete,
            const std::vector<std::string>& manifests) {
    json::array depots;
    for (const auto& m : manifests) {
        depots.push_back(json::object{{"manifest", m}});
    }
    write(root / "products" / pid / (build + ".json"),
          json::serialize(json::object{{"format", "goggui-depot-archive"},
                                       {"version", 1},
                                       {"product_id", pid},
                                       {"build_id", build},
                                       {"state", complete ? "complete" : "incomplete"},
                                       {"depots", depots},
                                       {"dependencies", json::array{}}}));
}

void manifest(const fs::path& root, const std::string& id, const std::vector<const Chunk*>& chunks) {
    json::array list;
    for (const Chunk* c : chunks) {
        list.push_back(json::object{{"md5", hex("x" + c->body)},
                                    {"size", c->body.size() + 1},
                                    {"compressedMd5", c->md5c},
                                    {"compressedSize", c->body.size()}});
    }
    json::object man{{"depot",
                      {{"items", json::array{json::object{
                                     {"type", "DepotFile"}, {"path", "bin/" + id}, {"chunks", list}}}}}}};
    write(root / "manifests/depot" / id.substr(0, 2) / id.substr(2, 2) / (id + ".json"),
          json::serialize(man));
}

void store(const fs::path& root, const Chunk& c) {
    write(root / "chunks" / c.md5c.substr(0, 2) / c.md5c.substr(2, 2) / c.md5c, c.body);
}

}  // namespace

TEST_CASE("archive_stats: biezacy build to najnowszy kompletny, sieroty tylko starszych",
          "[fast][gog][adopt]") {
    Dir dir;
    const fs::path root = dir.path / "_depots";
    write(root / "archive.json", R"({"format":"goggui-depot-archive","version":1})");
    const Chunk shared{"wspolny"};
    const Chunk old_only{"tylko w starym buildzie"};
    const Chunk gone{"nowy bez pliku"};
    const Chunk partial{"z niekompletnego"};
    const Chunk nobody{"niczyj plik"};
    // Produkt 10: build 9 (starszy), build 10 (bieżący: dłuższy numer), build 11 niekompletny.
    record(root, "10", "9", true, {"aa000001", "aa000009"});  // aa000009 bez pliku manifestu
    record(root, "10", "10", true, {"bb000001"});
    record(root, "10", "11", false, {"cc000001"});
    record(root, "20", "3", false, {});  // tylko niekompletny: nie liczy się jako produkt
    manifest(root, "aa000001", {&shared, &old_only});
    manifest(root, "bb000001", {&shared, &gone});
    manifest(root, "cc000001", {&partial});
    for (const Chunk* c : {&shared, &old_only, &partial, &nobody}) {
        store(root, *c);
    }
    write(root / "chunks/zz/yy/nie-md5", "abc");  // obca nazwa = niczyj

    auto arch = GogGuiArchive::open(root);
    REQUIRE(arch.has_value());
    std::vector<std::string> phases;
    const auto s = archive_stats(*arch, [&](std::string_view p, std::uint64_t, std::uint64_t) {
                       if (phases.empty() || phases.back() != p) {
                           phases.emplace_back(p);
                       }
                   }).value();
    CHECK(phases == std::vector<std::string>{"rekordy", "manifesty", "chunki"});
    CHECK(s.products == 1);
    CHECK(s.builds_complete == 2);
    CHECK(s.builds_incomplete == 2);
    CHECK(s.older_builds == 3);
    CHECK(s.manifests == 3);
    CHECK(s.manifests_missing == 1);
    CHECK(s.manifests_bad == 0);
    CHECK(s.total.files == 5);
    CHECK(s.total.bytes ==
          shared.body.size() + old_only.body.size() + partial.body.size() + nobody.body.size() + 3);
    CHECK(s.live.files == 1);
    CHECK(s.live.bytes == shared.body.size());
    CHECK(s.old_only.files == 2);  // stary build i niekompletny
    CHECK(s.old_only.bytes == old_only.body.size() + partial.body.size());
    CHECK(s.unreferenced.files == 2);
    CHECK(s.unreferenced.bytes == nobody.body.size() + 3);
    CHECK(s.live_missing == 1);
}

TEST_CASE("archive_stats: puste archiwum bez katalogu chunks", "[fast][gog][adopt]") {
    Dir dir;
    const fs::path root = dir.path / "_depots";
    write(root / "archive.json", R"({"format":"goggui-depot-archive","version":1})");
    auto arch = GogGuiArchive::open(root);
    REQUIRE(arch.has_value());
    const auto s = archive_stats(*arch).value();
    CHECK(s.products == 0);
    CHECK(s.total.files == 0);
    CHECK(s.live_missing == 0);
}
