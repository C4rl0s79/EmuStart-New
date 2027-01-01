#pragma once

// Podpisany opis wydania klienta albo serwera `{release, signature}` (8-1…8-3, ADR 0015): serwer sprawdza go
// przed pobraniem wydania z GitHuba i przed instalacją, klient przed instalacją. `release` to tekst JSON,
// podpis obejmuje jego bajty.

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace es::manifest {

// Klucz publiczny wydań (Ed25519). Prywatny leży poza repozytorium (`tools/publish_client.py keygen`).
inline constexpr std::string_view kReleaseKey =
    "e908540083792c1b54baaa02fe282cb9ea0303ce8c4789b1924558f459c6a9ba";

// Dłuższy opis jest odrzucany: podpis nie obejmuje tego, co ktoś dopisał obok pola `release`.
inline constexpr std::size_t kMaxClientRelease = 16384;

inline constexpr std::string_view kClientProduct = "es-client";
inline constexpr std::string_view kServerProduct = "es-server";
#ifdef __ANDROID__
inline constexpr std::string_view kCurrentPlatform = "android";
#else
inline constexpr std::string_view kCurrentPlatform = "windows";
#endif

struct ClientRelease {
    std::string version;
    std::uint64_t size = 0;
    std::string sha256;
    std::string file;        // sama nazwa paczki, bez ścieżki
    std::string server_min;  // najstarszy serwer, z którym ten klient działa; pusty = opis go nie podaje
};

using ProgramVersion = std::array<std::uint32_t, 3>;
[[nodiscard]] std::optional<ProgramVersion> parse_version(std::string_view text);

// Pola opisu bez sprawdzania podpisu (serwer podaje opis dalej, podpis sprawdza klient).
[[nodiscard]] std::expected<ClientRelease, std::string> read_client_release(
    std::string_view document, std::string_view platform = "windows");

// Najpierw podpis, potem pola.
[[nodiscard]] std::expected<ClientRelease, std::string> parse_client_release(
    std::string_view document, std::string_view key_hex = kReleaseKey,
    std::string_view product = kClientProduct, std::string_view platform = kCurrentPlatform);

}  // namespace es::manifest
