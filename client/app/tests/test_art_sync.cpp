// 7-5: ArtSync przeciw prawdziwemu es-server; dostawca, pliki i dekoder zastąpione.
#include "server_fixture.hpp"

#include "es/cli/app/art_sync.hpp"
#include "es/cli/app/library_sync.hpp"
#include "es/cli/infra/client_db.hpp"
#include "es/srv/infra/library_store.hpp"

#include <atomic>
#include <fstream>
#include <latch>
#include <thread>

using namespace es::cli;
using namespace es_cli_test;
namespace srv = es::srv;
namespace api = es::api;
namespace imgdec = es::imgdec;

namespace {

constexpr std::int64_t kNow = 1'800'000'000'000;
constexpr std::int64_t kDay = 24LL * 3600 * 1000;

struct Rig {
    Fixture f;
    app::Session session{enrolled(f), quick()};
    std::filesystem::path images = f.dir.path / "images";
    std::int64_t now = kNow;
    std::atomic<int> identified = 0;
    std::atomic<int> listed = 0;
    std::atomic<int> files = 0;
    std::atomic<int> with_headers = 0;
    std::size_t parallel = 1;
    std::function<void()> meet;  // w trakcie zapytania
    bool with_logo = false;
    bool foreign_logo = false;  // pierwsze logo innym alfabetem
    unsigned file_status = 200;
    std::optional<imgdec::MediaErrc> decode_error;
    std::string down;             // pliki spod tego adresu: serwis prosi o przerwę
    app::ArtSync::Pauses pauses;  // z poprzedniej rundy
    std::string no_key;           // pliki spod tego adresu wymagają klucza
    std::optional<app::ArtFail> fail;
    bool second_provider = false;  // zna obie gry, nie zna limitów
    bool second_slow = false;      // ma te same grafiki co pierwszy, ale z odstępem
    bool second_empty = false;     // nie ma żadnego z szukanych rodzajów

    Rig() {
        es::db::Database sdb = open_server_db(f);
        srv::infra::LibraryStore lib(sdb);
        for (const auto& [title, id] : {std::pair{"Alfa", "1"}, std::pair{"Beta", "2"}}) {
            srv::domain::Game g;
            g.title = title;
            g.sort_title = title;
            REQUIRE(lib.save_game(g, id).has_value());
        }
    }

    es::db::Database client(const std::string& name) {
        auto db = infra::open_client_db(f.dir.path / name).value();
        infra::LibraryCache cache(db);
        REQUIRE(app::LibrarySync(session, cache).sync().has_value());
        return db;
    }

