#pragma once

// Plik konfiguracyjny `es-server.json` (ADR 0007, ADR 0016). Nasłuch publiczny i rejestracja w strefie
// publicznej włączają się tylko tutaj, nigdy przez API (T-62). Parser jest ścisły: nieznane pole albo zła
// wartość zatrzymuje start z nazwą pola.

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::main {

struct ListenAddress {
    std::string address;     // konkretny adres IPv4/IPv6
    std::uint16_t port = 0;  // 0 tylko w testach (wolny port)
    friend bool operator==(const ListenAddress&, const ListenAddress&) = default;
};

struct ServerConfig {
    std::filesystem::path data_dir;  // `<server_data>`, ścieżka bezwzględna
    // Katalog bazy `server.sqlite` (5d-23, opcjonalny): np. osobna macierz, żeby baza nie dzieliła głowic z
    // zapisem chunków; brak = `data_dir`. Ścieżka bezwzględna.
    std::optional<std::filesystem::path> db_dir;
    std::string name = "EmuStart";   // nazwa w `/info` (strefa prywatna)
    std::vector<std::string> hosts;  // dopuszczalne `Host` i SAN certyfikatu
    std::vector<ListenAddress> private_listeners;
    std::optional<ListenAddress> public_listener;  // nullopt = nasłuch publiczny wyłączony (domyślnie)
    bool allow_public_enroll = false;
    std::string tunnel_host;  // `public.tunnel_host`: nazwa strony za tunelem Cloudflare; pusta = bez tunelu
    friend bool operator==(const ServerConfig&, const ServerConfig&) = default;
};

// Błąd z nazwą pola (np. "private[0].address: adres nieokreślony 0.0.0.0").
[[nodiscard]] std::expected<ServerConfig, std::string> parse_config(std::string_view json);
[[nodiscard]] std::expected<ServerConfig, std::string> load_config(const std::filesystem::path& file);

// Treść pliku bez interpretacji (najwyżej 64 KiB).
[[nodiscard]] std::expected<std::string, std::string> read_config_text(const std::filesystem::path& file);

// Ta sama konfiguracja z innym pierwszym nasłuchem prywatnym (panel). Adres trafia do `hosts`; na początek,
// gdy stał tam poprzedni adres albo loopback (pierwsza pozycja idzie do linku rejestracji). Reszta pól bez
// zmian.
[[nodiscard]] std::expected<std::string, std::string> with_private_address(std::string_view text,
                                                                           const ListenAddress& next);

// Jak `load_config`, ale gdy plik nie istnieje, inicjuje bezpieczną konfigurację domyślną
// (127.0.0.1:8443 + `srv_data` obok pliku) i zapisuje ją na dysk, żeby serwer wystartował i czekał na
// `es-admin`.
[[nodiscard]] std::expected<ServerConfig, std::string> load_or_init_config(const std::filesystem::path& file);

}  // namespace es::srv::main
