#pragma once

// Operacje na plikach, których `std::filesystem` nie daje tak samo na Windows i Androidzie.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace es::common {

// Dowiązanie symboliczne, junction albo inny punkt ponownej analizy; nullopt = nie ma takiego pliku.
[[nodiscard]] std::optional<bool> link_state(const std::filesystem::path& path);
[[nodiscard]] inline bool is_link(const std::filesystem::path& path) {
    return link_state(path).value_or(false);
}

struct FileStamp {
    std::uint64_t size = 0;
    std::uint64_t ticks = 0;  // czas zmiany: setki nanosekund od 1601 r. (jak FILETIME), wszędzie tak samo
    bool directory = false;
    friend bool operator==(const FileStamp&, const FileStamp&) = default;
};
inline constexpr std::int64_t kTicksTo1970 = 116'444'736'000'000'000;
[[nodiscard]] std::optional<FileStamp> file_stamp(const std::filesystem::path& file);
[[nodiscard]] bool set_file_ticks(const std::filesystem::path& file, std::uint64_t ticks);

// Zmiana nazwy z zastąpieniem, na nośniku zanim funkcja wróci. `copy` pozwala przenieść plik między dyskami.
[[nodiscard]] std::error_code move_durable(const std::filesystem::path& from, const std::filesystem::path& to,
                                           bool copy = false);

// Małe litery także spoza ASCII, znak po znaku (tak porównuje nazwy Windows).
[[nodiscard]] std::wstring lower_case(std::wstring text);

}  // namespace es::common
