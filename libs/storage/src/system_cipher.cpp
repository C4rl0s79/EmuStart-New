#include "es/storage/system_cipher.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h musi być pierwszy
#include <dpapi.h>
#else
#include <openssl/crypto.h>

#include <utility>
#endif

namespace es::storage {

#ifdef _WIN32

namespace {

DATA_BLOB blob_of(const void* data, std::size_t size) {
    return DATA_BLOB{static_cast<DWORD>(size), static_cast<BYTE*>(const_cast<void*>(data))};  // NOLINT: API C
}

std::vector<std::uint8_t> take(const DATA_BLOB& out) {
    std::vector<std::uint8_t> bytes(out.pbData, out.pbData + out.cbData);  // NOLINT: bufor DPAPI
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return bytes;
}

}  // namespace

std::optional<std::vector<std::uint8_t>> system_protect(std::span<const std::uint8_t> clear,
                                                        std::string_view context) {
    DATA_BLOB in = blob_of(clear.data(), clear.size());
    DATA_BLOB entropy = blob_of(context.data(), context.size());
    DATA_BLOB out{};
    if (CryptProtectData(&in, L"EmuStart", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) ==
        0) {
        return std::nullopt;
    }
    return take(out);
}

Unsealed system_unprotect(std::span<const std::uint8_t> sealed, std::string_view context) {
    DATA_BLOB in = blob_of(sealed.data(), sealed.size());
    DATA_BLOB entropy = blob_of(context.data(), context.size());
    DATA_BLOB out{};
    if (CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out) == 0) {
        return std::unexpected(CipherError::foreign);
    }
    return take(out);
}

void wipe_bytes(void* data, std::size_t size) noexcept {
    if (size > 0) {
        SecureZeroMemory(data, size);
    }
}

#else

namespace {

struct Ciphers {
    SystemCipher seal;
    SystemOpener open;
};

Ciphers& ciphers() {
    static Ciphers c;
    return c;
}

}  // namespace

std::optional<std::vector<std::uint8_t>> system_protect(std::span<const std::uint8_t> clear,
                                                        std::string_view context) {
    return ciphers().seal ? ciphers().seal(clear, context) : std::nullopt;
}

Unsealed system_unprotect(std::span<const std::uint8_t> sealed, std::string_view context) {
    return ciphers().open ? ciphers().open(sealed, context) : std::unexpected(CipherError::unavailable);
}

void wipe_bytes(void* data, std::size_t size) noexcept {
    if (size > 0) {
        OPENSSL_cleanse(data, size);
    }
}

void set_system_cipher(SystemCipher seal, SystemOpener open) {
    ciphers() = {.seal = std::move(seal), .open = std::move(open)};
}

#endif

}  // namespace es::storage
