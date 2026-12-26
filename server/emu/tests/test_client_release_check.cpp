// 8-2: wydanie klienta z GitHuba: podpis, zgodność z serwerem, brak cofania, nic z niepodpisanego wydania.
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/emu/client_release_check.hpp"
#include "es/srv/infra/client_release.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>
#include <openssl/evp.h>

#include <fstream>
#include <memory>
#include <random>
#include <set>
#include <span>

using namespace es::srv;
namespace fs = std::filesystem;
namespace json = boost::json;

namespace {

struct Rig {
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key{EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519"),
                                                            &EVP_PKEY_free};
    fs::path dir = fs::temp_directory_path() / ("es_client_rel_" + std::to_string(std::random_device{}()));
    std::string version = "0.1.10";
    std::string server_min = "0.1.5";
    std::string zip = "zawartosc";
    std::string served = zip;  // co naprawdę odda GitHub
    int status = 200;
    bool for_server = false;
    std::string padding;  // dopisane obok podpisanego pola
    std::multiset<std::string> asked;
    emu::EmuNet net;

    [[nodiscard]] std::string file() const {
        return "EmuStart-" + std::string(for_server ? "serwer-" : "") + version + "-windows.zip";
    }
    [[nodiscard]] std::string public_hex() const {
        std::vector<std::uint8_t> out(32);
        std::size_t n = out.size();
        REQUIRE(EVP_PKEY_get_raw_public_key(key.get(), out.data(), &n) == 1);
        return es::crypto::to_hex(out);
    }
    [[nodiscard]] std::string document() const {
        es::crypto::Sha256 h;
        h.update(std::span(reinterpret_cast<const std::uint8_t*>(zip.data()), zip.size()));
        const std::string text =
            json::serialize(json::object{{"api", 1},
                                         {"product", for_server ? "es-server" : "es-client"},
                                         {"platform", "windows"},
                                         {"version", version},
                                         {"file", file()},
                                         {"size", zip.size()},
                                         {"sha256", es::crypto::to_hex(h.finalize())},
                                         {"server_min", server_min}});
        const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), &EVP_MD_CTX_free);
        std::vector<std::uint8_t> sig(64);
        std::size_t n = sig.size();
        REQUIRE(EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1);
        REQUIRE(EVP_DigestSign(ctx.get(), sig.data(), &n, reinterpret_cast<const unsigned char*>(text.data()),
                               text.size()) == 1);
        return json::serialize(
            json::object{{"release", text}, {"signature", es::crypto::to_hex(sig)}, {"x", padding}});
    }

    Rig() {
        net.send = [this](const es::net::PublicRequest& r) -> es::net::NetResult<es::net::Response> {
            asked.insert(r.url);
            es::net::Response res;
            res.result(static_cast<unsigned>(status));
            if (r.url.ends_with(".json")) {
                res.body() = document();
            } else {
                json::array assets;
                for (const std::string& n :
                     {std::string("windows.json"), std::string("serwer.json"), file()}) {
                    assets.push_back({{"name", n}, {"browser_download_url", "https://github.com/x/" + n}});
                }
                res.body() = json::serialize(json::object{{"tag_name", "v" + version}, {"assets", assets}});
            }
            return res;
        };
        net.send_to_file = [this](const es::net::PublicRequest& r, const fs::path& f,
                                  std::uint64_t) -> es::net::NetResult<es::net::Response> {
            asked.insert(r.url);
            std::ofstream(f, std::ios::binary) << served;
            es::net::Response res;
            res.result(200);
            return res;
        };
    }
    ~Rig() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    auto run(std::string_view server = "0.1.7") {
        return emu::check_client_release(net, dir, server, public_hex());
    }
    [[nodiscard]] std::string offered() const {
        const auto r = infra::find_client_release(dir, "windows");
        return r ? r->version : std::string{};
    }
    [[nodiscard]] bool downloaded() const { return asked.contains("https://github.com/x/" + file()); }
};

}  // namespace

