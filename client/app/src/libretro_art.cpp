#include "es/cli/app/libretro_art.hpp"

#include "es/api/dto.hpp"
#include "es/cli/app/media_sync.hpp"
#include "es/common/url.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <system_error>
#include <tuple>
#include <utility>

namespace es::cli::app {

namespace json = boost::json;

namespace {

constexpr std::string_view kFiles = "https://raw.githubusercontent.com/libretro-thumbnails/";
constexpr std::string_view kFolder = "/Named_Boxarts/";
constexpr std::chrono::seconds kListValid = std::chrono::days(30);

// Bez dem WHDLoad: tytuł dema bywa taki sam jak tytuł gry na Amigę.
constexpr auto kRepos = std::to_array<std::pair<std::string_view, std::string_view>>({
    {"3do", "The_3DO_Company_-_3DO"},
    {"amiga", "Commodore_-_Amiga"},
    {"amigawhdgames", "Commodore_-_Amiga"},
    {"arcadia", "Emerson_-_Arcadia_2001"},
    {"atari2600", "Atari_-_2600"},
    {"atari5200", "Atari_-_5200"},
    {"atari7800", "Atari_-_7800"},
    {"atari800", "Atari_-_8-bit_Family"},
    {"atarijaguar", "Atari_-_Jaguar"},
    {"atarist", "Atari_-_ST"},
    {"c64", "Commodore_-_64"},
    {"channelf", "Fairchild_-_Channel_F"},
    {"colecovision", "Coleco_-_ColecoVision"},
    {"dreamcast", "Sega_-_Dreamcast"},
    {"fbneo", "FBNeo_-_Arcade_Games"},
    {"fds", "Nintendo_-_Family_Computer_Disk_System"},
    {"gameandwatch", "Handheld_Electronic_Game"},
    {"gamecom", "Tiger_-_Game.com"},
    {"gamecube", "Nintendo_-_GameCube"},
    {"gamegear", "Sega_-_Game_Gear"},
    {"gb", "Nintendo_-_Game_Boy"},
    {"gba", "Nintendo_-_Game_Boy_Advance"},
    {"gbc", "Nintendo_-_Game_Boy_Color"},
    {"intellivision", "Mattel_-_Intellivision"},
    {"lynx", "Atari_-_Lynx"},
    {"mame", "MAME"},
    {"mastersystem", "Sega_-_Master_System_-_Mark_III"},
    {"megadrive", "Sega_-_Mega_Drive_-_Genesis"},
    {"msx", "Microsoft_-_MSX"},
    {"msx2", "Microsoft_-_MSX2"},
    {"n3ds", "Nintendo_-_Nintendo_3DS"},
    {"n64", "Nintendo_-_Nintendo_64"},
    {"n64dd", "Nintendo_-_Nintendo_64DD"},
    {"nds", "Nintendo_-_Nintendo_DS"},
    {"neogeo", "SNK_-_Neo_Geo"},
    {"nes", "Nintendo_-_Nintendo_Entertainment_System"},
    {"ngp", "SNK_-_Neo_Geo_Pocket"},
    {"ngpc", "SNK_-_Neo_Geo_Pocket_Color"},
    {"odyssey2", "Magnavox_-_Odyssey2"},
    {"pc88", "NEC_-_PC-88"},
    {"pc98", "NEC_-_PC-98"},
    {"pcengine", "NEC_-_PC_Engine_-_TurboGrafx_16"},
    {"pico", "Sega_-_PICO"},
    {"plus4", "Commodore_-_Plus-4"},
    {"pokemini", "Nintendo_-_Pokemon_Mini"},
    {"ps2", "Sony_-_PlayStation_2"},
    {"ps3", "Sony_-_PlayStation_3"},
    {"ps4", "Sony_-_PlayStation_4"},
    {"psp", "Sony_-_PlayStation_Portable"},
    {"psvita", "Sony_-_PlayStation_Vita"},
    {"psx", "Sony_-_PlayStation"},
    {"satellaview", "Nintendo_-_Satellaview"},
    {"saturn", "Sega_-_Saturn"},
    {"scv", "Epoch_-_Super_Cassette_Vision"},
    {"sega32x", "Sega_-_32X"},
    {"segacd", "Sega_-_Mega-CD_-_Sega_CD"},
    {"snes", "Nintendo_-_Super_Nintendo_Entertainment_System"},
    {"snesmsu1", "Nintendo_-_Super_Nintendo_Entertainment_System"},
    {"sufami", "Nintendo_-_Sufami_Turbo"},
    {"supergrafx", "NEC_-_PC_Engine_SuperGrafx"},
    {"supervision", "Watara_-_Supervision"},
    {"vectrex", "GCE_-_Vectrex"},
    {"vic20", "Commodore_-_VIC-20"},
    {"virtualboy", "Nintendo_-_Virtual_Boy"},
    {"wii", "Nintendo_-_Wii"},
    {"wiiu", "Nintendo_-_Wii_U"},
    {"wswan", "Bandai_-_WonderSwan"},
    {"wswanc", "Bandai_-_WonderSwan_Color"},
    {"xbox", "Microsoft_-_Xbox"},
    {"xbox360", "Microsoft_-_Xbox_360"},
    {"zxspectrum", "Sinclair_-_ZX_Spectrum"},
});

struct File {
    std::string key;   // `title_key` nazwy
    std::string name;  // „Doom (USA).png”
};
using Files = std::vector<File>;  // posortowane po kluczu

// Które wydanie najpierw: USA, World, Europa, Japonia, reszta (jak wersja ROM-u, 7-15); wersje próbne i
// kolejne płyty na końcu.
std::tuple<int, std::size_t, std::string_view> order(const File& f) {
    const std::string_view name = f.name;
    const std::string_view tags = name.substr(std::min(name.find('('), name.size()));
    const auto has = [&](std::string_view s) { return tags.contains(s); };
    int rank = has("USA") ? 0 : has("World") ? 1 : has("Europe") ? 2 : has("Japan") ? 3 : 4;
    if (has("(Disc ") && !has("(Disc 1")) {
        rank += 10;
    }
    if (std::ranges::any_of(
            std::array<std::string_view, 7>{"Beta", "Proto", "Demo", "Sample", "Pirate", "Hack", "Unl"},
            has)) {
        rank += 20;
    }
    return {rank, name.size(), name};
}

Files parse_names(const std::vector<std::string>& names) {
    Files out;
    for (const std::string& name : names) {
        if (std::string key = title_key(std::string_view(name).substr(0, name.size() - 4)); !key.empty()) {
            out.push_back({std::move(key), name});
        }
    }
    std::ranges::sort(out, {}, [](const File& f) { return std::pair(std::string_view(f.key), order(f)); });
    return out;
}

std::int64_t now() {
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

bool cover_name(std::string_view name) {
    return name.size() > 4 && name.ends_with(".png") && !name.contains('/') && api::valid_art_ref(name);
}

class Lists {
public:
    Lists(ArtSend send, std::filesystem::path dir) : send_(std::move(send)), dir_(std::move(dir)) {}

    std::expected<std::shared_ptr<const Files>, ArtFail> get(std::string_view repo) {
        const std::scoped_lock lock(mutex_);  // okno wyboru pyta z kilku wątków: lista pobiera się raz
        auto& files = lists_[std::string(repo)];
        if (!files) {
            auto names = saved(repo);
            if (!names) {
                auto fresh = download(repo);
                if (!fresh) {
                    return std::unexpected(fresh.error());
                }
                names = std::move(*fresh);
            }
            files = std::make_shared<const Files>(parse_names(*names));
        }
        return files;
    }

private:
    [[nodiscard]] std::filesystem::path file(std::string_view repo) const {
        return dir_ / (std::string(repo) + ".txt");
    }

    [[nodiscard]] std::optional<std::vector<std::string>> saved(std::string_view repo) const {
        std::ifstream in(file(repo), std::ios::binary);
        std::int64_t written = 0;  // pierwszy wiersz: kiedy pobrano, w sekundach
        std::string line;
        if (!std::getline(in, line) ||
            std::from_chars(line.data(), line.data() + line.size(), written).ec != std::errc() ||
            written > now() || now() - written > kListValid.count()) {
            return std::nullopt;
        }
        std::vector<std::string> names;
        while (std::getline(in, line)) {
            if (cover_name(line)) {
                names.push_back(line);
            }
        }
        return names;
    }

    std::expected<std::vector<std::string>, ArtFail> download(std::string_view repo) {
        net::PublicRequest request;
        request.url = "https://api.github.com/repos/libretro-thumbnails/" + std::string(repo) +
                      "/git/trees/HEAD:Named_Boxarts";
        const auto res = send_(request);
        // Także wyczerpany limit GitHuba (403/429): dostawca wraca w następnej rundzie, inni pracują dalej.
        if (!res || (res->result_int() != 200 && res->result_int() != 404)) {
            return std::unexpected(ArtFail{});
        }
        std::vector<std::string> names;
        if (res->result_int() == 200) {
            boost::system::error_code ec;
            const auto body = json::parse(res->body(), ec);
            const auto* root = ec ? nullptr : body.if_object();
            const auto* tree = root == nullptr ? nullptr : root->if_contains("tree");
            if (tree == nullptr || !tree->is_array()) {
                return std::unexpected(ArtFail{});
            }
            for (const json::value& v : tree->get_array()) {
                const auto* o = v.if_object();
                const auto* path = o == nullptr ? nullptr : o->if_contains("path");
                const auto* mode = o == nullptr ? nullptr : o->if_contains("mode");
                // Tylko zwykłe pliki: dowiązanie (120000) to tekst z nazwą innego pliku, nie obraz.
                if (path != nullptr && path->is_string() && mode != nullptr && mode->is_string() &&
                    mode->get_string() == "100644" && cover_name(path->get_string())) {
                    names.emplace_back(path->get_string());
                }
            }
        }
        std::string text = std::to_string(now()) + '\n';
        for (const std::string& name : names) {
            text += name + '\n';
        }
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        (void)write_atomic(file(repo), text);  // bez zapisu lista pobierze się ponownie po restarcie
        return names;
    }

    ArtSend send_;
    std::filesystem::path dir_;
    std::mutex mutex_;
    std::map<std::string, std::shared_ptr<const Files>> lists_;
};

}  // namespace

std::string_view libretro_repo(std::string_view system) {
    const auto it = std::ranges::find(kRepos, system, &std::pair<std::string_view, std::string_view>::first);
    return it == kRepos.end() ? std::string_view() : it->second;
}

std::string libretro_url(std::string_view ref) {
    const auto at = ref.find(kFolder);
    if (at == std::string_view::npos || !api::valid_art_ref(ref)) {
        return {};
    }
    const std::string_view repo = ref.substr(0, at);
    const std::string_view name = ref.substr(at + kFolder.size());
    if (!std::ranges::contains(kRepos, repo, &std::pair<std::string_view, std::string_view>::second) ||
        !cover_name(name)) {
        return {};
    }
    return std::string(kFiles) + std::string(repo) + "/HEAD" + std::string(kFolder) +
           common::url_encode(name);
}

// Numer gry u tego dostawcy: „<repozytorium>/<klucz tytułu>”.
ArtProviderClient libretro_art(const ArtSend& send, std::filesystem::path lists) {
    const auto all = std::make_shared<Lists>(send, std::move(lists));
    ArtProviderClient out;
    out.provider = api::ArtProvider::libretro;
    out.kinds = {api::MediaKind::cover};
    out.identify = [all](const ArtGame& game) -> std::expected<std::optional<std::string>, ArtFail> {
        const std::string_view repo = libretro_repo(game.system);
        const std::string key = title_key(game.title);
        if (repo.empty() || key.empty()) {
            return std::nullopt;
        }
        const auto files = all->get(repo);
        if (!files) {
            return std::unexpected(files.error());
        }
        return std::ranges::binary_search(**files, key, {}, &File::key)
                   ? std::optional(std::string(repo) + "/" + key)
                   : std::nullopt;
    };
    out.search = [all](const ArtGame& game) -> std::expected<std::vector<ArtCandidate>, ArtFail> {
        const std::string_view repo = libretro_repo(game.system);
        const std::string key = title_key(game.title);
        std::vector<ArtCandidate> found;
        if (repo.empty() || key.empty()) {
            return found;
        }
        const auto files = all->get(repo);
        if (!files) {
            return std::unexpected(files.error());
        }
        std::string_view last;
        for (const File& f : **files) {
            if (f.key != last && f.key.contains(key)) {
                found.push_back({std::string(repo) + "/" + f.key,
                                 f.name.substr(0, std::min(f.name.find(" ("), f.name.size() - 4)),
                                 std::nullopt});
            }
            last = f.key;
        }
        return found;
    };
    out.art = [all](const std::string& id, const ArtAsk& ask) -> std::expected<ArtPage, ArtFail> {
        ArtPage page;
        const auto slash = id.find('/');
        if (ask.kind != api::MediaKind::cover || ask.animated || ask.page > 0 || slash == std::string::npos) {
            return page;
        }
        const std::string repo = id.substr(0, slash);
        const auto files = all->get(repo);
        if (!files) {
            return std::unexpected(files.error());
        }
        for (const File& f :
             std::ranges::equal_range(**files, std::string_view(id).substr(slash + 1), {}, &File::key)) {
            const std::string ref = repo + std::string(kFolder) + f.name;
            page.items.push_back({ref, ref, 0, 0, f.name.substr(0, f.name.size() - 4)});
        }
        return page;
    };
    return out;
}

}  // namespace es::cli::app
