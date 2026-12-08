// Etap 5a-9: opisy GOG (ADR 0012) — GogApi::description / description_v2, próba na żywo formatu odwołań
// „Product Description N” na posiadanych grach (tylko liczby i id, bez treści opisów).
#include "fake_gog.hpp"

#include "es/srv/domain/description.hpp"
#include "es/srv/gog/gog_api.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cctype>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <map>
#include <optional>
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
    std::map<std::string, std::string> bodies;  // adres → surowa odpowiedź (szukanie we wszystkich polach)
    GogTransport transport = [&](const es::net::PublicRequest& r) {
        auto res = http.send(r);
        if (res) {
            bodies[r.url] = res->body();
        }
        return res;
    };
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

    // Surowa odpowiedź: każde wystąpienie „product description/feature” z fragmentem otoczenia.
    const auto scan_raw = [&](const std::string& pid, const std::string& label, const std::string& u) {
        const auto it = bodies.find(u);
        if (it == bodies.end()) {
            std::cout << "gra " << pid << ", " << label << ": brak odpowiedzi\n";
            return 0;
        }
        std::string low = it->second;
        for (char& c : low) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        int hits = 0;
        for (const char* needle :
             {"product description", "product feature", "product_description", "product_feature"}) {
            for (auto at = low.find(needle); at != std::string::npos; at = low.find(needle, at + 1)) {
                const auto b = at < 80 ? 0 : at - 80;
                std::string ctx = it->second.substr(b, 200);
                for (char& c : ctx) {
                    if (static_cast<unsigned char>(c) < 0x20) {
                        c = ' ';
                    }
                }
                std::cout << "gra " << pid << ", " << label << ": ..." << ctx << "...\n";
                ++hits;
            }
        }
        return hits;
    };
    if (const char* list = std::getenv("ES_GOG_DESC_PIDS")) {  // NOLINT(concurrency-mt-unsafe)
        std::string rest = list;
        while (!rest.empty()) {
            const auto comma = rest.find(',');
            const std::string pid = rest.substr(0, comma);
            rest = comma == std::string::npos ? "" : rest.substr(comma + 1);
            for (const char* loc : {"en-US", "pl-PL"}) {
                const std::string l = loc;
                auto v1 = api.description(pid, loc);
                const auto v1_url = "https://api.gog.com/products/" + pid + "?expand=description&locale=" + l;
                const auto v1_hits = scan_raw(pid, "v1 " + l, v1_url);
                auto v2 = api.description_v2(pid, loc);
                const auto v2_url = "https://api.gog.com/v2/games/" + pid + "?locale=" + l;
                const auto v2_hits = scan_raw(pid, "v2 " + l, v2_url);
                std::cout << "gra " << pid << " " << l << ": v1 "
                          << (!v1                ? "blad"
                              : !v1->has_value() ? "404"
                                                 : "200")
                          << " (" << bodies[v1_url].size() << " B, trafien " << v1_hits << "), v2 "
                          << (!v2                ? "blad"
                              : !v2->has_value() ? "404/brak pola"
                                                 : "200")
                          << " (" << bodies[v2_url].size() << " B, trafien " << v2_hits << ")\n";
            }
        }
        return;
    }

    auto owned = api.owned();
    REQUIRE(owned.has_value());
    std::size_t from = 0;
    std::size_t limit = owned->size();
    if (const char* f = std::getenv("ES_GOG_DESC_FROM")) {  // NOLINT(concurrency-mt-unsafe)
        from = std::stoul(f);
    }
    if (const char* l = std::getenv("ES_GOG_DESC_LIMIT")) {  // NOLINT(concurrency-mt-unsafe)
        limit = std::stoul(l);
    }
    const auto lower = [](std::string t) {
        for (char& c : t) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return t;
    };
    std::map<std::string, int> n;
    std::map<std::size_t, int> digits;
    std::vector<std::pair<std::string, std::string>> refs;  // (gra, odwołanie)
    std::size_t checked = 0;
    for (std::size_t i = from; i < owned->size() && checked < limit; ++i, ++checked) {
        const std::string& pid = (*owned)[i];
        std::optional<std::string> en_full;
        for (const char* loc : {"en-US", "pl-PL"}) {
            auto r = api.description(pid, loc);
            REQUIRE(r.has_value());
            if (!r->has_value()) {
                ++n[std::string(loc) + ": 404"];
                break;
            }
            const auto& d = **r;
            ++n[std::string(loc) + ": gry"];
            if (!d.full) {
                ++n[std::string(loc) + ": full pusty"];
            }
            const std::pair<const char*, const std::optional<std::string>*> fields[] = {
                {"lead", &d.lead}, {"full", &d.full}, {"whats_cool", &d.whats_cool}};
            for (const auto& [name, text] : fields) {
                if (!*text) {
                    continue;
                }
                const std::string low = lower(**text);
                const bool mention = low.find("product description") != std::string::npos ||
                                     low.find("product_") != std::string::npos ||
                                     low.find("product feature") != std::string::npos;
                const auto whole = es::srv::domain::find_reference(**text);
                const auto blocks = es::srv::domain::sanitize_description(**text);
                const auto in_block = whole ? whole : es::srv::domain::find_reference(blocks);
                if (!mention && !in_block) {
                    continue;
                }
                std::cout << "trafienie: gra " << pid << ", " << loc << ", pole " << name << ", "
                          << (whole      ? "cale pole"
                              : in_block ? "jeden blok"
                                         : "tekst poza regula ADR")
                          << ", blokow " << blocks.size() << "\n";
                ++n[std::string("trafienia ") + name];
                if (in_block) {
                    ++digits[in_block->product_id.size()];
                    refs.emplace_back(pid, in_block->product_id);
                }
            }
            if (std::string(loc) == "en-US") {
                en_full = d.full;
            } else if (d.full && en_full) {
                ++n[*d.full == *en_full ? "full pl = en" : "full pl rozny od en"];
            }
        }
    }
    std::cout << "sprawdzono " << checked << " od " << from << " z " << owned->size() << " posiadanych\n";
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
    CHECK(checked > 0);
}