TEST_CASE("8-2: serwer pobiera nowe wydanie klienta, starszego nie przyjmuje", "[fast][client_release]") {
    Rig r;
    REQUIRE(r.run().has_value());
    CHECK(r.offered() == "0.1.10");
    const fs::path first = r.dir / r.file();
    r.asked.clear();
    REQUIRE(r.run().has_value());  // to samo wydanie: bez pobierania
    CHECK_FALSE(r.downloaded());
    r.version = "0.1.9";
    REQUIRE(r.run().has_value());
    CHECK(r.offered() == "0.1.10");
    r.version = "0.1.11";
    REQUIRE(r.run().has_value());
    CHECK(r.offered() == "0.1.11");
    CHECK_FALSE(fs::exists(first));

    // Zanik prądu albo antywirus: ZIP o dobrym rozmiarze i złej treści, potem brak ZIP-a.
    std::ofstream(r.dir / r.file(), std::ios::binary) << "xxxxxxxxx";
    REQUIRE(r.run().has_value());
    CHECK(fs::exists(r.dir / r.file()));
    {
        std::ifstream in(r.dir / r.file(), std::ios::binary);
        CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == r.zip);
    }
    fs::remove(r.dir / r.file());
    r.version = "0.1.8";
    r.asked.clear();
    REQUIRE(r.run().has_value());
    CHECK_FALSE(r.downloaded());  // starsze wydanie nie wchodzi w miejsce brakującego pliku
}

TEST_CASE("8-2: dopelniony opis z dobrym podpisem nie usuwa dzialajacego wydania", "[fast][client_release]") {
    Rig r;
    REQUIRE(r.run().has_value());
    r.version = "0.1.11";
    r.padding.assign(20000, 'x');
    CHECK_FALSE(r.run().has_value());
    CHECK(r.offered() == "0.1.10");
}

TEST_CASE("8-2: wydanie z obcym podpisem, zlym plikiem albo dla nowszego serwera nie trafia do klientow",
          "[fast][client_release]") {
    Rig r;
    CHECK_FALSE(emu::check_client_release(r.net, r.dir, "0.1.7").has_value());  // podpis nie naszym kluczem
    CHECK_FALSE(r.downloaded());
    r.served = "podmieniona";
    CHECK_FALSE(r.run().has_value());
    CHECK(r.offered().empty());
    r.served = r.zip;
    r.asked.clear();
    CHECK(r.run("0.1.4").has_value());  // to nie błąd: czeka na aktualizację serwera
    CHECK_FALSE(r.downloaded());
    r.server_min.clear();
    CHECK_FALSE(r.run().has_value());
    r.status = 404;  // repozytorium bez wydań
    CHECK(r.run().has_value());
    CHECK(r.offered().empty());
}

TEST_CASE("8-3: nowsza wersja serwera czeka na zgode, starsza i obca nie", "[fast][client_release]") {
    Rig r;
    r.for_server = true;
    const auto check = [&](std::string_view mine) {
        return emu::check_server_release(r.net, r.dir, mine, r.public_hex());
    };
    const auto waiting = [&](std::string_view mine) {
        const auto w = emu::waiting_server_release(r.dir, mine, r.public_hex());
        return w ? w->version : std::string{};
    };
    REQUIRE(check("0.1.10").has_value());  // ta sama wersja: nic do pobrania
    CHECK_FALSE(r.downloaded());
    REQUIRE(check("0.1.9").has_value());
    CHECK(waiting("0.1.9") == "0.1.10");
    // Paczka położona ręcznie, nowsza niż wydanie w sieci: codzienne sprawdzenie jej nie kasuje.
    const auto published = r.version;
    r.version = "0.1.8";
    REQUIRE(check("0.1.9").has_value());
    CHECK(waiting("0.1.9") == "0.1.10");
    r.version = published;
    CHECK(waiting("0.1.10").empty());                                      // już zainstalowana
    CHECK_FALSE(emu::waiting_server_release(r.dir, "0.1.9").has_value());  // podpis nie naszym kluczem

    std::ofstream(r.dir / r.file(), std::ios::binary) << "xxxxxxxxx";  // uszkodzona po pobraniu
    const auto broken =
        emu::unpack_server_release(r.dir, r.dir / "new", ES_EXTRACT_EXE, "0.1.9", r.public_hex());
    CHECK_FALSE(broken.has_value());
    CHECK_FALSE(fs::exists(r.dir / "new"));
    CHECK(waiting("0.1.9").empty());

    REQUIRE(check("0.1.9").has_value());
    REQUIRE(check("0.1.10").has_value());  // po instalacji paczka znika
    CHECK_FALSE(fs::exists(r.dir / r.file()));

    r.for_server = false;  // podpisany klient pod nazwą serwera
    CHECK_FALSE(check("0.1.9").has_value());
}
