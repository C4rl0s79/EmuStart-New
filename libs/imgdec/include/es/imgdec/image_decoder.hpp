#pragma once

// Klient procesu `es-imgdec` (ADR 0020, THREAT-MODEL T-65, T-66). Bajty obrazu z internetu dekoduje wyłącznie
// osobny proces w AppContainer bez uprawnień: bez sieci i bez dostępu do plików poza programem. Proces ma Job
// Object z limitem pamięci i jednym procesem oraz limit czasu. Wynik to zawsze ponownie kodowany WebP, gotowy
// dla `MediaStore::add` serwera albo `data/images` klienta. Tylko Windows.

#include "es/api/enums.hpp"
#include "es/crypto/hash.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace es::imgdec {

struct ReencodedVariant {
    api::MediaVariant variant = api::MediaVariant::orig;
    std::vector<std::uint8_t> bytes;  // zakodowany obraz w formacie `ReencodedImage::mime`
};

struct ReencodedImage {
    crypto::Sha256Digest source_sha256{};  // hash bajtów źródłowych: identyfikator grafiki (`media.sha256`)
    std::string mime;                      // image/webp, image/png, image/jpeg
    int w = 0;                             // wymiary wariantu `orig`
    int h = 0;
    bool animated = false;
    std::vector<ReencodedVariant> variants;  // musi zawierać `orig`
};

enum class MediaErrc { invalid, io_error, db_error };

struct MediaError {
    MediaErrc code = MediaErrc::io_error;
    std::string message;
};

template <class T>
using MediaResult = std::expected<T, MediaError>;

constexpr std::chrono::milliseconds kAnimatedTimeout{120'000};

struct DecodeRequest {
    int orig_max = 2000;                    // `orig`: dłuższy bok (ADR 0020)
    std::vector<api::MediaVariant> widths;  // dodatkowe warianty szerokości (`w256` … `w3840`)
    std::chrono::milliseconds timeout{20'000};
    std::size_t memory_limit = std::size_t{512} << 20U;
    // Animacja (WebP, GIF, APNG) → animowany WebP z jednym wariantem `orig`, wejście do 64 MB. Rodzaje się
    // nie zastępują: animacja bez tej flagi to `unsupported`, obraz statyczny z flagą to `static`.
    bool animated = false;
};

// Surowy wynik procesu (testy izolacji i diagnostyka).
struct ProcessRun {
    int exit_code = -1;
    bool timed_out = false;
    bool too_large = false;  // wynik ponad limit, proces zatrzymany
    std::string out;         // stdout
};

// Procesor logiczny i jego klasa wydajności według Windows (wyższa = wydajniejszy).
struct Core {
    unsigned number = 0;
    unsigned efficiency = 0;
};
[[nodiscard]] std::vector<Core> system_cores();
// Maska najwydajniejszych; 0 = wszystkie jednakowe albo nieznane, wybór zostaje systemowi.
[[nodiscard]] std::uint64_t fast_cores(std::span<const Core> cores);

#ifndef _WIN32
// Osobny proces bez uprawnień uruchamia program (Android: usługa `isolatedProcess`). Przejmuje oba
// deskryptory; zwraca funkcję, która kończy uruchomienie. Raz, przed pierwszym `decode`.
// Proces zaczyna wynik od `kReady`, zanim przeczyta obraz.
inline constexpr char kReady = '\x06';
using StartIsolated = std::function<std::function<void()>(
    int input, int output, const std::vector<std::string>& args, std::chrono::milliseconds timeout)>;
void set_isolated_process(StartIsolated start);
#endif

class ImageDecoder {
public:
    // `exe` = pełna ścieżka `es-imgdec.exe`.
    explicit ImageDecoder(std::filesystem::path exe) : exe_(std::move(exe)) {}

    // `invalid` z kodem procesu w komunikacie (`invalid`, `too_large`, `unsupported`, `static`, `timeout`,
    // `internal`), `io_error` gdy procesu nie da się uruchomić. Animacja: czas i pamięć z `request` to za
    // mało na setki klatek, więc wywołujący podaje własne limity
    // (`kAnimatedTimeout`).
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

}  // namespace es::imgdec
