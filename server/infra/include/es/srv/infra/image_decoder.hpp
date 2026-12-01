#pragma once

// Klient procesu `es-imgdec` (ADR 0020, THREAT-MODEL T-65, T-66). Bajty obrazu z internetu dekoduje wyłącznie
// osobny proces w AppContainer bez uprawnień: bez sieci i bez dostępu do plików poza programem. Proces ma Job
// Object z limitem pamięci i jednym procesem oraz limit czasu. Wynik to zawsze ponownie kodowany WebP, gotowy
// dla `MediaStore::add`. Tylko Windows.

#include "es/api/enums.hpp"
#include "es/srv/infra/media_store.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace es::srv::infra {

struct DecodeRequest {
    int orig_max = 2000;                    // `orig`: dłuższy bok (ADR 0020)
    std::vector<api::MediaVariant> widths;  // dodatkowe warianty szerokości (`w256` … `w3840`)
    std::chrono::milliseconds timeout{20'000};
    std::size_t memory_limit = std::size_t{512} << 20U;
};

// Surowy wynik procesu (testy izolacji i diagnostyka).
struct ProcessRun {
    int exit_code = -1;
    bool timed_out = false;
    std::string out;  // stdout
};

class ImageDecoder {
public:
    // `exe` = pełna ścieżka `es-imgdec.exe`.
    explicit ImageDecoder(std::filesystem::path exe) : exe_(std::move(exe)) {}

    // `invalid` z kodem procesu w komunikacie (`invalid`, `too_large`, `unsupported`, `timeout`, `internal`),
    // `io_error` gdy procesu nie da się uruchomić.
    [[nodiscard]] MediaResult<ReencodedImage> decode(std::span<const std::uint8_t> bytes,
                                                     const DecodeRequest& request = {});

    // Uruchomienie z dowolnymi argumentami w tej samej izolacji.
    [[nodiscard]] MediaResult<ProcessRun> run(std::span<const std::uint8_t> input,
                                              const std::vector<std::wstring>& args,
                                              std::chrono::milliseconds timeout,
                                              std::size_t memory_limit = std::size_t{512} << 20U);

private:
    std::filesystem::path exe_;
};

}  // namespace es::srv::infra
