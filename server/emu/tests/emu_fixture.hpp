#pragma once
// Baza, magazyn treści i udawana sieć wydawców dla testów pakietów emulatorów.

#include "zip_fixture.hpp"

#include "es/srv/emu/emu_check.hpp"
#include "es/srv/emu/emu_package.hpp"
#include "es/srv/infra/migrations.hpp"

#include <catch2/catch_test_macros.hpp>
#include <windows.h>

#include <filesystem>
#include <map>
#include <random>
#include <string>

namespace es::srv::emu::test {

namespace fs = std::filesystem;
namespace mf = es::manifest;

inline std::string core_dll(WORD machine = IMAGE_FILE_MACHINE_AMD64) {
    IMAGE_DOS_HEADER dos{};
    dos.e_magic = IMAGE_DOS_SIGNATURE;
    dos.e_lfanew = sizeof(dos);
    IMAGE_NT_HEADERS64 nt{};
    nt.Signature = IMAGE_NT_SIGNATURE;
    nt.FileHeader.Machine = machine;
    nt.FileHeader.Characteristics = IMAGE_FILE_DLL;
    nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    return std::string(reinterpret_cast<const char*>(&dos), sizeof(dos)) +
           std::string(reinterpret_cast<const char*>(&nt), sizeof(nt));
}

struct Fixture {
    fs::path dir = fs::temp_directory_path() / ("es_emu_pkg_" + std::to_string(std::random_device{}()));
    es::db::Database db = es::db::Database::open_memory().value();
    SystemsCatalog systems = load_systems_file(fs::path(ES_SERVER_DATA_DIR) / "systems.json").value();
    EmulatorCatalog catalog = load_emulators_dir(fs::path(ES_SERVER_DATA_DIR), systems).value();
    es::srv::infra::ContentStore store{dir / "store", db};
    archive::ArchiveExtractor extractor{fs::path(ES_EXTRACT_EXE)};
    std::string tag = "v1";
    std::string stamp = "Tue, 22 Dec 2026 06:38:04 GMT";
    std::string asset;                      // nazwa paczki w odpowiedzi GitHuba
    std::map<std::string, fs::path> files;  // adres (fragment) → plik do „pobrania”
    int net_status = 200;
    NeededItem duck{"duckstation", {}, {"psx"}};
    EmuNet net;

    Fixture() {
        fs::create_directories(dir);
        REQUIRE(es::db::migrate(db, es::srv::infra::server_migrations(), es::srv::infra::kApplicationId)
                    .has_value());
        REQUIRE(seed_catalogs(db, systems, catalog).has_value());
        net.send = [this](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
            es::net::Response res;
            res.result(200);
            res.set(boost::beast::http::field::last_modified, stamp);
            if (r.method == boost::beast::http::verb::get) {
                res.body() = R"({"tag_name":")" + tag +
                             R"(","draft":false,"prerelease":false,"assets":[{"name":")" + asset +
                             R"(","browser_download_url":"https://github.com/x/)" + asset + R"("}]})";
            }
            return res;
        };
        net.send_to_file = [this](const es::net::PublicRequest& r, const fs::path& file,
                                  std::uint64_t) -> es::net::NetResult<es::net::Response> {
            for (const auto& [part, src] : files) {
                if (r.url.contains(part)) {
                    fs::copy_file(src, file, fs::copy_options::overwrite_existing);
                }
            }
            es::net::Response res;
            res.result(static_cast<unsigned>(net_status));
            return res;
        };
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    std::string check(const NeededItem& item) {
        auto r = check_item(db, catalog, net, dir / "dl", item, 1000);
        return r ? r->outcome : "blad: " + r.error();
    }
    std::string pack(const NeededItem& item) {
        auto r = package_item(db, store, extractor, catalog, dir / "dl", dir / "work", item, 2000);
        return r ? *r : "blad: " + r.error();
    }
    mf::EsIndex index(const std::string& id) {
        const auto sha = store.current_index(id).value();
        REQUIRE(sha.has_value());
        return mf::parse_index(store.read_index(*sha).value()).value();
    }
    std::map<std::string, mf::File> package_files(const std::string& id) {
        std::map<std::string, mf::File> out;
        for (const mf::File& f :
             mf::parse_manifest(store.read_manifest(index(id).units.at(0).manifest).value()).value().files) {
            out[f.path] = f;
        }
        return out;
    }
};

}  // namespace es::srv::emu::test
