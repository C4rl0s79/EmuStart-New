#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace es::crypto {

// Porównanie w stałym czasie (względem zawartości): jedyna dozwolona droga porównywania sekretów, tokenów,
// skrótów tokenów i kodów (THREAT-MODEL R2-03). Czas zależy tylko od długości; różne długości dają `false`
// (długość nie jest tajna). Nie używać `==` ani `memcmp` na takich danych.
[[nodiscard]] bool ct_equal(std::span<const std::uint8_t> a, std::span<const std::uint8_t> b) noexcept;
[[nodiscard]] bool ct_equal(std::string_view a, std::string_view b) noexcept;

}  // namespace es::crypto