    // Zna tylko „Alfa”: ma okładkę i tło, nie ma logo.
    app::ArtSync sync(es::db::Database& db, bool with_provider = true) {
        app::ArtSync::Options o;
        if (with_provider) {
            app::ArtProviderClient p;
            p.identify =
                [this](const app::ArtGame& g) -> std::expected<std::optional<std::string>, app::ArtFail> {
                ++identified;
                if (meet) {
                    meet();
                }
                if (fail) {
                    return std::unexpected(*fail);
                }
                return g.title == "Alfa" ? std::optional<std::string>("a") : std::nullopt;
            };
            p.art = [this](const std::string&,
                           const app::ArtAsk& ask) -> std::expected<app::ArtPage, app::ArtFail> {
                const api::MediaKind k = ask.kind;
                ++listed;
                if (k == api::MediaKind::logo && foreign_logo) {
                    return app::ArtPage{{{.ref = "obce.png", .latin = false}, {.ref = "logo.png"}}, false};
                }
                return k == api::MediaKind::logo && !with_logo
                           ? app::ArtPage{}
                           : app::ArtPage{{{.ref = std::string(api::to_string(k)) + ".png"}}, false};
            };
            if (second_provider) {
                app::ArtProviderClient other = p;
                other.provider = api::ArtProvider::libretro;
                other.identify = [this](const app::ArtGame&) {
                    ++identified;
                    return std::expected<std::optional<std::string>, app::ArtFail>(std::nullopt);
                };
                if (second_empty) {
                    other.kinds.clear();
                }
                if (second_slow) {
                    other.interval = std::chrono::milliseconds(1);
                    other.extra = true;
                    other.identify = p.identify;
                }
                o.providers.push_back(std::move(other));
            }
            o.providers.push_back(std::move(p));
        }
        o.download = [this](const net::PublicRequest& q) -> net::NetResult<net::Response> {
            ++files;
            with_headers += q.headers.empty() ? 0 : 1;
            net::Response res;
            res.result(!no_key.empty() && q.url.starts_with(no_key) ? 401U
                       : !down.empty() && q.url.starts_with(down)   ? 429U
                                                                    : file_status);
            res.body() = q.url;
            return res;
        };
        o.decode = [this](std::span<const std::uint8_t> in,
                          const imgdec::DecodeRequest&) -> imgdec::MediaResult<imgdec::ReencodedImage> {
            if (decode_error) {
                return std::unexpected(imgdec::MediaError{*decode_error, "proba"});
            }
            imgdec::ReencodedImage img;
            img.variants.push_back({api::MediaVariant::orig, {in.begin(), in.end()}});
            return img;
        };
        o.now = [this] { return now; };
        o.searches = o.downloads = parallel;
        o.pauses = pauses;
        return {session, db, images, std::move(o)};
    }
};

// Kroki do końca; zwraca ostatni postęp z przerwą albo końcem.
app::ArtSync::Progress drain(app::ArtSync& s) {
    for (int i = 0; i < 1000; ++i) {
        const auto p = s.next();
        REQUIRE_OK(p);
        if (p->done || p->wait.count() > 0) {
            return *p;
        }
    }
    CHECK(false);  // ArtSync nie kończy pracy
    return {};
}

}  // namespace

TEST_CASE("7-5: brakujace grafiki znalezione, pobrane i widoczne dla drugiego komputera",
          "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    CHECK(r.identified == 2);
    CHECK(r.listed == 3);
    CHECK(r.files == 2);
    CHECK(r.with_headers == 0);
    const auto covers = app::ArtSync::pictures(db, api::MediaKind::cover).value();
    REQUIRE(covers.size() == 1);
    CHECK_FALSE(covers.at("gog:1").manual);
    CHECK(std::filesystem::exists(r.images / covers.at("gog:1").sha256));
    CHECK(app::ArtSync::pictures(db, api::MediaKind::logo).value().empty());

    // Drugi przebieg: nic nie pyta ani nie pobiera; po 30 dniach pyta o brakujące znowu.
    auto again = r.sync(db);
    CHECK_FALSE(again.begin().value());
    CHECK(again.total() == 2);  // 7-20: sprawdzone gry zostają w liczniku
    CHECK(again.position() == 2);
    CHECK(r.identified == 2);
    CHECK(r.files == 2);
    r.now += 31 * kDay;
    auto later = r.sync(db);
    REQUIRE(later.begin().value());
    CHECK(drain(later).done);
    CHECK(r.identified == 4);

    // Drugi komputer bez klucza dostaje wybór z serwera i pobiera same pliki.
    auto other = r.client("b.sqlite");
    r.images = r.f.dir.path / "images-b";
    auto second = r.sync(other, false);
    REQUIRE(second.begin().value());
    CHECK(drain(second).done);
    CHECK(app::ArtSync::pictures(other, api::MediaKind::cover).value().at("gog:1").sha256 ==
          covers.at("gog:1").sha256);
    CHECK(r.files == 4);

    // Niedostępny katalog nie kasuje indeksu. Usunięty wraca, a pliki pobierają się ponownie (8-63).
    std::filesystem::remove_all(r.images);
    std::ofstream(r.images) << "plik zamiast katalogu";
    auto unavailable = r.sync(other, false);
    CHECK_FALSE(unavailable.begin().has_value());
    CHECK(app::ArtSync::pictures(other, api::MediaKind::cover).value().contains("gog:1"));
    std::filesystem::remove(r.images);
    auto repair = r.sync(other, false);
    REQUIRE(repair.begin().value());
    CHECK(drain(repair).done);
    CHECK(r.files == 6);
}

