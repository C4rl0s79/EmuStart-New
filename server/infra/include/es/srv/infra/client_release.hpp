#pragma once

// Wydanie klienta podawane przez serwer (8-1, ADR 0015): `<dane>/clients/<system>.json` (podpisany opis) i
// ZIP obok. Pliki pobiera zadanie `client_release_check` (8-2) albo wgrywa `tools/publish_client.py`. Podpis
// sprawdza klient własnym kluczem.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace es::srv::infra {

struct ClientRelease {
    std::string document;  // JSON {release, signature} bez zmian
    std::filesystem::path file;
    std::string version;
    std::string sha256;
    std::uint64_t size = 0;
};

// nullopt = nieznany system, brak wydania albo opis niezgodny z plikiem.
[[nodiscard]] std::optional<ClientRelease> find_client_release(const std::filesystem::path& clients_dir,
                                                               std::string_view platform);

}  // namespace es::srv::infra
