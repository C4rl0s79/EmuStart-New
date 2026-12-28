#include "es/cli/app/rom_prepare.hpp"

#include "es/archive/archive_extractor.hpp"
#include "es/cli/app/emu_config.hpp"
#include "es/common/path.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <map>
#include <regex>
#include <set>
#include <tuple>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// Rozszerzenie małymi literami bez kropki.
std::string ext_of(std::string_view path) {
    const std::string_view name = path.substr(path.rfind('/') + 1);
    const std::size_t dot = name.rfind('.');
    return dot == std::string_view::npos ? std::string() : lower(name.substr(dot + 1));
}

template <std::size_t N>
bool one_of(const std::array<std::string_view, N>& list, std::string_view v) {
    return std::ranges::find(list, v) != list.end();
}

constexpr std::array<std::string_view, 8> kTracks{"bin", "raw", "wav", "sub", "ape", "flac", "ogg", "mp3"};
constexpr std::array<std::string_view, 9> kFloppies{"ipf", "adf", "adz", "dms", "fdi",
                                                    "d64", "st",  "msa", "dsk"};
constexpr std::array<std::string_view, 24> kCompanions{
    "msu", "pcm", "bps",  "ips", "ups",  "xdelta", "bml", "xml", "txt", "nfo", "diz", "md",
    "pdf", "jpg", "jpeg", "png", "sha1", "md5",    "sfv", "cfg", "ini", "sav", "srm", "m3u"};

// „Gra (Disk 10)” po „Gra (Disk 9)”; bez numeru na początku, dalej alfabetycznie.
std::pair<int, std::string> disc_order(const std::string& path) {
    static const std::regex kDisc(R"(\((?:disk|disc|side|cd)\s*(\d{1,3}))", std::regex::icase);
    const std::string name = path.substr(path.rfind('/') + 1);
    std::smatch m;
    int number = 0;
    if (std::regex_search(name, m, kDisc)) {
        const std::string digits = m[1].str();
        std::from_chars(digits.data(), digits.data() + digits.size(), number);
    }
    return {number, lower(path)};
}

void sort_discs(std::vector<std::string>& files) {
    std::ranges::sort(files, {}, disc_order);
}

std::vector<fs::path> joined(const fs::path& dir, const std::vector<std::string>& files) {
    std::vector<fs::path> out;
    out.reserve(files.size());
    for (const std::string& f : files) {
        out.push_back(dir / common::path_of(f));
    }
    return out;
}

std::expected<PreparedRom, std::string> unpack(const RomSource& s, const fs::path& archive_file,
                                               const std::vector<archive::ArchiveEntry>& entries) {
    const fs::path out_dir = s.work_dir / "rom";
    std::error_code ec;
    fs::remove_all(out_dir, ec);
    fs::create_directories(out_dir, ec);
    if (ec) {
        return std::unexpected("katalog roboczy gry: " + ec.message());
    }
    // Pliki gracza z jego serwera; obraz płyty bywa większy i lepiej spakowany niż paczka emulatora.
    archive::ExtractLimits limits;
    limits.max_bytes = 128ULL << 30U;
    limits.max_ratio = 2000;
    limits.timeout = std::chrono::minutes(30);
    if (auto r = archive::ArchiveExtractor(s.extractor).extract(archive_file, out_dir, limits); !r) {
        return std::unexpected("rozpakowanie gry: " + r.error());
    }
    std::vector<std::string> files;
    std::map<std::string, std::uint64_t> sizes;
    for (const archive::ArchiveEntry& e : entries) {
        if (!e.is_dir) {
            files.push_back(e.path);
            std::ranges::replace(files.back(), '\\', '/');
            sizes[files.back()] = e.size;
        }
    }
    if (s.snes_msu1) {
        std::erase_if(files, [](const std::string& file) {
            const auto ext = ext_of(file);
            return ext != "sfc" && ext != "smc";
        });
        if (files.empty()) {
            return std::unexpected("w archiwum SNES MSU-1 nie ma pliku gry .sfc lub .smc");
        }
    }
    std::vector<std::string> picked = pick_roms(files, s.exts);
    if (picked.empty()) {
        if (files.size() != 1) {
            return std::unexpected(
                "w archiwum nie ma pliku gry, są tylko pliki dodatkowe (np. muzyka). Dołóż ROM do archiwum.");
        }
        picked = files;
    }
    std::vector<std::string> floppies;
    std::ranges::copy_if(picked, std::back_inserter(floppies),
                         [](const std::string& f) { return one_of(kFloppies, ext_of(f)); });
    if (!floppies.empty()) {
        sort_discs(floppies);
        PreparedRom out{out_dir / common::path_of(floppies.front()), {}};
        if (floppies.size() > 1) {
            out.discs = joined(out_dir, floppies);
        }
        return out;
    }
    picked = disc_entries(picked);
    // Największy plik to gra.
    const auto size = [&](const std::string& f) { return sizes.at(f); };
    return PreparedRom{out_dir / common::path_of(*std::ranges::max_element(picked, {}, size)), {}};
}

}  // namespace

