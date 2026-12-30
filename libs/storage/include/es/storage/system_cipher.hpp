#pragma once

// Szyfrowanie kluczem systemu związanym z kontem i urządzeniem: Windows DPAPI, Android Keystore (AES-GCM).
// Jedyne miejsce dla sejfu (`secrets.bin`, `keys.bin`) i pliku urządzenia (`device.bin`). `context` nie jest
// tajny, ale musi być ten sam przy odczycie.

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace es::storage {

// `foreign`: dane zmienione, z innego konta albo urządzenia. `unavailable`: system chwilowo odmówił, więc
// danych nie wolno uznać za stracone ani nadpisać.
enum class CipherError : std::uint8_t { foreign, unavailable };
using Unsealed = std::expected<std::vector<std::uint8_t>, CipherError>;

// `nullopt` = system odmówił.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> system_protect(std::span<const std::uint8_t> clear,
                                                                      std::string_view context);
[[nodiscard]] Unsealed system_unprotect(std::span<const std::uint8_t> sealed, std::string_view context);

void wipe_bytes(void* data, std::size_t size) noexcept;

#ifndef _WIN32
// Keystore jest dostępny tylko z Javy, więc podłącza go program. Raz, przed pierwszym użyciem; bez niego
// każde szyfrowanie jest odmową.
using SystemCipher = std::function<std::optional<std::vector<std::uint8_t>>(std::span<const std::uint8_t>,
                                                                            std::string_view context)>;
using SystemOpener = std::function<Unsealed(std::span<const std::uint8_t>, std::string_view context)>;
void set_system_cipher(SystemCipher seal, SystemOpener open);
#endif

}  // namespace es::storage