TEST_CASE("7-5: limit czeka i wznawia, odrzucony klucz i awaria koncza bez zapamietania braku",
          "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    using Why = app::ArtFail::Why;
    r.fail = app::ArtFail{Why::limited, std::chrono::seconds(90)};
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).wait == std::chrono::seconds(90));
    r.fail.reset();
    CHECK(drain(sync).done);  // ta sama gra jeszcze raz, nic nie pominięte
    CHECK(app::ArtSync::pictures(db, api::MediaKind::cover).value().size() == 1);

    auto fresh = r.client("c.sqlite");
    REQUIRE(fresh.execute("INSERT INTO meta(key, value) VALUES('art_rev', '1000000')").has_value());
    for (const auto why : {Why::rejected, Why::unavailable}) {
        r.fail = app::ArtFail{why, {}};
        auto broken = r.sync(fresh);
        REQUIRE(broken.begin().value());
        const auto first = [&] {
            for (;;) {
                const auto p = broken.next().value();
                if (p.done || p.rejected) {
                    return p;
                }
            }
        }();
        CHECK(first.rejected.has_value() == (why == Why::rejected));
        CHECK(drain(broken).done);
    }
    // Odrzucony klucz nic nie zapamiętuje; awaria odkłada na dzień tylko grę, na której wystąpiła.
    CHECK(fresh.query_text("SELECT count(*) FROM art_search").value() == "1");
}

TEST_CASE("7-5: awaria serwera plikow konczy runde, a pliki przychodza w nastepnej",
          "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    r.file_status = 503;
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    CHECK(r.files == 1);
    r.file_status = 200;
    auto next = r.sync(db);
    REQUIRE(next.begin().value());
    CHECK(drain(next).done);
    CHECK(app::ArtSync::pictures(db, api::MediaKind::cover).value().size() == 1);
}

TEST_CASE("A1-2: niedzialajacy dekoder to nie brak grafiki, a zly obraz tak", "[fast][client][media]") {
    for (const auto why : {imgdec::MediaErrc::io_error, imgdec::MediaErrc::invalid}) {
        Rig r;
        auto db = r.client("a.sqlite");
        r.decode_error = why;
        auto sync = r.sync(db);
        REQUIRE(sync.begin().value());
        CHECK(drain(sync).done);
        r.decode_error.reset();
        auto next = r.sync(db);
        const bool again = next.begin().value();
        if (again) {
            CHECK(drain(next).done);
        }
        const auto found = app::ArtSync::pictures(db, api::MediaKind::cover).value().size();
        CHECK(found == (why == imgdec::MediaErrc::io_error ? 1U : 0U));
    }
}

TEST_CASE("7-35: gry szukane rownolegle, limit wspolny dla zapytan w toku", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    r.parallel = 4;
    std::latch both(2);
    r.meet = [&] {  // szukane po kolei nie spotkałyby się nigdy
        both.count_down();
        for (int i = 0; i < 1000 && !both.try_wait(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    };
    r.fail = app::ArtFail{app::ArtFail::Why::limited, std::chrono::seconds(90)};
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).wait == std::chrono::seconds(90));
    CHECK(both.try_wait());
    CHECK(r.identified == 2);
    r.meet = nullptr;
    r.fail.reset();
    CHECK(drain(sync).done);  // jedna przerwa, obie gry sprawdzone
    CHECK(sync.position() == sync.total());
    CHECK(r.files == 2);
    CHECK(app::ArtSync::pictures(db, api::MediaKind::cover).value().size() == 1);
}

TEST_CASE("7-36: limit jednego serwisu nie zatrzymuje drugiego", "[fast][client][media]") {
    Rig r;
    {
        es::db::Database sdb = open_server_db(r.f);
        srv::infra::LibraryStore lib(sdb);
        for (int i = 3; i <= 40; ++i) {
            srv::domain::Game g;
            g.title = g.sort_title = "Gra " + std::to_string(i);
            REQUIRE(lib.save_game(g, std::to_string(i)).has_value());
        }
    }
    auto db = r.client("a.sqlite");
    r.second_provider = true;
    r.fail = app::ArtFail{app::ArtFail::Why::limited, std::chrono::seconds(90)};
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).wait == std::chrono::seconds(90));
    CHECK(r.identified == 41);  // drugi serwis sprawdził wszystkie gry, zanim praca stanęła
    CHECK(db.query_text("SELECT count(*) FROM art_search").value() == "40");
    r.fail.reset();
    CHECK(drain(sync).done);
    CHECK(sync.position() == sync.total());
}

