#include "es/srv/infra/client_release.hpp"

#include "es/manifest/client_release.hpp"

#include <fstream>

namespace es::srv::infra {

namespace {

constexpr std::size_t kMaxDocument = 16384;

}  // namespace

std::optional<ClientRelease> find_client_release(const std::filesystem::path& clients_dir,
                                                 std::string_view platform) {
    if (platform != "windows") {
        return std::nullopt;
    }
    std::ifstream in(clients_dir / (std::string(platform) + ".json"), std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    ClientRelease out;
    out.document.resize(kMaxDocument);
    in.read(out.document.data(), static_cast<std::streamsize>(out.document.size()));
    out.document.resize(static_cast<std::size_t>(in.gcount()));
    const auto release = manifest::read_client_release(out.document);
    if (!release) {
        return std::nullopt;
    }
    out.version = release->version;
    out.sha256 = release->sha256;
    out.file = clients_dir / release->file;
    // Bez `fs::file_size`: w STL daje fałszywy alarm clang-tidy (EnumCastOutOfRange).
    std::ifstream zip(out.file, std::ios::binary | std::ios::ate);
    out.size = zip ? static_cast<std::uint64_t>(zip.tellg()) : 0;
    if (out.size != release->size) {
        return std::nullopt;
    }
    return out;
}

}  // namespace es::srv::infra
