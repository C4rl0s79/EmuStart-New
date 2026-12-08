// Etap 5a-8: extras GOG — lista `bonus_content` i `downlink` (GogApi), próba na żywo hostów CDN extras.
#include "fake_gog.hpp"

#include "es/srv/gog/gog_api.hpp"

#include <boost/json.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <iostream>
#include <map>

using namespace es_gog_test;
namespace json = boost::json;

namespace {

const std::string kExtrasUrl = "https://api.gog.com/products/10?expand=downloads";
const std::string kLink = "https://api.gog.com/products/10/downlink/product_extra/111";

struct Fixture {
    Dir dir;
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    FakeGog gog;
    GogTransport transport = [this](const es::net::PublicRequest& r) { return gog(r); };
    GogAuth auth{db, secrets, transport, [] { return 100 * kDay; }};
    GogApi api{auth, transport};
    void login() {
        const auto s = auth.start();
        REQUIRE(s.has_value());
        REQUIRE(auth.finish({s->login_id, std::nullopt, std::string("kod")}, kActor).has_value());
    }
};

std::string extras_page(const std::string& link) {
    json::object file{{"id", "en1"}, {"size", 2048}, {"downlink", link}};
    json::object ex{{"id", 111}, {"name", "Manual"}, {"type", "manuals"}, {"files", json::array{file}}};
    return json::serialize(json::object{{"downloads", json::object{{"bonus_content", json::array{ex}}}}});
}

}  // namespace

TEST_CASE("GogApi extras: bonus_content, downlink i odrzucane adresy", "[fast][gog][extras]") {
    Fixture f;
    f.login();
    SECTION("lista extras") {
        f.gog.pages[kExtrasUrl] = extras_page(kLink);
        auto r = f.api.extras("10");
        REQUIRE(r.has_value());
        REQUIRE(r->size() == 1);
        CHECK((*r)[0].id == "111");
        CHECK((*r)[0].type == "manuals");
        CHECK((*r)[0].size == 2048);
        REQUIRE((*r)[0].files.size() == 1);
        CHECK((*r)[0].files[0].downlink == kLink);
    }
    SECTION("brak produktu i brak extras: pusta lista") {
        CHECK(f.api.extras("10").value().empty());
        f.gog.pages[kExtrasUrl] = R"({"downloads":{"bonus_content":[]}})";
        CHECK(f.api.extras("10").value().empty());
    }
    SECTION("downlink spoza produktu albo z .. odrzucony") {
        f.gog.pages[kExtrasUrl] = extras_page("https://api.gog.com/products/20/downlink/product_extra/111");
        CHECK_FALSE(f.api.extras("10").has_value());
        f.gog.pages[kExtrasUrl] = extras_page("https://api.gog.com/products/10/downlink/../../users");
        CHECK_FALSE(f.api.extras("10").has_value());
        f.gog.pages[kExtrasUrl] = extras_page("http://api.gog.com/products/10/downlink/product_extra/111");
        CHECK_FALSE(f.api.extras("10").has_value());
    }
    SECTION("downlink: adres CDN i opcjonalny XML") {
        f.gog.pages[kLink] = R"({"downlink":"https://cdn.example/x.pdf?t=1","checksum":""})";
        auto d = f.api.downlink(kLink);
        REQUIRE(d.has_value());
        CHECK(d->url == "https://cdn.example/x.pdf?t=1");
        CHECK_FALSE(d->checksum.has_value());
        f.gog.pages[kLink] =
            R"({"downlink":"https://cdn.example/x.pdf","checksum":"https://cdn.example/x.xml"})";
        CHECK(f.api.downlink(kLink).value().checksum ==
              std::optional<std::string>("https://cdn.example/x.xml"));
        f.gog.pages[kLink] = R"({"downlink":"http://cdn.example/x.pdf"})";
        CHECK_FALSE(f.api.downlink(kLink).has_value());
        CHECK(f.api.downlink("https://evil.example/products/10/downlink/x").error() ==
              es::api::ErrorCode::validation_failed);
    }
}

namespace {

std::string host_of(const std::string& url) {
    const auto start = url.find("://") + 3;
    return url.substr(start, url.find_first_of("/?#", start) - start);
}

}  // namespace