TEST_CASE("8-81: przerwa serwisu przechodzi do nastepnej rundy, a pozostale sprawdzaja nowe gry",
          "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    r.second_provider = true;
    r.fail = app::ArtFail{app::ArtFail::Why::limited, std::chrono::seconds(90)};
    auto first = r.sync(db);
    REQUIRE(first.begin().value());
    CHECK(drain(first).wait.count() > 0);
    REQUIRE(first.pauses().size() == 1);
    r.pauses = first.pauses();

    REQUIRE(db.execute("INSERT INTO library(game_id, title, sort_title, source, rev) "
                       "VALUES('gog:3', 'Gamma', 'gamma', 'gog', 1)")
                .has_value());
    r.identified = 0;
    auto next = r.sync(db);
    REQUIRE(next.begin().value());
    const auto wait = drain(next).wait;
    CHECK(wait > std::chrono::seconds(60));
    CHECK(wait <= std::chrono::seconds(90));
    CHECK(r.identified == 1);  // nowa gra w drugim serwisie; wstrzymany nie dostał pytania
}

TEST_CASE("8-82: z dwoch przerw jednego serwisu zostaje dluzsza", "[fast][client][media]") {
    const auto t = std::chrono::steady_clock::now();
    const std::chrono::seconds s(1);
    app::ArtSync::Pauses known{{api::ArtProvider::igdb, t + 9 * s}, {api::ArtProvider::libretro, t + s}};
    app::ArtSync::keep_later(known, {{api::ArtProvider::igdb, t + s},
                                     {api::ArtProvider::libretro, t + 5 * s},
                                     {api::ArtProvider::steamgriddb, t + 2 * s}});
    CHECK(known == app::ArtSync::Pauses{{api::ArtProvider::igdb, t + 9 * s},
                                        {api::ArtProvider::libretro, t + 5 * s},
                                        {api::ArtProvider::steamgriddb, t + 2 * s}});
}

TEST_CASE("8-81: przerwa serwisu plikow odklada tylko jego pliki", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    const auto add = [&](const std::string& target, api::ArtProvider p, const std::string& ref) {
        REQUIRE(app::ArtSync::choose(r.session, db, {target, api::MediaKind::cover, false, p, ref, true})
                    .has_value());
    };
    add("gog:1", api::ArtProvider::iidb, "a.png");
    add("gog:2", api::ArtProvider::steamgriddb, "b.png");
    REQUIRE(app::art_url(api::ArtProvider::iidb, "a.png").has_value());
    r.down = *app::art_url(api::ArtProvider::iidb, "a.png");
    auto sync = r.sync(db, false);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    CHECK(r.files == 2);
    const auto got = app::ArtSync::pictures(db, api::MediaKind::cover).value();
    CHECK(got.contains("gog:2"));
    CHECK_FALSE(got.contains("gog:1"));
}

TEST_CASE("7-38: gra wskazana przez gracza wazniejsza niz szukanie po tytule", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    CHECK_FALSE(app::ArtSync::pictures(db, api::MediaKind::cover).value().contains("gog:2"));
    CHECK(r.identified == 2);

    const app::ArtSync::Match match{"b", "Inna nazwa"};
    REQUIRE(app::ArtSync::remember(db, "gog:2", api::ArtProvider::steamgriddb, match).has_value());
    CHECK(app::ArtSync::matches(db).value() ==
          app::ArtSync::Matches{{{"gog:2", api::ArtProvider::steamgriddb}, match}});
    REQUIRE(sync.begin().value());  // od razu, nie po 30 dniach
    CHECK(drain(sync).done);
    CHECK(app::ArtSync::pictures(db, api::MediaKind::cover).value().contains("gog:2"));
    CHECK(r.identified == 2);
    REQUIRE(app::ArtSync::remember(db, "gog:2", api::ArtProvider::steamgriddb, {}).has_value());
    CHECK(app::ArtSync::matches(db).value().empty());
}

