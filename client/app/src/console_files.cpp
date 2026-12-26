#include "es/cli/app/console_files.hpp"

#include "es/archive/archive_extractor.hpp"
#include "es/cli/app/emu_config.hpp"
#include "es/common/path.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <fstream>
#include <system_error>
#include <utility>

namespace es::cli::app {

namespace fs = std::filesystem;

namespace {

struct ConsoleFile {
    std::string_view family;
    const char* file;
    bool required;
    const char* installed;  // co powstaje w folderze emulatora po instalacji albo kopii
    const wchar_t*
        argument;  // instaluje program emulatora; nullptr = zwykła kopia; "" = emulator czyta plik sam
};

// Zgodne z polem `firmware` w `server/data/emulators.json`.
constexpr std::array kFiles{
    ConsoleFile{"xemu", "mcpx_1.0.bin", true, "", L""},
    ConsoleFile{"xemu", "Complex_4627.bin", true, "", L""},
    ConsoleFile{"rpcs3", "PS3UPDAT.PUP", true, "dev_flash/vsh/etc/version.txt", L"--headless --installfw"},
    ConsoleFile{"vita3k", "PSVUPDAT.PUP", true, "portable/fs/vs0/vsh", L"--firmware"},
    ConsoleFile{"vita3k", "PSP2UPDAT.PUP", false, "portable/fs/sa0/data/font", L"--firmware"},
    ConsoleFile{"eden", "prod.keys", true, "user/keys/prod.keys", nullptr},
    ConsoleFile{"citron", "prod.keys", true, "user/keys/prod.keys", nullptr},
};

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

ClientResult<void> make_disk(const ConsoleSetup& s) {
    std::error_code ec;
    if (fs::exists(s.disk, ec)) {
        return {};  // są na nim zapisy gracza
    }
    fs::path fresh = s.disk;
    fresh += ".tmp";
    fs::remove_all(fresh, ec);
    fs::create_directories(fresh, ec);
    if (ec) {
        return fail(ClientErrc::disk, "dysk konsoli: " + ec.message());
    }
    const fs::path zip = s.extractor.parent_path() / "xbox_hdd.qcow2.zip";
    archive::ExtractLimits limits;
    limits.max_ratio = 2000;  // pusty dysk: 4,5 MB z 68 KB
    if (const auto r = archive::ArchiveExtractor(s.extractor).extract(zip, fresh, limits); !r) {
        return fail(ClientErrc::disk, "dysk konsoli: " + r.error());
    }
    fs::rename(fresh / "xbox_hdd.qcow2", s.disk, ec);
    if (ec) {
        return fail(ClientErrc::disk, "dysk konsoli: " + ec.message());
    }
    fs::remove_all(fresh, ec);
    return {};
}

}  // namespace

std::string xemu_disc(const fs::path& image) {
    constexpr std::string_view kMark = "MICROSOFT*XBOX*MEDIA";
    constexpr std::streamoff kMarkAt = 0x10000;     // w obrazie samej gry
    constexpr std::streamoff kGameAt = 0x18300000;  // początek gry na całej płycie
    std::ifstream in(image, std::ios::binary);
    const auto marked = [&](std::streamoff at) {
        std::string text(kMark.size(), '\0');
        in.clear();
        in.seekg(at);
        return in.read(text.data(), static_cast<std::streamsize>(text.size())) && text == kMark;
    };
    std::string path = common::utf8_of(image);
    if (marked(kMarkAt) || !marked(kGameAt + kMarkAt)) {
        return path;
    }
    const boost::json::object disc{{"driver", "raw"},
                                   {"offset", static_cast<std::int64_t>(kGameAt)},
                                   {"file", boost::json::object{{"driver", "file"}, {"filename", path}}}};
    return std::format("json:{}", boost::json::serialize(disc));
}

std::string console_files_dir(std::string_view family) {
    return std::ranges::contains(kFiles, family, &ConsoleFile::family) ? std::string(family) : "all";
}

ClientResult<void> prepare_console(const ConsoleSetup& setup, const RunIn& run,
                                   const std::function<void(const std::string&)>& stage) {
    const fs::path emulator = setup.emulator_exe.parent_path();
    std::error_code ec;
    for (const ConsoleFile& f : kFiles) {
        if (f.family != setup.family) {
            continue;
        }
        const fs::path target = emulator / f.installed;
        const bool from_package = f.argument != nullptr && *f.argument == L'\0';
        // Znacznik zostaje po przerwanej instalacji: część plików już jest, a gry by nie ruszyły.
        const fs::path unfinished = emulator / (std::string(f.file) + ".instalacja");
        if (!from_package && fs::exists(target, ec) && !fs::exists(unfinished, ec)) {
            continue;
        }
        const fs::path file = setup.files / f.file;
        if (!fs::exists(file, ec)) {
            if (!f.required) {
                continue;
            }
            return fail(
                ClientErrc::protocol,
                std::string("Ta gra potrzebuje pliku systemowego konsoli, którego nie ma na serwerze: ") +
                    f.file + ". Dodaje go administrator serwera w panelu, w dziale „BIOS-y”.");
        }
        if (from_package) {
            continue;
        }
        if (stage) {
            stage("Przygotowanie oprogramowania konsoli, tylko za pierwszym razem");
        }
        if (f.argument == nullptr) {
            fs::create_directories(target.parent_path(), ec);
            if (!ec) {
                fs::copy_file(file, target, ec);
            }
            if (ec) {
                return fail(ClientErrc::disk, std::string("plik systemowy ") + f.file + ": " + ec.message());
            }
            continue;
        }
        // Bez trybu przenośnego oprogramowanie trafiłoby do profilu Windows.
        if (const auto r = ensure_portable_mode(emulator, setup.family); !r) {
            return fail(ClientErrc::disk, "folder emulatora: " + r.error());
        }
        fs::remove_all(target, ec);
        if (!std::ofstream(unfinished)) {
            return fail(ClientErrc::disk, std::string("folder emulatora: nie można zapisać ") + f.file);
        }
        // RPCS3 kończy udaną instalację kodem 127, a 1 to instalacja przerwana po limicie czasu.
        const auto ran =
            run(setup.emulator_exe, std::wstring(f.argument) + L" \"" + file.wstring() + L"\"", emulator);
        if (!ran.launched || ran.exit_code == 1 || !fs::exists(target, ec)) {
            return fail(
                ClientErrc::protocol,
                std::string("Nie udało się przygotować oprogramowania konsoli z pliku ") + f.file +
                    ". Plik na serwerze może być uszkodzony. Powiedz o tym administratorowi serwera.");
        }
        fs::remove(unfinished, ec);
    }
    return setup.family == "xemu" ? make_disk(setup) : ClientResult<void>{};
}

}  // namespace es::cli::app
