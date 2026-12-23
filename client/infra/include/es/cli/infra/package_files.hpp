#pragma once

// Pliki pakietów klienta (ARCHITECTURE §6.1): zapis chunków pod offsetem do pliku tworzonego od zera (T-40),
// SHA-256 pliku z treści (T-39), manifesty instalacji w `<root>/data/manifests`.

#include "es/crypto/hash.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace es::cli::infra {

// Rozmiar pliku przez Win32: `std::filesystem::file_size` daje fałszywy alarm clang-tidy (EnumCastOutOfRange
// w STL).
[[nodiscard]] std::optional<std::uint64_t> size_of(const std::filesystem::path& file);

template <class T>
using FileResult = std::expected<T, std::string>;

// Plik tworzony `CREATE_NEW`: istniejący plik, katalog ani dowiązanie w tym miejscu nie zostaną otwarte
// (T-40).
class OffsetFile {
public:
    [[nodiscard]] static FileResult<OffsetFile> create(const std::filesystem::path& file);
    // Własny niedokończony plik (wznowienie z bitmapą): tylko zwykły plik z jednym dowiązaniem, punkt
    // ponownej analizy odrzucony (T-40).
    [[nodiscard]] static FileResult<OffsetFile> open_existing(const std::filesystem::path& file);
    OffsetFile(OffsetFile&& other) noexcept;
    OffsetFile& operator=(OffsetFile&& other) noexcept;
    OffsetFile(const OffsetFile&) = delete;
    OffsetFile& operator=(const OffsetFile&) = delete;
    ~OffsetFile();

    [[nodiscard]] FileResult<void> write_at(std::uint64_t offset, std::span<const std::uint8_t> bytes);
    // Ustala rozmiar (plik z samymi chunkami pustymi albo bez chunków) i zamyka.
    [[nodiscard]] FileResult<void> finish(std::uint64_t size);

private:
    explicit OffsetFile(void* handle) noexcept : handle_(handle) {}
    void* handle_ = nullptr;
};

// `step` dostaje liczbę bajtów każdego odczytu; `false` przerywa (wynik: błąd).
[[nodiscard]] FileResult<crypto::Sha256Digest> sha256_file(
    const std::filesystem::path& file, const std::function<bool(std::uint64_t bytes)>& step = {});

// Manifest instalacji (kanoniczne bajty) pod `<root>/data/manifests/<sha256>.json`; zapis przez własny plik
// tymczasowy z `FlushFileBuffers`; odczyt odrzuca plik większy niż `max_bytes` przed wczytaniem.
[[nodiscard]] FileResult<void> save_manifest(const std::filesystem::path& data_dir,
                                             std::string_view sha256_hex, std::string_view canonical);
[[nodiscard]] FileResult<std::string> load_manifest(const std::filesystem::path& data_dir,
                                                    std::string_view sha256_hex, std::uint64_t max_bytes);

}  // namespace es::cli::infra
