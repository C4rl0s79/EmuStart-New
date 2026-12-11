#include "es/cli/infra/package_files.hpp"

#include "es/common/error_text.hpp"

#include <windows.h>

#include <array>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

namespace es::cli::infra {

namespace {

std::unexpected<std::string> win_fail(std::string what) {
    return std::unexpected(std::move(what) + ": " +
                           std::system_category().message(static_cast<int>(GetLastError())));
}

}  // namespace

FileResult<OffsetFile> OffsetFile::create(const std::filesystem::path& file) {
    HANDLE h =
        CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {  // NOLINT(performance-no-int-to-ptr): stała Win32
        return win_fail("nie można utworzyć pliku " + file.filename().string());
    }
    return OffsetFile(h);
}

FileResult<OffsetFile> OffsetFile::open_existing(const std::filesystem::path& file) {
    // Odczyt współdzielony: wznowienie sprawdza chunki z bitmapy, czytając ten sam plik.
    HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {  // NOLINT(performance-no-int-to-ptr): stała Win32
        return win_fail("nie można otworzyć pliku " + file.filename().string());
    }
    OffsetFile out(h);
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileInformationByHandle(h, &info) == 0 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        return std::unexpected("plik " + file.filename().string() + " nie jest zwykłym plikiem");
    }
    return out;
}

OffsetFile::OffsetFile(OffsetFile&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}

OffsetFile& OffsetFile::operator=(OffsetFile&& other) noexcept {
    if (this != &other) {
        if (handle_ != nullptr) {
            CloseHandle(handle_);
        }
        handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
}

OffsetFile::~OffsetFile() {
    if (handle_ != nullptr) {
        CloseHandle(handle_);
    }
}

FileResult<void> OffsetFile::write_at(std::uint64_t offset, std::span<const std::uint8_t> bytes) {
    while (!bytes.empty()) {
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFU);
        ov.OffsetHigh = static_cast<DWORD>(offset >> 32U);
        const DWORD want =
            bytes.size() > (DWORD{1} << 30U) ? (DWORD{1} << 30U) : static_cast<DWORD>(bytes.size());
        DWORD written = 0;
        if (WriteFile(handle_, bytes.data(), want, &written, &ov) == 0 || written == 0) {
            return win_fail("zapis pliku");
        }
        offset += written;
        bytes = bytes.subspan(written);
    }
    return {};
}

FileResult<void> OffsetFile::finish(std::uint64_t size) {
    FILE_END_OF_FILE_INFO eof{};
    eof.EndOfFile.QuadPart = static_cast<LONGLONG>(size);
    if (SetFileInformationByHandle(handle_, FileEndOfFileInfo, &eof, sizeof eof) == 0) {
        return win_fail("ustalenie rozmiaru pliku");
    }
    CloseHandle(std::exchange(handle_, nullptr));
    return {};
}

FileResult<crypto::Sha256Digest> sha256_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::unexpected("nie można otworzyć " + file.filename().string());
    }
    crypto::Sha256 h;
    std::array<char, std::size_t{1} << 16U> buf{};
    while (in) {
        in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto n = static_cast<std::size_t>(in.gcount());
        h.update(std::string_view(buf.data(), n));
    }
    if (in.bad()) {
        return std::unexpected("odczyt " + file.filename().string());
    }
    return h.finalize();
}

FileResult<void> save_manifest(const std::filesystem::path& data_dir, std::string_view sha256_hex,
                               std::string_view canonical) {
    const auto dir = data_dir / "manifests";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        return std::unexpected("katalog manifestów: " + es::common::error_text(ec));
    }
    const auto target = dir / (std::string(sha256_hex) + ".json");
    const auto tmp = dir / (std::string(sha256_hex) + ".tmp");
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(canonical.data(), static_cast<std::streamsize>(canonical.size()));
        if (!out.flush()) {
            return std::unexpected("zapis manifestu");
        }
    }
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        return std::unexpected("zapis manifestu: " + es::common::error_text(ec));
    }
    return {};
}

FileResult<std::string> load_manifest(const std::filesystem::path& data_dir, std::string_view sha256_hex) {
    std::ifstream in(data_dir / "manifests" / (std::string(sha256_hex) + ".json"), std::ios::binary);
    if (!in) {
        return std::unexpected("brak manifestu instalacji");
    }
    return std::string(std::istreambuf_iterator<char>(in), {});
}

}  // namespace es::cli::infra