TEST_CASE("7-37: wolny serwis pytany po szybkich", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    r.second_provider = r.second_slow = true;  // wolny jest pierwszy na liście
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    // 7-41: gry policzone przed serwisem dodatkowym, a on ma własny licznik. 7-42: gra z okładką już tam nie
    // idzie.
    bool extras = false;
    for (int i = 0; i < 1000; ++i) {
        const auto p = sync.next();
        REQUIRE_OK(p);
        CHECK(sync.position() <= sync.total());
        extras = extras || (sync.extras() && sync.total() == 1);
        if (p->done) {
            break;
        }
    }
    CHECK(extras);
    CHECK_FALSE(sync.extras());
    CHECK(sync.position() == sync.total());
    CHECK(db.query_text("SELECT group_concat(DISTINCT provider) FROM art_choice").value() == "steamgriddb");
    CHECK(db.query_text("SELECT count(DISTINCT provider) FROM art_search").value() ==
          "2");  // o brakujące pyta też wolny
}

TEST_CASE("7-43: serwis bez szukanych rodzajow nie jest pytany", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    r.second_provider = r.second_empty = true;
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    CHECK(r.identified == 2);  // tylko drugi serwis, raz na grę
    CHECK(db.query_text("SELECT group_concat(DISTINCT provider) FROM art_search").value() == "steamgriddb");
}

TEST_CASE("7-44: automat pomija logo innym alfabetem", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    r.foreign_logo = true;
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    CHECK(db.query_text("SELECT group_concat(ref) FROM art_choice WHERE kind = 'logo'").value() ==
          "logo.png");
    // Migracja 12 usuwa tylko automatyczne logo tego serwisu, razem z pamięcią o pytaniu.
    REQUIRE(db.execute("INSERT INTO art_choice(target, kind, animated, manual, provider, ref) "
                       "VALUES('x', 'logo', 0, 1, 'steamgriddb', 'reczne.png')")
                .has_value());
    REQUIRE(db.execute("DROP TABLE setting_pending").has_value());
    for (const auto sql : {es::db::Sql("DROP VIEW local_bindings"), es::db::Sql("DROP TABLE rom_origins"),
                           es::db::Sql("DROP TABLE runtime_intent"), es::db::Sql("DROP TABLE steam_store"),
                           es::db::Sql("ALTER TABLE art_choice DROP COLUMN displayed_sha256"),
                           es::db::Sql("ALTER TABLE library DROP COLUMN developer"),
                           es::db::Sql("ALTER TABLE library DROP COLUMN regions_json"),
                           es::db::Sql("ALTER TABLE library DROP COLUMN size")}) {
        REQUIRE(db.execute(sql).has_value());
    }
    REQUIRE(db.execute("DROP TABLE accounts").has_value());  // późniejsze migracje pójdą drugi raz
    REQUIRE(db.execute("PRAGMA user_version = 11").has_value());
    db = r.client("a.sqlite");
    CHECK(db.query_text("SELECT group_concat(ref) FROM art_choice WHERE kind = 'logo'").value() ==
          "reczne.png");
    CHECK(db.query_text("SELECT count(*) FROM art_choice WHERE kind = 'cover'").value() == "1");
    CHECK(db.query_text("SELECT count(*) FROM art_search").value() == "1");  // gra bez trafienia zostaje
}

TEST_CASE("7-5: reczny wybor wygrywa z automatycznym", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    using P = api::ArtProvider;
    const api::ArtChoiceReport choices{
        {{"gog:2", api::MediaKind::cover, false, P::steamgriddb, "grid/auto.png", false},
         {"gog:2", api::MediaKind::cover, false, P::steamgriddb, "grid/moja.png", true}}};
    REQUIRE(
        r.session.send(net::Request{bhttp::verb::put, "/api/v1/me/art-choices", api::to_json(choices), {}})
            .value()
            .result_int() == 204);
    auto sync = r.sync(db, false);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    CHECK(r.files == 1);  // automatyczna nie jest potrzebna
    CHECK(app::ArtSync::pictures(db, api::MediaKind::cover).value().at("gog:2").manual);
}

