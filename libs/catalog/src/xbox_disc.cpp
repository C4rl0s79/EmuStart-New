#include "es/catalog/xbox_disc.hpp"

#include <string>
#include <string_view>

namespace es::catalog {

std::uint64_t xbox_game_start(std::istream& image) {
    constexpr std::string_view kMark = "MICROSOFT*XBOX*MEDIA";
    constexpr std::streamoff kMarkAt = 0x10000;     // w obrazie samej gry
    constexpr std::streamoff kGameAt = 0x18300000;  // początek gry na całej płycie
    const auto marked = [&](std::streamoff at) {
        std::string text(kMark.size(), '\0');
        image.clear();
        image.seekg(at);
        return image.read(text.data(), static_cast<std::streamsize>(text.size())) && text == kMark;
    };
    const bool whole = !marked(kMarkAt) && marked(kGameAt + kMarkAt);
    image.clear();
    return whole ? static_cast<std::uint64_t>(kGameAt) : 0;
}

}  // namespace es::catalog