std::optional<std::string> pick_emulator_exe(const std::vector<std::string>& files, std::string_view family) {
    static const std::regex kSkip("unins|updater|setup|crash|tool|chdman|-room$|vcredist|dxsetup",
                                  std::regex::icase);
    static const std::regex kOld(R"((^|[/_\-\s.])(old|backup|bak)($|[/_\-\s.]))", std::regex::icase);
    std::optional<std::string> best;
    const auto rank = [](const std::string& p) {
        return std::tuple(std::ranges::count(p, '/'), p.size(), p);
    };
    for (const std::string& f : files) {
        if (ext_of(f) != "exe") {
            continue;
        }
        const std::size_t slash = f.rfind('/');
        const std::string name = f.substr(slash + 1);
        const std::string stem = name.substr(0, name.size() - 4);
        const std::string dir = slash == std::string::npos ? std::string() : f.substr(0, slash);
        if (std::regex_search(stem, kSkip) || std::regex_search(dir, kOld) || emu_family(name) != family) {
            continue;
        }
        if (!best || rank(f) < rank(*best)) {
            best = f;
        }
    }
    return best;
}

std::vector<std::string> disc_entries(const std::vector<std::string>& files) {
    const auto stem = [](const std::string& f) { return lower(f.substr(0, f.rfind('.'))); };
    std::set<std::string> ccd;
    for (const std::string& f : files) {
        if (ext_of(f) == "ccd") {
            ccd.insert(stem(f));
        }
    }
    std::vector<std::string> out;
    for (const std::string& f : files) {
        const std::string ext = ext_of(f);
        if (!one_of(kTracks, ext) && !(ext == "img" && ccd.contains(stem(f)))) {
            out.push_back(f);
        }
    }
    if (out.empty()) {
        out = files;
    }
    sort_discs(out);
    return out;
}

std::vector<std::string> pick_roms(const std::vector<std::string>& files,
                                   const std::vector<std::string>& exts) {
    std::vector<std::string> out;
    std::ranges::copy_if(files, std::back_inserter(out), [&](const std::string& f) {
        return std::ranges::find(exts, ext_of(f)) != exts.end();
    });
    if (out.empty()) {
        std::ranges::copy_if(files, std::back_inserter(out),
                             [](const std::string& f) { return !one_of(kCompanions, ext_of(f)); });
    }
    return out;
}

std::expected<PreparedRom, std::string> prepare_rom(const RomSource& s) {
    const fs::path main = s.dir / common::path_of(s.entry);
    const std::string ext = ext_of(s.entry);
    if ((ext == "zip" || ext == "7z") && !s.arcade && (s.snes_msu1 || s.disc_count == 1)) {
        const auto entries =
            archive::ArchiveExtractor(s.extractor).list(main, std::chrono::milliseconds(120'000));
        if (!entries) {
            return std::unexpected("archiwum gry: " + entries.error());
        }
        const auto count = std::ranges::count(*entries, false, &archive::ArchiveEntry::is_dir);
        if (count == 0) {
            return std::unexpected("archiwum gry jest puste");
        }
        // RetroArch czyta archiwum sam, ale wyjmuje z niego tylko ROM: paczka z plikami towarzyszącymi
        // (muzyka MSU-1) musi leżeć rozpakowana w jednym folderze.
        if (s.snes_msu1 || count > 1 || !emu_zip_native(s.emulator)) {
            return unpack(s, main, *entries);
        }
        return PreparedRom{main, {}};
    }
    if (ext == "m3u") {
        if (emu_supports_m3u(s.emulator)) {
            return PreparedRom{main, {}};
        }
        std::vector<std::string> rest;
        std::ranges::copy_if(s.files, std::back_inserter(rest),
                             [](const std::string& f) { return ext_of(f) != "m3u"; });
        const auto discs = disc_entries(rest);
        return PreparedRom{discs.empty() ? main : s.dir / common::path_of(discs.front()), {}};
    }
    if (s.disc_count > 1) {
        return PreparedRom{main, joined(s.dir, disc_entries(s.files))};
    }
    return PreparedRom{main, {}};
}

}  // namespace es::cli::app