TEST_CASE("7-31: wybor gracza pobiera sie przed automatycznymi", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    REQUIRE(db.execute("INSERT INTO art_choice(target, kind, animated, manual, provider, ref) VALUES"
                       "('gog:1', 'cover', 0, 0, 'steamgriddb', 'grid/auto.png'), "
                       "('gog:2', 'cover', 0, 1, 'steamgriddb', 'grid/moja.png')")
                .has_value());
    auto sync = r.sync(db, false);
    REQUIRE(sync.begin().value());
    while (r.files == 0) {
        REQUIRE_OK(sync.next());
    }
    CHECK(app::ArtSync::pictures(db, api::MediaKind::cover).value().contains("gog:2"));
    CHECK_FALSE(app::ArtSync::pictures(db, api::MediaKind::cover).value().contains("gog:1"));
}

TEST_CASE("7-6: logo dostawcy zastepuje logo sklepu GOG, okladka sklepu zostaje", "[fast][client][media]") {
    Rig r;
    r.with_logo = true;
    auto db = r.client("a.sqlite");
    REQUIRE(db.execute("INSERT INTO images(game_id, kind) VALUES('gog:1', 'logo'), ('gog:1', 'cover'), "
                       "('gog:1', 'background')")
                .has_value());
    auto sync = r.sync(db);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    CHECK(app::ArtSync::pictures(db, api::MediaKind::logo).value().contains("gog:1"));
    CHECK(app::ArtSync::pictures(db, api::MediaKind::cover).value().empty());
    CHECK(app::replaces_store("gog:1", api::MediaKind::logo));
    CHECK(app::replaces_store("gog:1", api::MediaKind::hero));
    CHECK(app::ArtSync::pictures(db, api::MediaKind::hero).value().contains("gog:1"));
    CHECK_FALSE(app::replaces_store("gog:1", api::MediaKind::cover));
    CHECK_FALSE(app::replaces_store("steam:1", api::MediaKind::logo));
    // Okładka i tło ROM-u z serwera (IGDB) są tylko zapasowe.
    CHECK(app::replaces_store("emu:snes:1", api::MediaKind::cover));
    CHECK(app::replaces_store("emu:snes:1", api::MediaKind::hero));
    CHECK_FALSE(app::replaces_store("emu:snes:1", api::MediaKind::logo));
}

TEST_CASE("7-6: wybor gracza trafia na serwer, a przywrocenie domyslnej go usuwa", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    auto other = r.client("b.sqlite");
    using P = api::ArtProvider;
    const auto run = [&](es::db::Database& d) {
        auto sync = r.sync(d, false);
        if (sync.begin().value()) {
            CHECK(drain(sync).done);
        }
        return app::ArtSync::pictures(d, api::MediaKind::cover).value();
    };
    api::ArtChoice mine{"gog:1", api::MediaKind::cover, false, P::steamgriddb, "grid/moja.png", true};
    REQUIRE_OK(app::ArtSync::choose(r.session, db, mine));
    CHECK(run(db).at("gog:1").manual);
    CHECK(run(other).at("gog:1").manual);
    const auto previous = app::ArtSync::pictures(db, api::MediaKind::cover).value().at("gog:1").sha256;
    mine.ref = "grid/nowa.png";
    REQUIRE_OK(app::ArtSync::choose(r.session, db, mine));
    CHECK(app::ArtSync::pictures(db, api::MediaKind::cover).value().at("gog:1").sha256 == previous);
    mine.provider.reset();
    mine.ref.clear();
    REQUIRE_OK(app::ArtSync::choose(r.session, db, mine));
    CHECK(run(db).empty());
    CHECK(run(other).empty());
    // 8-105: pełna synchronizacja nie kasuje wyboru dla gry Steam, której serwer nie zna.
    REQUIRE(db.execute("INSERT INTO art_choice(target, kind, animated, manual, provider, ref, pending) VALUES"
                       "('steam:5', 'cover', 0, 1, 'steamgriddb', 'grid/s.png', 0), "
                       "('gog:77', 'cover', 0, 1, 'steamgriddb', 'grid/g.png', 0)")
                .has_value());
    REQUIRE(db.execute("INSERT INTO meta(key, value) VALUES('art_full', '1')").has_value());
    [[maybe_unused]] const auto after = run(db);
    CHECK(db.query_text("SELECT group_concat(target) FROM art_choice WHERE manual = 1").value() ==
          std::optional<std::string>("steam:5"));
}