// Ręcznie: hosty CDN extras (adresy z podpisem nie są wypisywane), XML sumy i odpowiedź na Range.
TEST_CASE("GogApi [.live]: extras z prawdziwego GOG, hosty downlink", "[.live][gog][extras]") {
    const char* url = std::getenv("ES_GOG_REDIRECT_URL");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(url != nullptr);
    Dir dir{"es_gog_extras_live_"};
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    es::net::PublicHttpsOptions api_opt;
    api_opt.allowed_hosts = {"auth.gog.com", "embed.gog.com", "api.gog.com", "content-system.gog.com"};
    api_opt.min_interval = std::chrono::milliseconds{1000};
    es::net::PublicHttpsClient http(std::move(api_opt));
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

    std::vector<std::string> pids;
    if (const char* pid = std::getenv("ES_GOG_EXTRAS_PID")) {  // NOLINT(concurrency-mt-unsafe)
        pids.emplace_back(pid);
    } else {
        auto owned = api.owned();
        REQUIRE(owned.has_value());
        pids = *owned;
    }
    std::vector<GogExtra> extras;
    std::string pid;
    for (std::size_t i = 0; i < pids.size() && i < 40 && extras.empty(); ++i) {
        auto r = api.extras(pids[i]);
        REQUIRE(r.has_value());
        if (!r->empty()) {
            extras = std::move(*r);
            pid = pids[i];
        }
    }
    REQUIRE_FALSE(extras.empty());
    std::map<std::string, int> types;
    std::size_t files = 0;
    for (const GogExtra& e : extras) {
        ++types[e.type];
        files += e.files.size();
    }
    std::cout << "gra " << pid << ": extras " << extras.size() << ", plikow " << files << '\n';
    for (const auto& [t, n] : types) {
        std::cout << "  typ '" << t << "': " << n << '\n';
    }
    std::vector<std::string> hosts;
    int checked = 0;
    for (const GogExtra& e : extras) {
        for (const GogExtraFile& f : e.files) {
            if (checked == 3) {
                break;
            }
            ++checked;
            auto d = api.downlink(f.downlink);
            REQUIRE(d.has_value());
            std::cout << "plik " << checked << " (" << e.type << ", " << f.size << " B): CDN "
                      << host_of(d->url) << ", XML "
                      << (d->checksum ? host_of(*d->checksum) : std::string("brak")) << '\n';
            es::net::PublicHttpsOptions cdn_opt;
            cdn_opt.allowed_hosts = {host_of(d->url)};
            if (d->checksum) {
                cdn_opt.allowed_hosts.push_back(host_of(*d->checksum));
            }
            cdn_opt.max_redirects = 0;  // przekierowanie wypisane jako host docelowy
            es::net::PublicHttpsClient cdn(std::move(cdn_opt));
            const auto where = [](const es::net::Response& x) {
                const auto loc = x.find(boost::beast::http::field::location);
                return loc == x.end() ? std::string()
                                      : ", przekierowanie na " + host_of(std::string(loc->value()));
            };
            if (d->checksum) {
                auto x = cdn.send({boost::beast::http::verb::get, *d->checksum, {}, {}, {}});
                if (x) {
                    std::cout << "  XML: status " << x->result_int() << ", md5 "
                              << (x->body().find("md5=\"") != std::string::npos ? "jest" : "brak")
                              << where(*x) << '\n';
                } else {
                    std::cout << "  XML: blad sieci\n";
                }
            }
            auto r = cdn.send({boost::beast::http::verb::get, d->url, {{"Range", "bytes=0-0"}}, {}, {}});
            if (r) {
                std::cout << "  Range 0-0: status " << r->result_int() << ", Content-Range "
                          << (r->find(boost::beast::http::field::content_range) != r->end() ? "jest" : "brak")
                          << where(*r) << '\n';
            } else {
                std::cout << "  Range 0-0: blad sieci\n";
            }
        }
    }
    CHECK(checked > 0);

    // Najmniejszy plik: nazwa z adresu CDN (ostatni segment ścieżki, bez zapytania z podpisem) i pełne
    // pobranie zakresami po 16 MiB jak w GogIngest; rozmiar z Content-Range porównany z zaokrąglonym z API.
    const GogExtraFile* smallest = nullptr;
    for (const GogExtra& e : extras) {
        for (const GogExtraFile& f : e.files) {
            if (smallest == nullptr || f.size < smallest->size) {
                smallest = &f;
            }
        }
    }
    REQUIRE(smallest != nullptr);
    auto d = api.downlink(smallest->downlink);
    REQUIRE(d.has_value());
    const std::string path = d->url.substr(0, d->url.find_first_of("?#", 8));
    std::cout << "najmniejszy: nazwa w adresie '" << path.substr(path.rfind('/') + 1) << "', API "
              << smallest->size << " B\n";
    es::net::PublicHttpsOptions full_opt;
    full_opt.allowed_hosts = {"cdn.gog.com", "gog-cdn-fastly.gog.com", "gog-cdn.gcdn.co"};  // jak serwer
    full_opt.max_response_bytes = std::size_t{64} << 20U;
    es::net::PublicHttpsClient full(std::move(full_opt));
    std::uint64_t at = 0;
    std::uint64_t total = 1;
    int pieces = 0;
    while (at < total) {
        const std::uint64_t piece = std::uint64_t{16} << 20U;
        auto r = full.send({boost::beast::http::verb::get,
                            d->url,
                            {{"Range", "bytes=" + std::to_string(at) + "-" + std::to_string(at + piece - 1)}},
                            {},
                            {}});
        REQUIRE(r.has_value());
        REQUIRE(r->result_int() == 206);
        const std::string cr(r->find(boost::beast::http::field::content_range)->value());
        total = std::stoull(cr.substr(cr.find('/') + 1));
        at += r->body().size();
        ++pieces;
    }
    std::cout << "pobrano " << at << " B w " << pieces << " zapytaniach (Content-Range " << total << ")\n";
    CHECK(at == total);
}
