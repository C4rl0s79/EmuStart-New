#pragma once

// Nowa wersja klienta z serwera (8-1, ADR 0015): podpisany opis, pobranie ZIP-a kawałkami i rozpakowanie do
// `<root>/update/new`. Podmianę plików robi `infra::begin_update`.

#include "es/cli/app/enrollment.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace es::cli::app {

// Klucz publiczny wydań (Ed25519). Prywatny leży poza repozytorium (`tools/publish_client.py keygen`).
inline constexpr std::string_view kReleaseKey =
    "e908540083792c1b54baaa02fe282cb9ea0303ce8c4789b1924558f459c6a9ba";

struct ClientRelease {
    std::string version;
    std::uint64_t size = 0;
    std::string sha256;
};

using ProgramVersion = std::array<std::uint32_t, 3>;
[[nodiscard]] std::optional<ProgramVersion> parse_version(std::string_view text);

// Odpowiedź `GET /client/{platform}/release`. Podpis przed odczytem pól; zły podpis, inny program albo opis
// spoza kontraktu → błąd.
[[nodiscard]] ClientResult<ClientRelease> parse_client_release(std::string_view body,
                                                               std::string_view key_hex = kReleaseKey);

class ClientUpdater {
public:
    struct Options {
        std::string key = std::string(kReleaseKey);
        std::string installed;              // pusty = wersja tego programu
        std::uint64_t piece = 8ULL << 20U;  // jeden zakres `Range`
    };

    ClientUpdater(Session& session, std::filesystem::path root)
        : ClientUpdater(session, std::move(root), Options{}) {}
    ClientUpdater(Session& session, std::filesystem::path root, Options options);

    // nullopt = serwer nie ma wydania nowszego od tego programu.
    [[nodiscard]] ClientResult<std::optional<ClientRelease>> check();

    // Pobiera (przerwane wznawia), sprawdza SHA-256 i rozpakowuje do `update/new`.
    [[nodiscard]] ClientResult<void> download(
        const ClientRelease& release,
        const std::function<void(std::uint64_t done, std::uint64_t total)>& progress,
        const std::function<bool()>& cancelled, const std::function<void()>& unpacking = {});

private:
    Session* session_;
    std::filesystem::path root_;
    Options options_;
};

}  // namespace es::cli::app
