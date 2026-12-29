#pragma once
// Zadanie `emu_check` (6b-8b): najnowsze wydania potrzebnych emulatorów u wydawców, pobranie paczki na
// serwer, SHA-256 (zgodność z `digest` GitHuba albo TOFU), decyzja ADR 0017 i wpis w `emulator_releases`. Bez
// rozpakowania i pakietów (6b-8c). Rdzenie RetroArcha: wersja z buildbota sprawdzana i paczka pobierana, wpis
// — w 6b-8c (tabela wydań obejmuje tylko emulatory).

#include "es/db/sqlite.hpp"
#include "es/net/public_https.hpp"
#include "es/srv/emu/catalogs.hpp"
#include "es/srv/emu/release_source.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>

namespace es::srv::emu {

struct EmuNet {
    std::function<net::NetResult<net::Response>(const net::PublicRequest&)> send;
    std::function<net::NetResult<net::Response>(const net::PublicRequest&, const std::filesystem::path&,
                                                std::uint64_t)>
        send_to_file;
    std::function<void(const std::string& version)> found;  // nowa wersja programu, tuż przed pobraniem
};

inline constexpr std::uint64_t kMaxEmulatorDownload = std::uint64_t{2} << 30U;  // 2 GiB na paczkę

// Wynik jednej pozycji (linia logu): wersja, stan i co zrobiono.
struct EmuCheckResult {
    std::string item;     // id emulatora albo `core:<nazwa>`
    std::string version;  // najnowsza wersja u wydawcy
    std::string outcome;  // np. „nowe wydanie, czeka na zatwierdzenie”, „bez zmian”, „odrzucone: …”
};

// Biblioteka obrazów .ipf (Amiga) traktowana jak rdzeń: `core:capsimg:stable` (EmustartNXT `CAPSIMG_REPO`).
inline constexpr std::string_view kCapsimg = "capsimg";
inline constexpr std::string_view kRetroarchInfoUrl =
    "https://buildbot.libretro.com/assets/frontend/info.zip";
inline constexpr std::string_view kCapsimgRepo = "FrodeSolheim/capsimg";

[[nodiscard]] api::ReleaseChannel release_channel(const EmulatorDef& emulator) noexcept;
[[nodiscard]] std::string core_package_id(std::string_view core);
// 7-21: klucz ustawienia z nowszą wersją rdzenia `manual`, która czeka na zgodę (rdzenie nie mają wydań w
// bazie).
[[nodiscard]] std::string core_waiting_key(std::string_view core);
[[nodiscard]] api::UpdatePolicy core_policy(const EmulatorCatalog& bootstrap, const std::string& name);
// `<dir>/<pozycja>[/<wersja>]` z nazwami bezpiecznymi dla dysku.
[[nodiscard]] std::filesystem::path download_dir(const std::filesystem::path& dir, std::string_view item,
                                                 std::string_view version);
[[nodiscard]] std::expected<crypto::Sha256Digest, std::string> sha256_file(const std::filesystem::path& file);
// Wersja `current` pakietu (`release.label`) albo pusta.
[[nodiscard]] std::expected<std::string, std::string> package_label(db::Database& db,
                                                                    std::string_view package_id);

// Treść odpowiedzi GET (200).
[[nodiscard]] std::expected<std::string, std::string> fetch_text(const EmuNet& net, const std::string& url);
// Pobranie przez `.part`: przerwane nigdy nie wygląda na kompletne. Zwraca SHA-256 pliku.
[[nodiscard]] std::expected<crypto::Sha256Digest, std::string> download_file(
    const EmuNet& net, const std::string& url, const std::filesystem::path& target,
    const std::optional<crypto::Sha256Digest>& digest, std::uint64_t max_bytes = kMaxEmulatorDownload);

// Najnowsze wydanie pozycji u wydawcy (sieć przez `net.send`).
[[nodiscard]] std::expected<LatestRelease, std::string> latest_release(const EmuNet& net,
                                                                       const EmulatorDef* emulator,
                                                                       std::string_view core);

// `approved` = zgoda administratora na nowszą wersję rdzenia z polityką `manual`.
// Sprawdza pozycję `items[index]`: nowa wersja → pobranie do `<dir>/<pozycja>/<wersja>/<zasób>`, skrót, wpis.
[[nodiscard]] std::expected<EmuCheckResult, std::string> check_item(
    db::Database& db, const EmulatorCatalog& catalog, const EmuNet& net, const std::filesystem::path& dir,
    const NeededItem& item, std::int64_t now_ms, bool approved = false);

}  // namespace es::srv::emu
