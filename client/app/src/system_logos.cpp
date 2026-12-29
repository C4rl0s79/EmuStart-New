#include "es/cli/app/system_logos.hpp"

#include "es/cli/app/media_sync.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iterator>
#include <system_error>

namespace es::cli::app {

namespace {

constexpr std::string_view kColor =
    "https://raw.githubusercontent.com/RetroPie/es-theme-carbon/b09973e0b0c589cb11fe772c169a6ff5d588b390/";
constexpr std::string_view kPlain =
    "https://raw.githubusercontent.com/Siddy212/canvas-es-de/c615aa94313646199f1b0e6c5478b7fe6839e8c4/_inc/"
    "system-logo/";

// Znaki firm (CC0).
constexpr std::string_view kSimple =
    "https://raw.githubusercontent.com/simple-icons/simple-icons/708f8d0e4e09029cd553a6158a8d5620b3696fad/"
    "icons/";

constexpr std::array kLogos = std::to_array<SystemLogo>({
    {"sys:psx", "psx", "50b4eef143d63208cf8d28833fbc65ea5aa68855dd24291c348b44cdb11ceeaa", LogoSet::carbon,
     "light"},
    {"sys:ps2", "ps2", "3dce9865159de839a93d008392b3bb9224c7230762f4e0f8c17cc1e5420da6e8", LogoSet::carbon,
     "light"},
    {"sys:ps3", "ps3", "b25b9c9ccc63602e92a9da0b48421ef93aa2de41eaf9dc3f39b02c98b0a0b84c", LogoSet::canvas,
     "F2F2F2"},
    {"sys:psp", "psp", "63637c92ff198dd5f95e886af11c09f8761048471568435335b2db033a5afaaf", LogoSet::carbon,
     ""},
    {"sys:psvita", "psvita", "242ec5299bf0a55f003c804f82a900469b9d8531470e4a76264aeed30597c7ec",
     LogoSet::canvas, "F2F2F2"},
    {"sys:ps4", "ps4", "6566212a9913548bb129271c3ee97eb1d861121b6e7207d796b9029d2166e125", LogoSet::canvas,
     "F2F2F2"},
    {"sys:nes", "nes", "44b910ccd985cdc386f80c683cddcdaa2ca0392a1c59fdbb3ed576064c6c88dc", LogoSet::carbon,
     ""},
    {"sys:fds", "fds", "00e122f4ed87c4652a2c55746fc0ddfb0ef6e43e673d61b3fa81951bdeacbac7", LogoSet::carbon,
     ""},
    {"sys:snes", "snes", "e769f53f922954ea4a42ca21f1340000444520f9470242fdca032bde87137183", LogoSet::carbon,
     ""},
    {"sys:snesmsu1", "snes", "e769f53f922954ea4a42ca21f1340000444520f9470242fdca032bde87137183",
     LogoSet::carbon, ""},
    {"sys:satellaview", "satellaview", "76a78e9a74d329adcdc8166acbb3045a67fb2df39a80b96b8ee8fffe24f20bf0",
     LogoSet::canvas, "B08AE8"},
    {"sys:sufami", "sufami", "56ad243a3704eccd704fd53176cf2d0f40b3229e436364bbe1738d0f483a9c4e",
     LogoSet::canvas, "F0525A"},
    {"sys:n64", "n64", "085c1c77788b89c7596b5533d6d6003281ede2ebd9bf0a6f963ecde80ef92f36", LogoSet::carbon,
     ""},
    {"sys:n64dd", "n64dd", "ba9ff3c054c887fabf75063d5b98d55017b1cf1d59940cce94e5ce76c43bad2a",
     LogoSet::canvas, ""},
    {"sys:gb", "gb", "8afba53a4cdb1a9fad926e868dadb5149d6946581b41719d935f977d21c29d97", LogoSet::carbon,
     "light"},
    {"sys:gbc", "gbc", "3c7e638d0acb5ce1f7adfa5b6bb62d9e90d4a343a9837d2970443561c1d3ac61", LogoSet::carbon,
     "light"},
    {"sys:gba", "gba", "6d45f0c19fbb1cb122c38bb9aea5eac1c8bcc6e82f4267b4443bd13e881e608d", LogoSet::carbon,
     ""},
    {"sys:nds", "nds", "b9b090966da37c335bb5c381efc45f949309c922ef682f94acd1499d8b07e5bd", LogoSet::carbon,
     "light"},
    {"sys:n3ds", "n3ds", "9ea76e139432f14b5fec6350e72682cbc5796455ca5767f2533e23150b596403", LogoSet::canvas,
     "F0525A"},
    {"sys:switch", "switch", "4f3f9f934e02f6d4d294f81a9658c9b8c4679833998440977d7563fccf2774dc",
     LogoSet::canvas, "E60012"},
    {"sys:gameandwatch", "gameandwatch", "c70c7007bd81200cdaf73a98c34cc1a04dd880da061b782d19860790f10c9c0b",
     LogoSet::carbon, "light"},
    {"sys:gamecube", "gc", "99b545f68a8ac26e751657a5592bbba97ea72ff48b9108a9c3c51bebed2ca23f",
     LogoSet::carbon, "light"},
    {"sys:wii", "wii", "fcfdc103131217a87740856b45298d7d332f1067ead8e6cd9a475b28fb99a881", LogoSet::carbon,
     "light"},
    {"sys:wiiu", "wiiu", "c1dde7478c16c56c82a163d727f0aeb52360c0fd9a478912e99f26d37bd3937a", LogoSet::canvas,
     "1FB5E6"},
    {"sys:mastersystem", "mastersystem", "a75c5eb020535a9a89f6217db0db26f9248ed7853a826c503e92308baf9fcfa1",
     LogoSet::carbon, ""},
    {"sys:megadrive", "megadrive", "f9c0fc0ce14cf31e56ce104c251187b97b9a34231b21a38a10069cc0b3336868",
     LogoSet::carbon, ""},
    {"sys:gamegear", "gamegear", "a1ea887238388f11663960ea422ead2d38a9e4e4276adce445d592dcfafa74b0",
     LogoSet::carbon, ""},
    {"sys:sega32x", "sega32x", "998c82f787d0c972475ac072b0889eb6b79fa52bf8f1a3bfe143ffec17388646",
     LogoSet::carbon, ""},
    {"sys:segacd", "segacd", "3979fd8b63bdc48b1d5ab44480bb85209e571e7f47c9710e1ab31263ecf8e883",
     LogoSet::carbon, ""},
    {"sys:saturn", "saturn", "e463346fb18e21cd3a6ee8c01192e557a7cf6de5c1245e1c9b1283f9382c59d4",
     LogoSet::carbon, ""},
    {"sys:dreamcast", "dreamcast", "a9611bd8b1e4db9a977cd913986ba65fbc18a8e3f6e00e4a9ef6500f2d156564",
     LogoSet::carbon, "light"},
    {"sys:pcengine", "pcengine", "bbf2f4b521043a4c1b577a575585921947acc8c0e160a011198e10c11ba9feb6",
     LogoSet::carbon, ""},
    {"sys:supergrafx", "supergrafx", "bc83c42d892b15bdaf20a05e6cdf99e1fef1b39de17e081b69c33fcd6c26debc",
     LogoSet::carbon, ""},
    {"sys:pc88", "pc88", "c841a8da2e2aaf0f94314c2f2470aec0b6e30d8d8e946c8a8c82cabf8b9914f3", LogoSet::canvas,
     "6FA8F0"},
    {"sys:pc98", "pc98", "4f17ea4201295f9a9db96497586df1803a190e3e76df2e5a04325213bba9fa95", LogoSet::canvas,
     "6FA8F0"},
    {"sys:atari2600", "atari2600", "4288ff52cb6b7552aa6bad9300c4b30cda150a96f15abe2474f3b63ea9322022",
     LogoSet::carbon, ""},
    {"sys:atari5200", "atari5200", "af33a12ed764e0fdbcfd9a8614b858b46a8f143ff244e6e4ffdcdfedfcac2869",
     LogoSet::carbon, ""},
    {"sys:atari7800", "atari7800", "007b4adf90a1643d5371cb6c42f30348bc38c76c3e49781b95e4256cce0df5d7",
     LogoSet::carbon, "light"},
    {"sys:atarijaguar", "atarijaguar", "2e7e8abec0db4dc8cbd2065448e129003bc01ef72841198395559a42ad75d71f",
     LogoSet::carbon, ""},
    {"sys:lynx", "atarilynx", "a2d9f5c7323d2abd83e4b720669bc8ffe2bfbfdcd9795aa4dd0e4a1dfe347a61",
     LogoSet::carbon, ""},
    {"sys:3do", "3do", "38a32a8b272480fca103c2c4dfde5110b25c86ddfe61b4c90047d77e27e53439", LogoSet::carbon,
     ""},
    {"sys:amiga", "amiga", "a88e6c18854524a5353b23443d829d1150598199c758da9f2de6e5d51ea1c4d6",
     LogoSet::carbon, ""},
    {"sys:amigawhdgames", "amiga", "a88e6c18854524a5353b23443d829d1150598199c758da9f2de6e5d51ea1c4d6",
     LogoSet::carbon, ""},
    {"sys:amigawhddemos", "amiga", "a88e6c18854524a5353b23443d829d1150598199c758da9f2de6e5d51ea1c4d6",
     LogoSet::carbon, ""},
    {"sys:c64", "c64", "bd672485b8555ec0a6aa3fb4559ffa94f36dbeb9a6a1a82c4f575e1e04f918b0", LogoSet::carbon,
     ""},
    {"sys:msx", "msx", "0f04ce68aa9b9b594f5c85557f23c90b3db1a092c49b8f694cc851233ca6b80a", LogoSet::carbon,
     ""},
    {"sys:msx2", "msx2", "3eb6b7b3b7b232c0f57da9c3f2ebadb447ae5aa06bfa3566d457302e2beca0de", LogoSet::canvas,
     "6FA8F0"},
    {"sys:ngp", "ngp", "547ff1419444ef84c86e50fa8a7823a75a48b6af558d3a7c790d9dd3151398b6", LogoSet::carbon,
     "light"},
    {"sys:ngpc", "ngpc", "e670a3781252ebfe08b431941b5cbe102afc8d0dba54e70c40d0fb0dc4c4ed50", LogoSet::carbon,
     "light"},
    {"sys:wswan", "wonderswan", "180429dd3ff094fd5a6611620b96b184fa7be28fa876212153b701d2015f06a3",
     LogoSet::carbon, "light"},
    {"sys:wswanc", "wonderswancolor", "6fcde739d98b375daa313e746e3466a98b216ad662d44030b211ee1728089a48",
     LogoSet::carbon, "light"},
    {"sys:odyssey2", "odyssey2", "a0fe3c8d1771c602aca6cbd9864708abc45c0d364b1b4ad707adba488aa21e2b",
     LogoSet::carbon, ""},
    {"sys:zxspectrum", "zxspectrum", "04249d1b6237941b73cfc204206e90a6c43b41d14855612ade3e6e4dd7c2f0eb",
     LogoSet::carbon, "light"},
    {"sys:xbox", "xbox", "c28c8d8fc1a1d336e6cf5079b4e37690c7a5e452390fd0d4ba30e3d9695d587e", LogoSet::canvas,
     "7FC31C"},
    {"sys:xbox360", "xbox360", "f4f86000a0db47b38b056fea27e9b60f0a9d8668a503685f2557c5a7cedab710",
     LogoSet::canvas, "7FC31C"},
    {"sys:atari800", "atari800", "7452c1e6c2ee2adf659024761983313009727ed45011c6f1278b469fe6fbd038",
     LogoSet::carbon, "light"},
    {"sys:atarist", "atarist", "90e3ad45472e4b09e6de3835b295783195c8393be7a97072468f93e7f0909529",
     LogoSet::carbon, "light"},
    {"sys:colecovision", "colecovision", "65b4387c11641420a151444047a343440b7cdea738103049f71bf25b9930afe2",
     LogoSet::carbon, ""},
    {"sys:intellivision", "intellivision", "f78b42c4c88c046a5dcd07f4f7c6e8ac3957f1a5c0e5f7c7ebd3d1d29e54776a",
     LogoSet::carbon, "light"},
    {"sys:vectrex", "vectrex", "8658423fe1dcd726928bf601b3275b7d0dfdb5f0b073a4ef8c7fea5824188bab",
     LogoSet::carbon, "light"},
    {"sys:virtualboy", "virtualboy", "3b80eddc5d7075399c9909a44707556c0e755985473a23c9f3128b83e77b2392",
     LogoSet::carbon, ""},
    {"sys:pokemini", "pokemini", "c4d93c4a7b1d9f1329e380bbbfa09181884dd8b261d15b0327f669ab9e471905",
     LogoSet::canvas, "F2C14E"},
    {"sys:channelf", "channelf", "4c14223c299d6c91a26e685469b936da5246d6f1d7e37e16dc2b1bcddeea6aae",
     LogoSet::carbon, "light"},
    {"sys:supervision", "supervision", "ae40af54bf4a0213bcc8eb7c40cd3b38cd6b3b7621f33fe65611dde737a7b854",
     LogoSet::canvas, "6FA8F0"},
    {"sys:megaduck", "megaduck", "fe06215dc55e1737dddfb73dbfaa73e671359b007732ab921d0594db4e508578",
     LogoSet::canvas, "F2A63B"},
    {"sys:arcadia", "arcadia", "24b2a51b466f0ead30bf2897320b9db0674643f4f8eb3514964e0f606cfd2124",
     LogoSet::canvas, ""},
    {"sys:scv", "scv", "7a9657f8fe861f0de9b664b3ff3e2ea9adfe4cbab940e3e70ba9173784b993b6", LogoSet::canvas,
     ""},
    {"sys:gamecom", "gamecom", "2baad9d680062743aa9780999702d0c3b14794e225ec67016816e23b4115e7d4",
     LogoSet::canvas, ""},
    {"sys:vic20", "vic20", "d72e8efeeb0a5d443224676371e9d4d24dab53fd029ebf087d08130b01b7d52e",
     LogoSet::canvas, "6FA8F0"},
    {"sys:plus4", "plus4", "a0c8fbfff6e5ad5bfed91465d6d26a3b51866ea19b0ec66bb6de141ed45b8519",
     LogoSet::canvas, "6FA8F0"},
    {"sys:fbneo", "fbneo", "27cfa34243738a015e68e1e7a4b9171d5709401f059da988fe224768950b7233",
     LogoSet::canvas, "F07A45"},
    {"sys:mame", "mame", "01fb9e208540ebf06b5a8500b4e6b795101696d7586c67b117ab0526748c5b70", LogoSet::carbon,
     ""},
    {"sys:neogeo", "neogeo", "e93e12adf2cbb9ac906a7a53f918afe71672e72475ac87fc0adbb23fe93cf1a3",
     LogoSet::carbon, "light"},
    {"src:gog", "gogdotcom", "6f8071eecbec845e9da0800beeef0fa74bf58af1f8bed82a2d88657f8add7cbe",
     LogoSet::simple, "C77DFF"},
    {"src:steam", "steam", "4244e9408a8755093bb292305302fa323bdc3fd186408c09094418a763a05f79",
     LogoSet::carbon, "light"},
});

}  // namespace

std::span<const SystemLogo> system_logos() {
    return kLogos;
}

const SystemLogo* find_system_logo(std::string_view key) {
    const auto it = std::ranges::find(kLogos, key, &SystemLogo::key);
    return it == kLogos.end() ? nullptr : &*it;
}

std::optional<std::filesystem::path> own_logo(std::string_view key, const std::filesystem::path& dir) {
    const std::string id(key.substr(key.find(':') + 1));
    if (id.empty() || !std::ranges::all_of(id, [](char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        })) {
        return std::nullopt;
    }
    for (const char* ext : {".svg", ".png"}) {
        auto file = dir / (id + ext);
        // Otwarcie pomija też katalog o tej nazwie.
        std::ifstream in(file, std::ios::binary | std::ios::ate);
        if (in && in.tellg() <= std::streamoff{4 << 20}) {
            return file;
        }
    }
    return std::nullopt;
}

bool fetch_system_logo(const SystemLogo& logo, const std::filesystem::path& dir, const LogoGet& get) {
    std::error_code ec;
    const auto file = dir / logo.sha256;
    if (std::ifstream have(file, std::ios::binary); have) {
        const std::string bytes{std::istreambuf_iterator<char>(have), {}};
        if (crypto::to_hex(crypto::sha256(bytes)) == logo.sha256) {
            return true;
        }
    }
    const std::string name(logo.file);
    const auto body = get(logo.set == LogoSet::carbon
                              ? std::string(kColor) + name + "/art/system.svg"
                              : std::string(logo.set == LogoSet::canvas ? kPlain : kSimple) + name + ".svg");
    if (!body || crypto::to_hex(crypto::sha256(*body)) != logo.sha256) {
        return false;
    }
    std::filesystem::create_directories(dir, ec);
    return !ec && write_atomic(file, *body);
}

}  // namespace es::cli::app
