// es-extract (Etap 6b-2, ADR 0004 T-27): izolowany ekstraktor archiwów na libarchive.
// Zapis własnym kodem przez `safe_join`; odrzuca path traversal, symlinki, hardlinki, urządzenia i wpisy
// szyfrowane; wymusza limity rozmiaru, liczby plików i współczynnika kompresji.

#include "es/common/path.hpp"
#include "es/common/version.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace json = boost::json;

struct Limits {
    std::uint64_t max_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;  // 4 GiB
    std::uint64_t max_files = 50'000ULL;
    std::uint64_t max_ratio = 200ULL;
};

struct ArchiveDeleter {
    void operator()(archive* a) const noexcept {
        if (a != nullptr) {
            archive_read_free(a);
        }
    }
};
using ArchivePtr = std::unique_ptr<archive, ArchiveDeleter>;

// Normalizuje ścieżkę z archiwum i sprawdza, że mieści się bezpiecznie w `dest` (brak `..`, dysku, znaków
// sterujących).
std::optional<fs::path> safe_join(const fs::path& dest, std::string_view raw) {
    if (raw.empty()) {
        return std::nullopt;
    }
    std::string norm(raw);
    std::ranges::replace(norm, '\\', '/');
    if (norm.front() == '/' || (norm.size() >= 2 && norm[1] == ':')) {
        return std::nullopt;
    }
    fs::path rel;
    std::size_t pos = 0;
    while (pos < norm.size()) {
        const std::size_t slash = norm.find('/', pos);
        const std::string_view seg = slash == std::string::npos
                                         ? std::string_view(norm).substr(pos)
                                         : std::string_view(norm).substr(pos, slash - pos);
        pos = slash == std::string::npos ? norm.size() : slash + 1;
        if (seg.empty() || seg == ".") {
            continue;
        }
        if (seg == "..") {
            return std::nullopt;
        }
        if (seg.back() == '.' || seg.back() == ' ') {
            return std::nullopt;
        }
        // Zarezerwowane nazwy urządzeń Windows (CON, PRN, AUX, NUL, COM1..9, LPT1..9).
        const auto dot = seg.find('.');
        std::string stem(dot == std::string_view::npos ? seg : seg.substr(0, dot));
        std::ranges::transform(stem, stem.begin(),
                               [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
            (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) && stem[3] >= '1' &&
             stem[3] <= '9')) {
            return std::nullopt;
        }
        for (const unsigned char ch : seg) {
            if (ch < 0x20U || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' ||
                ch == '|') {
                return std::nullopt;
            }
        }
        rel /= es::common::path_of(seg);
    }
    if (rel.empty()) {
        return std::nullopt;
    }
    return dest / rel;
}

std::optional<std::uint64_t> parse_u64(std::string_view s) {
    std::uint64_t v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size()) {
        return std::nullopt;
    }
    return v;
}

std::optional<std::uint64_t> file_size_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) {
        return std::nullopt;
    }
    const auto sz = in.tellg();
    if (sz < 0) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(sz);
}