TEST_CASE("7-30: ostatni wybor wygrywa, domyslna usuwa oba", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    auto other = r.client("b.sqlite");
    using P = api::ArtProvider;
    const api::ArtChoice still{"gog:1", api::MediaKind::hero, false, P::steamgriddb, "hero/a.png", true};
    const api::ArtChoice moving{"gog:1", api::MediaKind::hero, true, P::steamgriddb, "hero/b.png", true};
    const auto refs = [&] {
        auto sync = r.sync(other, false);
        REQUIRE_OK(sync.begin());
        std::vector<std::string> out;
        const auto mine = app::ArtSync::own(db).value();
        CHECK(mine == app::ArtSync::own(other).value());  // drugie urządzenie widzi to samo
        for (const auto& o : mine) {
            out.push_back(o.ref);
        }
        std::ranges::sort(out);
        return out;
    };
    REQUIRE_OK(app::ArtSync::choose(r.session, db, still));
    REQUIRE_OK(app::ArtSync::choose(r.session, db, moving));
    CHECK(refs() == std::vector<std::string>{"hero/a.png", "hero/b.png"});  // nieruchoma czeka pod animacją
    REQUIRE_OK(app::ArtSync::choose(r.session, db, still));
    CHECK(refs() == std::vector<std::string>{"hero/a.png"});
    for (const bool filter : {false, true}) {
        REQUIRE_OK(app::ArtSync::choose(r.session, db, moving));
        REQUIRE_OK(app::ArtSync::choose(r.session, db,
                                        {"gog:1", api::MediaKind::hero, filter, std::nullopt, {}, true}));
        CHECK(refs().empty());
    }
}

TEST_CASE("7-12: do animacji ida tylko reczne wybory", "[fast][client][media]") {
    Rig r;
    auto db = r.client("a.sqlite");
    REQUIRE(db.execute(
        es::db::Sql("INSERT INTO art_choice(target, kind, animated, manual, provider, ref, pending) VALUES"
                    "('gog:1','cover',1,1,'steamgriddb','a.png',0),('gog:1','hero',0,1,'iidb','b.png',0),"
                    "('gog:2','hero',0,0,'iidb','c.png',0),('gog:2','cover',0,1,'iidb','d.png',0)")));
    const auto own = app::ArtSync::own(db).value();
    REQUIRE(own.size() == 2);
    CHECK(own[0].animated);
    CHECK(own[0].provider == api::ArtProvider::steamgriddb);
    CHECK(own[1].kind == api::MediaKind::hero);
    CHECK_FALSE(own[1].animated);
}

TEST_CASE("6d-1: skopiowane grafiki trafiaja na puste konto, a ustepuja wlasnym", "[fast][client][media]") {
    Rig r;
    using P = api::ArtProvider;
    const auto copy = [&](const std::string& name) {
        auto db = r.client(name);
        REQUIRE(db.execute("INSERT INTO art_choice(target, kind, animated, manual, provider, ref, pending) "
                           "VALUES('gog:2', 'cover', 0, 1, 'steamgriddb', 'grid/kopia.png', 2)")
                    .has_value());
        return db;
    };
    const auto count = [](es::db::Database& db, es::db::Sql sql) {
        return db.query_text(sql).value().value_or("-");
    };
    auto first = copy("a.sqlite");
    // Własny wybór przed pierwszą wymianą nie kasuje kopii: konto na serwerze jest jeszcze puste.
    REQUIRE_OK(app::ArtSync::choose(
        r.session, first, {"gog:1", api::MediaKind::cover, false, P::steamgriddb, "grid/moja.png", true}));
    auto sync = r.sync(first, false);
    REQUIRE(sync.begin().has_value());
    CHECK(count(first,
                "SELECT group_concat(target || pending) FROM (SELECT * FROM art_choice ORDER BY target)") ==
          "gog:10,gog:20");

    auto second = copy("b.sqlite");
    REQUIRE(second.execute("UPDATE art_choice SET ref = 'grid/obca.png'").has_value());
    auto again = r.sync(second, false);
    REQUIRE(again.begin().has_value());
    CHECK(count(second, "SELECT ref FROM art_choice WHERE target = 'gog:2'") == "grid/kopia.png");
}

