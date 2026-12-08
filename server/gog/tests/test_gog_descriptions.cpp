// Etap 5a-9: opisy GOG (ADR 0012) — GogApi::description / description_v2, próba na żywo formatu odwołań
// „Product Description N” na posiadanych grach (tylko liczby i id, bez treści opisów).
#include "fake_gog.hpp"

#include "es/srv/domain/description.hpp"
#include "es/srv/gog/gog_api.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <map>
#include <string>

using namespace es_gog_test;

namespace {

const std::string kDescUrl = "https://api.gog.com/products/10?expand=description&locale=en-US";
const std::string kV2Url = "https://api.gog.com/v2/games/10?locale=pl-PL";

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

}  // namespace

TEST_CASE("GogApi description: pola opisu, 404, v2 i odrzucane dane", "[fast][gog][descriptions]") {
    Fixture f;
    f.login();
    SECTION("pola lead, full, whats_cool; nowe linie dozwolone") {
        f.gog.pages[kDescUrl] =
            R"({"description":{"lead":"<b>Lead</b>","full":"<p>A</p>\n<p>B</p>","whats_cool_about_it":null}})";
        auto r = f.api.description("10", "en-US");
        REQUIRE(r.has_value());
        REQUIRE(r->has_value());
        CHECK((*r)->lead == "<b>Lead</b>");
        CHECK((*r)->full == "<p>A</p>\n<p>B</p>");
        CHECK_FALSE((*r)->whats_cool.has_value());
    }
    SECTION("404 → nullopt, inny status → błąd") {
        CHECK_FALSE(f.api.description("10", "en-US").value().has_value());
        f.gog.queued[kDescUrl].push_back(reply(500, ""));
        CHECK(f.api.description("10", "en-US").error() == es::api::ErrorCode::upstream_unavailable);
    }
    SECTION("znak sterujący w opisie: pole pominięte") {
        f.gog.pages[kDescUrl] = "{\"description\":{\"full\":\"a\\u0001b\"}}";
        CHECK_FALSE(f.api.description("10", "en-US").value()->full.has_value());
    }
    SECTION("v2: pole description") {
        f.gog.pages[kV2Url] = R"({"description":"<p>opis</p>"})";
        CHECK(f.api.description_v2("10", "pl-PL").value() == "<p>opis</p>");
    }
    SECTION("zły identyfikator albo język: bez żądania") {
        const std::size_t before = f.gog.requests.size();
        CHECK(f.api.description("1a", "en-US").error() == es::api::ErrorCode::validation_failed);
        CHECK(f.api.description("10", "de-DE").error() == es::api::ErrorCode::validation_failed);
        CHECK(f.api.description_v2("10", "en-US&x=1").error() == es::api::ErrorCode::validation_failed);
        CHECK(f.gog.requests.size() == before);
    }
}

TEST_CASE("GogApi [.live]: format odwolan Product Description na posiadanych grach",
          "[.live][gog][descriptions]") {
    const char* url = std::getenv("ES_GOG_REDIRECT_URL");  // NOLINT(concurrency-mt-unsafe)
    REQUIRE(url != nullptr);
    Dir dir{"es_gog_desc_live_"};
    Database db = migrated();
    SecretStore secrets = SecretStore::open(dir.path / "secrets.bin").value();
    es::net::PublicHttpsOptions api_opt;
    api_opt.allowed_hosts = {"auth.gog.com", "embed.gog.com", "api.gog.com"};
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

    auto owned = api.owned();
    REQUIRE(owned.has_value());
    std::size_t limit = 150;
    if (const char* l = std::getenv("ES_GOG_DESC_LIMIT")) {  // NOLINT(concurrency-mt-unsafe)
        limit = std::stoul(l);
    }
    std::map<std::string, int> n;
    std::map<std::size_t, int> digits;
    std::vector<std::pair<std::string, std::string>> refs;  // (gra, odwołanie)
    for (std::size_t i = 0; i < owned->size() && i < limit; ++i) {
        const std::string& pid = (*owned)[i];
        auto en = api.description(pid, "en-US");
        REQUIRE(en.has_value());
        if (!en->has_value()) {
            ++n["404"];
            continue;
        }
        ++n["gry"];
        const auto& d = **en;
        if (!d.full) {
            ++n["full pusty"];
            continue;
        }
        const auto whole = es::srv::domain::find_reference(*d.full);
        const auto blocks = es::srv::domain::sanitize_description(*d.full);
        const auto in_block = es::srv::domain::find_reference(blocks);
        if (d.lead && es::srv::domain::find_reference(*d.lead)) {
            ++n["odwolanie w lead"];
        }
        if (d.whats_cool && es::srv::domain::find_reference(*d.whats_cool)) {
            ++n["odwolanie w whats_cool"];
        }
        if (!whole && !in_block) {
            ++n[d.full->find("Product Description") != std::string::npos ||
                        d.full->find("Product Feature") != std::string::npos
                    ? "tekst 'Product ...' poza regula ADR"
                    : "zwykly opis"];
        } else {
            const auto& ref = whole ? *whole : *in_block;
            ++n[whole ? "odwolanie: cale pole" : "odwolanie: jeden blok"];
            ++n[ref.feature ? "odwolanie Feature" : "odwolanie Description"];
            if (!whole && blocks.size() > 1) {
                ++n["odwolanie obok innej tresci"];
            }
            ++digits[ref.product_id.size()];
            refs.emplace_back(pid, ref.product_id);
        }
        auto pl = api.description(pid, "pl-PL");
        REQUIRE(pl.has_value());
        if (pl->has_value() && (*pl)->full) {
            ++n[*(*pl)->full == *d.full ? "pl = en" : "pl rozny od en"];
        }
    }
    std::cout << "sprawdzono " << std::min(limit, owned->size()) << " z " << owned->size()
              << " posiadanych\n";
    for (const auto& [k, v] : n) {
        std::cout << "  " << k << ": " << v << "\n";
    }
    for (const auto& [k, v] : digits) {
        std::cout << "  cyfr w odwolaniu " << k << ": " << v << "\n";
    }
    // Rozwiązanie: krok 1 ADR (NNNN jako produkt), krok 2 (v2 gry), głębokość łańcucha.
    std::size_t shown = 0;
    for (const auto& [pid, ref] : refs) {
        if (shown++ >= 60) {
            break;
        }
        auto as_product = api.description(ref, "en-US");
        std::string step1 = "blad";
        if (as_product && !as_product->has_value()) {
            step1 = "404";
        } else if (as_product && (*as_product)->full) {
            const auto next = es::srv::domain::find_reference(*(*as_product)->full);
            step1 = next ? "znow odwolanie" : "opis";
        } else if (as_product) {
            step1 = "pusty";
        }
        auto v2 = api.description_v2(pid, "en-US");
        std::string step2 = "blad";
        if (v2 && !v2->has_value()) {
            step2 = "brak";
        } else if (v2) {
            step2 = es::srv::domain::find_reference(**v2) ? "odwolanie" : "opis";
        }
        std::cout << "gra " << pid << " -> " << ref << ": jako produkt " << step1 << ", v2 gry " << step2
                  << (ref == pid ? " (samo do siebie)" : "") << "\n";
    }
    CHECK(n["gry"] > 0);
}