int run_archive(bool do_extract, const fs::path& src, const fs::path& dest, const Limits& cap) {
    const auto archive_bytes = file_size_bytes(src);
    if (!archive_bytes) {
        std::cerr << "es-extract: nie można otworzyć archiwum\n";
        return 2;
    }

    ArchivePtr a(archive_read_new());
    if (!a) {
        std::cerr << "es-extract: archive_read_new failed\n";
        return 2;
    }
    archive_read_support_filter_all(a.get());
    archive_read_support_format_all(a.get());

#ifdef _WIN32
    const int open_rc = archive_read_open_filename_w(a.get(), src.c_str(), 65536);
#else
    const int open_rc = archive_read_open_filename(a.get(), es::common::utf8_of(src).c_str(), 65536);
#endif
    if (open_rc != ARCHIVE_OK) {
        std::cerr << "es-extract: otwarcie archiwum: "
                  << (archive_error_string(a.get()) != nullptr ? archive_error_string(a.get()) : "błąd")
                  << '\n';
        return 2;
    }

    if (do_extract) {
        std::error_code ec;
        fs::create_directories(dest, ec);
        if (ec) {
            std::cerr << "es-extract: nie można utworzyć katalogu docelowego\n";
            return 2;
        }
    }

    json::array listed;
    std::uint64_t total_files = 0;
    std::uint64_t total_bytes = 0;
    archive_entry* entry = nullptr;

    while (true) {
        const int r = archive_read_next_header(a.get(), &entry);
        if (r == ARCHIVE_EOF) {
            break;
        }
        if (r != ARCHIVE_OK && r != ARCHIVE_WARN) {
            std::cerr << "es-extract: nagłówek archiwum: "
                      << (archive_error_string(a.get()) != nullptr ? archive_error_string(a.get()) : "błąd")
                      << '\n';
            return 3;
        }

        if (archive_entry_is_encrypted(entry) != 0) {
            std::cerr << "es-extract: odrzucono szyfrowany wpis\n";
            return 4;
        }
        if (archive_entry_hardlink(entry) != nullptr || archive_entry_symlink(entry) != nullptr) {
            std::cerr << "es-extract: odrzucono dowiązanie (symlink/hardlink)\n";
            return 4;
        }
        const auto ftype = archive_entry_filetype(entry);
        if (ftype != AE_IFREG && ftype != AE_IFDIR) {
            std::cerr << "es-extract: odrzucono niedozwolony typ wpisu\n";
            return 4;
        }

        const char* raw_utf8 = archive_entry_pathname_utf8(entry);
        if (raw_utf8 == nullptr) {
            raw_utf8 = archive_entry_pathname(entry);
        }
        if (raw_utf8 == nullptr) {
            std::cerr << "es-extract: wpis bez nazwy\n";
            return 4;
        }

        const auto safe = safe_join(do_extract ? dest : fs::path("."), raw_utf8);
        if (!safe) {
            std::cerr << "es-extract: odrzucono niebezpieczną ścieżkę: " << raw_utf8 << '\n';
            return 4;
        }

        if (++total_files > cap.max_files) {
            std::cerr << "es-extract: przekroczono maksimum liczby plików\n";
            return 5;
        }

        const std::int64_t esize = archive_entry_size(entry);
        if (esize < 0) {
            std::cerr << "es-extract: ujemny rozmiar wpisu\n";
            return 4;
        }

        if (!do_extract) {
            listed.push_back(json::object{
                {"path", std::string(raw_utf8)}, {"size", esize}, {"is_dir", ftype == AE_IFDIR}});
            archive_read_data_skip(a.get());
            continue;
        }

        if (ftype == AE_IFDIR) {
            std::error_code ec;
            fs::create_directories(*safe, ec);
            if (ec) {
                std::cerr << "es-extract: nie można utworzyć podkatalogu\n";
                return 6;
            }
            continue;
        }

        std::error_code ec;
        fs::create_directories(safe->parent_path(), ec);
        if (ec) {
            std::cerr << "es-extract: nie można utworzyć katalogu nadrzędnego\n";
            return 6;
        }
        std::ofstream out(*safe, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::cerr << "es-extract: nie można utworzyć pliku wyjściowego\n";
            return 6;
        }

        std::array<char, 65536> buf{};
        while (true) {
            const la_ssize_t n = archive_read_data(a.get(), buf.data(), buf.size());
            if (n == 0) {
                break;
            }
            if (n < 0) {
                std::cerr << "es-extract: błąd dekompresji\n";
                return 3;
            }
            total_bytes += static_cast<std::uint64_t>(n);
            if (total_bytes > cap.max_bytes) {
                std::cerr << "es-extract: przekroczono maksimum rozmiaru danych\n";
                return 5;
            }
            constexpr std::uint64_t kRatioCheckThreshold = 1024ULL * 1024ULL;
            if (total_bytes > kRatioCheckThreshold && *archive_bytes > 0 &&
                total_bytes / *archive_bytes > cap.max_ratio) {
                std::cerr << "es-extract: przekroczono maksimum współczynnika kompresji\n";
                return 5;
            }
            out.write(buf.data(), n);
            if (!out) {
                std::cerr << "es-extract: błąd zapisu pliku\n";
                return 6;
            }
        }
    }

    if (!do_extract) {
        std::cout << json::serialize(listed) << '\n';
    } else {
        std::cout << json::serialize(json::object{{"files", total_files}, {"bytes", total_bytes}}) << '\n';
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc <= 1 || std::string_view(argv[1]) == "--version") {
        std::cout << "es-extract " << es::common::kVersion << '\n';
        return 0;
    }
    const std::string_view mode(argv[1]);
    if (mode == "list" && argc >= 3) {
        return run_archive(false, es::common::path_of(argv[2]), {}, {});
    }
    if (mode == "extract" && argc >= 4) {
        Limits lim;
        for (int i = 4; i + 1 < argc; i += 2) {
            const std::string_view flag(argv[i]);
            const auto val = parse_u64(argv[i + 1]);
            if (!val) {
                std::cerr << "es-extract: nieprawidłowa wartość flagi " << flag << '\n';
                return 1;
            }
            if (flag == "--max-bytes") {
                lim.max_bytes = *val;
            } else if (flag == "--max-files") {
                lim.max_files = *val;
            } else if (flag == "--max-ratio") {
                lim.max_ratio = *val;
            }
        }
        return run_archive(true, es::common::path_of(argv[2]), es::common::path_of(argv[3]), lim);
    }
    std::cerr << "użycie: es-extract [--version | list <archiwum> | extract <archiwum> <cel> "
                 "[--max-bytes N] [--max-files N] [--max-ratio N]]\n";
    return 1;
}