TEST_CASE("8-53: wybor z serwisu bez klucza zostaje, a pokazuje sie automatyczny", "[fast][client][media]") {
    Rig r;
    r.parallel = 3;
    r.no_key = "https://assets.iisu.network/";
    auto db = r.client("a.sqlite");
    const es::api::ArtChoice own{"gog:1", api::MediaKind::cover, false, api::ArtProvider::iidb, "moja.png",
                                 true};
    REQUIRE_OK(app::ArtSync::choose(r.session, db, own));
    REQUIRE(db.execute("INSERT INTO art_choice(target, kind, animated, manual, provider, ref, pending) VALUES"
                       "('gog:1','cover',0,0,'steamgriddb','auto.png',0),"
                       "('gog:2','cover',0,0,'steamgriddb','druga.png',0)")
                .has_value());
    auto sync = r.sync(db, false);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    CHECK(sync.files_settled());
    auto shown = app::ArtSync::pictures(db, api::MediaKind::cover).value();
    CHECK(shown.size() == 2);
    CHECK_FALSE(shown.at("gog:1").manual);

    r.no_key.clear();  // gracz podał klucz: bez czekania na ponowienie
    auto next = r.sync(db, false);
    REQUIRE(next.begin().value());
    CHECK(drain(next).done);
    CHECK(app::ArtSync::pictures(db, api::MediaKind::cover).value().at("gog:1").manual);
}

TEST_CASE("8-53: gra z sama grafika iiDB dostaje bez klucza zastepcza, a wybor na serwerze zostaje",
          "[fast][client][media]") {
    Rig r;
    r.no_key = "https://assets.iisu.network/";
    auto first = r.client("a.sqlite");
    REQUIRE(
        first
            .execute("INSERT INTO art_choice(target, kind, animated, manual, provider, ref, pending) VALUES"
                     "('gog:1','cover',0,0,'iidb','z-iidb.png',1)")
            .has_value());
    auto send = r.sync(first, false);
    REQUIRE(send.begin().has_value());
    CHECK(drain(send).done);

    auto other = r.client("b.sqlite");
    auto sync = r.sync(other);
    REQUIRE(sync.begin().value());
    CHECK(drain(sync).done);
    const auto shown = app::ArtSync::pictures(other, api::MediaKind::cover).value();
    REQUIRE(shown.contains("gog:1"));
    CHECK_FALSE(shown.at("gog:1").manual);
    const int asked = r.identified;
    auto again = r.sync(other);
    REQUIRE(again.begin().has_value());
    CHECK(drain(again).done);
    CHECK(r.identified == asked);  // zastępcza wystarcza

    // Trzeci komputer nadal dostaje z serwera wybór pierwszego.
    auto third = r.client("c.sqlite");
    auto pull = r.sync(third, false);
    REQUIRE(pull.begin().has_value());
    CHECK(third.query_text("SELECT provider FROM art_choice WHERE target = 'gog:1' AND kind = 'cover'")
              .value()
              .value_or("") == "iidb");

    r.no_key.clear();  // klucz podany: wybór z iiDB wygrywa z zastępczą
    auto keyed = r.sync(other);
    REQUIRE(keyed.begin().value());
    CHECK(drain(keyed).done);
    CHECK(app::ArtSync::pictures(other, api::MediaKind::cover).value().at("gog:1").sha256 !=
          shown.at("gog:1").sha256);
}
