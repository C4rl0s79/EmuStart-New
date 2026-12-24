#include "es/srv/infra/series_art.hpp"

#include "es/api/dto.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <windows.h>

#include <algorithm>
#include <system_error>

namespace es::srv::infra {

namespace fs = std::filesystem;

namespace {

constexpr std::uint64_t kMaxFile = 16U << 20U;

// Win32 zamiast `std::filesystem` (fałszywy alarm analizatora clang-tidy o enumie). Dowiązania pomijane.
bool read_dir(const fs::path& dir, std::vector<SeriesArtFile>& out) {
    std::error_code ec;
    const std::size_t from = out.size();
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::wstring ext = it->path().extension().wstring();
        WIN32_FILE_ATTRIBUTE_DATA d{};
        if ((ext != L".webp" && ext != L".png" && ext != L".jpg") ||
            GetFileAttributesExW(it->path().c_str(), GetFileExInfoStandard, &d) == 0 ||
            (d.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
            continue;
        }
        const std::uint64_t size = (std::uint64_t{d.nFileSizeHigh} << 32U) | d.nFileSizeLow;
        SeriesArtFile f{common::utf8_of(it->path().stem()), {}, it->path(), size};
        if (size == 0 || size > kMaxFile || !api::valid_series_art_name(f.name)) {
            continue;
        }
        f.id = crypto::to_hex(crypto::sha256(common::utf8_of(it->path()) + '\n' + std::to_string(size) +
                                             '\n' + std::to_string(d.ftLastWriteTime.dwHighDateTime) + '.' +
                                             std::to_string(d.ftLastWriteTime.dwLowDateTime)));
        out.push_back(std::move(f));
    }
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(from), out.end(),
              [](const auto& a, const auto& b) { return a.name < b.name; });
    return !ec || ec == std::errc::no_such_file_or_directory;
}

}  // namespace

std::optional<std::vector<SeriesArtFile>> SeriesArt::list() {
    std::vector<SeriesArtFile> files;
    if (!read_dir(dir_, files) || !read_dir(dir_ / "pack", files)) {
        return std::nullopt;
    }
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
    const auto files =
        list().value_or(std::vector<SeriesArtFile>{});  // serwer uruchomiony ponownie w trakcie pobierania
    const auto it = std::ranges::find(files, id, &SeriesArtFile::id);
    return it != files.end() ? std::optional(*it) : std::nullopt;
}

}  // namespace es::srv::infra
