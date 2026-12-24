// Ilustracje serii (8-6) przeciw prawdziwemu es-server: lista, pierwszeństwo własnych plików, dekodowanie,
// podmiana.
#include "server_fixture.hpp"

#include "es/cli/app/series_art.hpp"

#include <fstream>
#include <iterator>
#include <string_view>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;
namespace imgdec = es::imgdec;

namespace {

void put(const fs::path& file, std::string_view text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string read_all(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

TEST_CASE("8-6: ilustracje serii z folderu serwera", "[fast][client][media]") {
    Fixture f;
    const auto art = f.dir.path / "server" / "series-art";
    put(art / "Saga.webp", "obraz-wlasny");
    put(art / "Zla.png", "nie-obraz");
    put(art / "notatka.txt", "tekst");
    put(art / "Pusta.webp", "");
    put(art / "pack" / "Saga.webp", "obraz-z-paczki");
    put(art / "pack" / "Druga.webp", "obraz-drugi");

    app::Session session(enrolled(f), quick());
    const auto images = f.dir.path / "obrazy";
    const auto index = f.dir.path / "series-art.json";
    const app::SeriesArt::Decode decode =
        [](std::span<const std::uint8_t> bytes,
           const imgdec::DecodeRequest&) -> imgdec::MediaResult<imgdec::ReencodedImage> {
        const std::string text(bytes.begin(), bytes.end());
        if (!text.starts_with("obraz")) {
            return std::unexpected(imgdec::MediaError{imgdec::MediaErrc::invalid, "invalid"});
        }
        const std::string out = "webp:" + text;
        imgdec::ReencodedImage image;
        image.variants.push_back({api::MediaVariant::orig, {out.begin(), out.end()}});
        return image;
    };

    app::SeriesArt client(images, index);
    CHECK(client.items().empty());
    REQUIRE_OK(client.refresh(session));
    REQUIRE(client.items().size() == 4);
    const auto own = client.items()[0];
    CHECK(own.name == "Saga");
    CHECK(client.items()[1].name == "Zla");
    CHECK(client.items()[2].name == "Druga");
    CHECK(client.items()[3].name == "Saga");  // z paczki: po własnej
    CHECK_FALSE(client.present(own));
    CHECK(client.fetch(session, own, decode).value() == app::SeriesArt::Got::saved);
    CHECK(read_all(images / app::SeriesArt::file(own)) == "webp:obraz-wlasny");
    CHECK(client.present(own));
    CHECK(client.fetch(session, client.items()[1], decode).value() == app::SeriesArt::Got::skipped);
    CHECK_FALSE(client.present(client.items()[1]));
    CHECK(client.fetch(session, {"Obca", std::string(64, 'a')}, decode).value() ==
          app::SeriesArt::Got::skipped);

    // Lista zostaje na dysku: bez serwera kafelek ma ilustrację.
    CHECK(app::SeriesArt(images, index).items() == client.items());

    // Podmieniony obraz ma nowy identyfikator, a stary plik znika.
    put(art / "Saga.webp", "obraz-wlasny-2");
    REQUIRE_OK(client.refresh(session));
    CHECK(client.items()[0].id != own.id);
    CHECK_FALSE(fs::exists(images / app::SeriesArt::file(own)));
    CHECK(client.fetch(session, client.items()[0], decode).value() == app::SeriesArt::Got::saved);
}
