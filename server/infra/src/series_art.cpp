#include "es/srv/infra/series_art.hpp"

#include "es/api/dto.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <algorithm>
#include <system_error>

namespace es::srv::infra {

namespace fs = std::filesystem;

namespace {

constexpr std::uint64_t kMaxFile = 16U << 20U;

void read_dir(const fs::path& dir, std::vector<SeriesArtFile>& out) {
    std::error_code ec;
    const std::size_t from = out.size();
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code bad;
        const std::string ext = common::utf8_of(it->path().extension());
        if ((ext != ".webp" && ext != ".png" && ext != ".jpg") || !it->is_regular_file(bad) || bad) {
            continue;
        }
        const auto size = it->file_size(bad);
        const auto time = bad ? fs::file_time_type{} : it->last_write_time(bad);
        SeriesArtFile f{common::utf8_of(it->path().stem()), {}, it->path(), size};
        if (bad || size == 0 || size > kMaxFile || !api::valid_series_art_name(f.name)) {
            continue;
        }
        f.id = crypto::to_hex(crypto::sha256(common::utf8_of(it->path()) + '\n' + std::to_string(size) +
                                             '\n' + std::to_string(time.time_since_epoch().count())));
        out.push_back(std::move(f));
    }
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(from), out.end(),
              [](const auto& a, const auto& b) { return a.name < b.name; });
}

}  // namespace

std::vector<SeriesArtFile> SeriesArt::list() {
    std::vector<SeriesArtFile> files;
    read_dir(dir_, files);
    read_dir(dir_ / "pack", files);
    // shortcut: najwyżej `kMaxSeriesArt` obrazów w jednej odpowiedzi; więcej wymaga stronicowania.
    files.resize(std::min(files.size(), api::kMaxSeriesArt));
    const std::scoped_lock lock(mu_);
    files_ = files;
    return files;
}

std::optional<SeriesArtFile> SeriesArt::find(std::string_view id) {
    {
        const std::scoped_lock lock(mu_);
        if (const auto it = std::ranges::find(files_, id, &SeriesArtFile::id); it != files_.end()) {
            return *it;
        }
        if (!files_.empty()) {
            return std::nullopt;
        }
    }
    const auto files = list();  // serwer uruchomiony ponownie w trakcie pobierania
    const auto it = std::ranges::find(files, id, &SeriesArtFile::id);
    return it != files.end() ? std::optional(*it) : std::nullopt;
}

}  // namespace es::srv::infra
