#pragma once
// Strumieniowe czytanie elementów z dużych, płaskich plików XML (lista MAME, baza LaunchBox: setki MB). Bez
// DTD i encji zewnętrznych: znane są tylko encje podstawowe i numeryczne.

#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace es::srv::emu {

struct XmlElement {
    std::string_view open;   // np. „<Game>” albo „<machine ”
    std::string_view close;  // np. „</Game>”
};

// `fn(i, treść)` dla każdego elementu `elements[i]` w kolejności z pliku: od znacznika otwierającego do
// zamykającego (bez niego). Element ponad 4 MB = nieznany format.
[[nodiscard]] std::expected<void, std::string> for_each_xml_element(
    const std::filesystem::path& file, std::span<const XmlElement> elements,
    const std::function<void(std::size_t, std::string_view)>& fn);

[[nodiscard]] std::string xml_text(std::string_view s);  // encje → tekst
// Tekst pierwszego podelementu `<name>`; puste = brak.
[[nodiscard]] std::string xml_child(std::string_view element, std::string_view name);

}  // namespace es::srv::emu
