#include "es/cli/app/gog_redist.hpp"

#include "es/common/path.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <system_error>

namespace es::cli::app {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

struct Args {
    std::string_view prefix;  // id zależności GOG, małe litery; `_x64` i podobne końcówki pasują
    std::wstring_view arguments;
};

// shortcut: argumenty według dokumentacji instalatorów, sprawdzone tylko testami; okno instalatora jest
// widoczne, więc zły argument kończy się pytaniem w oknie, a nie zawieszeniem. Rozszerzać z wydaniem klienta.
constexpr std::array kArgs{
    Args{"msvc2005", L"/q"},
    Args{"msvc2008", L"/q"},
    Args{"msvc2010", L"/q /norestart"},
    Args{"msvc2012", L"/install /quiet /norestart"},
    Args{"msvc2013", L"/install /quiet /norestart"},
    Args{"msvc2015", L"/install /quiet /norestart"},
    Args{"msvc2017", L"/install /quiet /norestart"},
    Args{"msvc2019", L"/install /quiet /norestart"},
    Args{"msvc2022", L"/install /quiet /norestart"},
    Args{"directx", L"/silent"},
    Args{"openal", L"/s"},
    Args{"dotnet", L"/q /norestart"},
    Args{"physx", L"-s"},  // `.exe` starego PhysX; `.msi` idzie przez msiexec bez tych argumentów
    Args{"xna", L""},      // tylko `.msi`
};

constexpr std::array<std::string_view, 2> kSigners{"Microsoft Corporation", "NVIDIA Corporation"};

struct KnownHash {
    std::string_view id;
    std::string_view sha256;
};
// Instalatory bez podpisu z allowlisty, dopisywane z wydaniem klienta. Na razie pusta.
constexpr std::array<KnownHash, 0> kHashes{};

}  // namespace

std::optional<std::wstring> redist_arguments(std::string_view id) {
    const std::string l = lower(id);
    for (const Args& a : kArgs) {
        if (l.starts_with(a.prefix)) {
            return std::wstring(a.arguments);
        }
    }
    return std::nullopt;
}

std::optional<fs::path> redist_installer(const fs::path& dir) {
    std::error_code ec;
    std::optional<fs::path> found;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_symlink(ec)) {
            it.disable_recursion_pending();
            continue;
        }
        const std::string ext = lower(common::utf8_of(it->path().extension()));
        if (!it->is_regular_file(ec) || (ext != ".exe" && ext != ".msi")) {
            continue;
        }
        if (found) {
            return std::nullopt;  // dwa instalatory: nie zgadujemy, który uruchomić
        }
        found = it->path();
    }
    return ec ? std::nullopt : found;
}

bool redist_exit_ok(std::uint32_t code) {
    return code == 0 || code == 3010 || code == 1638;
}

bool trusted_signer(std::string_view subject) {
    return std::ranges::find(kSigners, subject) != kSigners.end();
}

bool known_sha256(std::string_view id, std::string_view sha256_hex) {
    const std::string l = lower(id);
    return std::ranges::any_of(kHashes,
                               [&](const KnownHash& h) { return h.id == l && h.sha256 == sha256_hex; });
}

}  // namespace es::cli::app
