#include "es/cli/app/system_logos.hpp"

#include "es/cli/app/media_sync.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <algorithm>
#include <array>
#include <system_error>

namespace es::cli::app {

namespace {

constexpr std::string_view kBase =
    "https://raw.githubusercontent.com/Siddy212/canvas-es-de/c615aa94313646199f1b0e6c5478b7fe6839e8c4/_inc/"
    "system-logo/";

constexpr std::array kLogos = std::to_array<SystemLogo>({
    {"sys:psx", "psx", "b80b89649a1e8ad1cdcfdbf8624ef3a7ffb6527a72738074f3921158674abb6d"},
    {"sys:ps2", "ps2", "61c80aed2a3a35f3a85a573ebdff17da7be11db85914e04b7625ca932d89e0e1"},
    {"sys:ps3", "ps3", "b25b9c9ccc63602e92a9da0b48421ef93aa2de41eaf9dc3f39b02c98b0a0b84c"},
    {"sys:psp", "psp", "22285070bbfe566e332fff705347c24cd9b0c8e8af61b0dfaa0b59e6ade6cf72"},
    {"sys:psvita", "psvita", "242ec5299bf0a55f003c804f82a900469b9d8531470e4a76264aeed30597c7ec"},
    {"sys:ps4", "ps4", "6566212a9913548bb129271c3ee97eb1d861121b6e7207d796b9029d2166e125"},
    {"sys:nes", "nes", "20dd606bd4bd3c4e93ea1d76f35d9799bac8ecb97888d44705ec10450100696b"},
    {"sys:fds", "fds", "a57213c1ef4a7e1780c1b8d4e18c21c9e0bb9f94aece051cf33807ad6384a4f4"},
    {"sys:snes", "snes", "12f1335930f60d8917b970af3096caced2fc077b81f9137e3a9ce6fab4fc45f8"},
    {"sys:snesmsu1", "snes", "12f1335930f60d8917b970af3096caced2fc077b81f9137e3a9ce6fab4fc45f8"},
    {"sys:satellaview", "satellaview", "76a78e9a74d329adcdc8166acbb3045a67fb2df39a80b96b8ee8fffe24f20bf0"},
    {"sys:sufami", "sufami", "56ad243a3704eccd704fd53176cf2d0f40b3229e436364bbe1738d0f483a9c4e"},
    {"sys:n64", "n64", "05fe98a5096fb340c451d892740f6511d5bd85f0f70b9491339ddb1ac7b73ab8"},
    {"sys:n64dd", "n64dd", "ba9ff3c054c887fabf75063d5b98d55017b1cf1d59940cce94e5ce76c43bad2a"},
    {"sys:gb", "gb", "ee83809de44c109eed14c3bc1dd7f02ece955e888886e42b207d08833b224bf1"},
    {"sys:gbc", "gbc", "fdec5840bf2d99e0ec38082ecabf459c90f48240ac30f3bf1140a549ad8e9964"},
    {"sys:gba", "gba", "726ef4946105e4cf89437112308e15c9d71afcad8838840cc1bfa6cfaee53787"},
    {"sys:nds", "nds", "593f0162092412c6faaebf30a2f4566db9e013d333f3a01c8a0f8f1e59c82716"},
    {"sys:n3ds", "n3ds", "9ea76e139432f14b5fec6350e72682cbc5796455ca5767f2533e23150b596403"},
    {"sys:switch", "switch", "4f3f9f934e02f6d4d294f81a9658c9b8c4679833998440977d7563fccf2774dc"},
    {"sys:gameandwatch", "gameandwatch", "9ca4fd9b07ce1aa97a6a9967243c48cb9ba42ed1f8f498ec299ac8ee9176f575"},
    {"sys:gamecube", "gc", "eb4a68557d0d33ad56f8df46145b14a4a97e8a9742b31187f712882a2a52ca37"},
    {"sys:wii", "wii", "3f04c1d992b52d183b166d88689d498a61d95049a66644af341cf87faaf36b05"},
    {"sys:wiiu", "wiiu", "c1dde7478c16c56c82a163d727f0aeb52360c0fd9a478912e99f26d37bd3937a"},
    {"sys:mastersystem", "mastersystem", "fadd6fdc85121c1a0ab34dba622cc6fe78117e3095bc4801d2e9ab6a78b918ab"},
    {"sys:megadrive", "megadrive", "3e5c1d3c998600a5f022ca7d671946d66a1c0d68c4c0b96b4854504b34488d99"},
    {"sys:gamegear", "gamegear", "882989382887f1c099516edda8d835aa4943919cbfb755984bb3cf21aeada88c"},
    {"sys:sega32x", "sega32x", "6c43ec5e546a4ae2d7646170bcf5d28082a5366d10c43037e8ff1e9fbe17b4b7"},
    {"sys:segacd", "segacd", "9ca8f950f6a8757602d0d50d77da0dd94213000876e6840fd3c4fc9558592e57"},
    {"sys:saturn", "saturn", "56c095dd5b098cb7c06a9a0e86dd64f67d1b89d317afabc1a7315a7fd1296c1e"},
    {"sys:dreamcast", "dreamcast", "663d4d820c99eec39d781534a59a8d50d9766a10e6ce5c52d269465249e04166"},
    {"sys:pcengine", "pcengine", "d0f8fa9e230e0346e1dd24e10e2478a602bf839163fb73c97f6399db7dfaad98"},
    {"sys:supergrafx", "supergrafx", "411ee2561855a037df3041ad771f1056b461a05076a50aab8b5b3f94a0caaea9"},
    {"sys:pc88", "pc88", "c841a8da2e2aaf0f94314c2f2470aec0b6e30d8d8e946c8a8c82cabf8b9914f3"},
    {"sys:pc98", "pc98", "4f17ea4201295f9a9db96497586df1803a190e3e76df2e5a04325213bba9fa95"},
    {"sys:atari2600", "atari2600", "cad95748ccacd904b0310ec992451f2d0c07fb6b429e73bd6f56ffa9a2ba3514"},
    {"sys:atari5200", "atari5200", "9450dc77b7236cfdee1aa3e62641a24e564b71697ab14441fdeec7c7d0fc34b4"},
    {"sys:atari7800", "atari7800", "387c470323f0ba4fa3a4ea341b5e9c385b59fe04400e3e4fc7750af0a70acb05"},
    {"sys:atarijaguar", "atarijaguar", "4feb87d314ef71d1567785f6656a86c6f615b499f43dfbc77ba4ddb7f892f139"},
    {"sys:lynx", "atarilynx", "8ef1f871c9c9fffa161bef8136181baa1f375c648b3e7a72d02c3c7da1f22114"},
    {"sys:3do", "3do", "0a9f7f6bc28850e3f02343c79484dddf2213c84934a97079965daa0154f75431"},
    {"sys:amiga", "amiga", "c784bcabbc6c181943e1e3124e37447a3023296aad82cec8e4859b3543c3fe2d"},
    {"sys:amigawhdgames", "amiga", "c784bcabbc6c181943e1e3124e37447a3023296aad82cec8e4859b3543c3fe2d"},
    {"sys:amigawhddemos", "amiga", "c784bcabbc6c181943e1e3124e37447a3023296aad82cec8e4859b3543c3fe2d"},
    {"sys:c64", "c64", "5e9b482e674a2e79bc69cd1aff70c28c3c0a77bdc843e40e01434946d2dc3e45"},
    {"sys:msx", "msx", "e61e55a70d820f032583a3a0405e7418210d720129acf22714579c7d822886b2"},
    {"sys:msx2", "msx2", "3eb6b7b3b7b232c0f57da9c3f2ebadb447ae5aa06bfa3566d457302e2beca0de"},
    {"sys:ngp", "ngp", "72eb31ae906d41186cafb31ed8fbb9b208ac0311af310aa5ef6ae2710367f40a"},
    {"sys:ngpc", "ngpc", "395637d038f3021f1a906bd1b43a6d192575cd88e97cb8cf108207b13ba17400"},
    {"sys:wswan", "wonderswan", "f69e3366d1c9d9a94c8af53644345a8e12b9281a9c3982e950c15ed7fc589e6e"},
    {"sys:wswanc", "wonderswancolor", "cf04b101117aa25dbf3f10522100a7f2b6da0332036b5c0d10e072d21cdb10c2"},
    {"sys:odyssey2", "odyssey2", "9d322c399438c8cad599c2f1c11d8e81d78785b4f96acb07d68ef3394b2b2686"},
    {"sys:zxspectrum", "zxspectrum", "1fc91d76e6ce8903ef0f5a7d823e0b3dcef5d5adae8c2e321813aa2640a1a7e2"},
    {"sys:xbox", "xbox", "c28c8d8fc1a1d336e6cf5079b4e37690c7a5e452390fd0d4ba30e3d9695d587e"},
    {"sys:xbox360", "xbox360", "f4f86000a0db47b38b056fea27e9b60f0a9d8668a503685f2557c5a7cedab710"},
    {"sys:atari800", "atari800", "94ac1e31cc78702d037fb895ea683f3e5547f9e52c40dccfe2c10c56a23b2c55"},
    {"sys:atarist", "atarist", "865b417de25b3c46998e551ef5f4c0d6b740d8585d48d7d47af7d3e100efdcfa"},
    {"sys:colecovision", "colecovision", "deb54434714972df6ce545ab50675e47c40b783995e08ff1f0dbe184eddea4aa"},
    {"sys:intellivision", "intellivision",
     "f7d6b8a8d783dc253da862608c42b64243459d590889827d51e540398d517d62"},
    {"sys:vectrex", "vectrex", "83c3578e97ff2510d500b8fabbe39c4fb4aadae0ae2832c742a10ea947cc57b6"},
    {"sys:virtualboy", "virtualboy", "8a126874ab2f2a764099a24b17d169211826c95f06c4c286840e40731b6d8c7d"},
    {"sys:pokemini", "pokemini", "c4d93c4a7b1d9f1329e380bbbfa09181884dd8b261d15b0327f669ab9e471905"},
    {"sys:channelf", "channelf", "e6b140084c1ee2bad65a2e009dcb952ed67e9390779d8aee7a934a0f4f44c9ef"},
    {"sys:supervision", "supervision", "ae40af54bf4a0213bcc8eb7c40cd3b38cd6b3b7621f33fe65611dde737a7b854"},
    {"sys:megaduck", "megaduck", "fe06215dc55e1737dddfb73dbfaa73e671359b007732ab921d0594db4e508578"},
    {"sys:arcadia", "arcadia", "24b2a51b466f0ead30bf2897320b9db0674643f4f8eb3514964e0f606cfd2124"},
    {"sys:scv", "scv", "7a9657f8fe861f0de9b664b3ff3e2ea9adfe4cbab940e3e70ba9173784b993b6"},
    {"sys:gamecom", "gamecom", "2baad9d680062743aa9780999702d0c3b14794e225ec67016816e23b4115e7d4"},
    {"sys:vic20", "vic20", "d72e8efeeb0a5d443224676371e9d4d24dab53fd029ebf087d08130b01b7d52e"},
    {"sys:plus4", "plus4", "a0c8fbfff6e5ad5bfed91465d6d26a3b51866ea19b0ec66bb6de141ed45b8519"},
    {"sys:fbneo", "fbneo", "27cfa34243738a015e68e1e7a4b9171d5709401f059da988fe224768950b7233"},
    {"sys:mame", "mame", "437ad943139ab89d29b7714376df3c408a614e9d9d7cbc33bb3f875d403c1742"},
    {"sys:neogeo", "neogeo", "b8d43d1b46ef4944cd790d06633354ee98321f20fc6a9e06c17abea2eb86fb26"},
    {"src:steam", "steam", "892a366d9c5324a79d3b156ce7e1129c79522caf14d14f2e77038e72b442c7ad"},
});

}  // namespace

std::span<const SystemLogo> system_logos() {
    return kLogos;
}

const SystemLogo* find_system_logo(std::string_view key) {
    const auto it = std::ranges::find(kLogos, key, &SystemLogo::key);
    return it == kLogos.end() ? nullptr : &*it;
}

bool fetch_system_logo(const SystemLogo& logo, const std::filesystem::path& dir, const LogoGet& get) {
    std::error_code ec;
    const auto file = dir / logo.sha256;
    if (std::filesystem::exists(file, ec)) {
        return true;
    }
    const auto body = get(std::string(kBase) + std::string(logo.file) + ".svg");
    if (!body || crypto::to_hex(crypto::sha256(*body)) != logo.sha256) {
        return false;
    }
    std::filesystem::create_directories(dir, ec);
    return !ec && write_atomic(file, *body);
}

}  // namespace es::cli::app
