#pragma once

// Ilustracje serii (8-6): obrazy z `<dane>/series-art` (własne właściciela), potem z `pack` w tym folderze.
// Nazwa pliku bez rozszerzenia = nazwa serii. Serwer ich nie dekoduje; robi to osobny proces klienta
// (`es-imgdec`).

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::infra {

struct SeriesArtFile {
    std::string name;
    std::string id;  // 64 znaki hex z nazwy, rozmiaru i czasu zmiany: podmieniony plik ma inny
    std::filesystem::path path;
    std::uint64_t size = 0;
};

class SeriesArt {
public:
    explicit SeriesArt(std::filesystem::path dir) : dir_(std::move(dir)) {}

    // Czyta folder od nowa; własne pliki przed plikami z paczki, więc przy tej samej nazwie wygrywa pierwszy.
    // nullopt = folderu nie da się przeczytać (pusta lista kazałaby klientom skasować ich kopie).
    [[nodiscard]] std::optional<std::vector<SeriesArtFile>> list();
    // Tylko plik z ostatniej listy: identyfikator z zapytania nigdy nie jest ścieżką.
    [[nodiscard]] std::optional<SeriesArtFile> find(std::string_view id);

private:
    std::filesystem::path dir_;
    std::mutex mu_;
    std::vector<SeriesArtFile> files_;
};

}  // namespace es::srv::infra
