#pragma once

// Logika żądań sieciowego API serwera (ADR 0006, 0007, 0019; openapi.yaml) bez gniazd i TLS: strefy sieci,
// router z tabeli tras i dyspozytor z kontrolami. Transport (3b-2b) przekazuje tu sparsowane żądanie i strefę
// nasłuchu, z którego przyszło.

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"
#include "es/api/routes.hpp"
#include "es/db/sqlite.hpp"
#include "es/srv/app/auth.hpp"
#include "es/srv/app/games.hpp"
#include "es/srv/app/library.hpp"
#include "es/srv/app/media.hpp"
#include "es/srv/app/packages.hpp"
#include "es/srv/emu/rom_package.hpp"
#include "es/srv/infra/save_store.hpp"
#include "es/srv/infra/series_art.hpp"

#include <boost/asio/ip/address.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>

#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace es::srv::http {

namespace bhttp = boost::beast::http;
using Request = bhttp::request<bhttp::string_body>;
using Response = bhttp::response<bhttp::string_body>;

// ------------------------------------------------------------------------------------------------ strefy
// Adres peera TCP dopuszczony na nasłuchu prywatnym (ADR 0007): loopback, RFC 1918, link-local, ULA fc00::/7,
// Tailscale 100.64.0.0/10 i fd7a:115c:a1e0::/48. IPv4-mapped (::ffff:a.b.c.d) oceniany jak IPv4.
[[nodiscard]] bool is_private_peer(const boost::asio::ip::address& peer) noexcept;
[[nodiscard]] boost::asio::ip::address normalize(const boost::asio::ip::address& peer) noexcept;
// Nagłówek `Host` bez portu, małymi literami.
[[nodiscard]] std::string host_without_port(std::string_view host);

// ------------------------------------------------------------------------------------------------ router
struct RouteMatch {
    api::RouteId id;
    std::vector<std::pair<std::string, std::string>> params;  // nazwa → wartość segmentu
    [[nodiscard]] std::optional<std::string_view> param(std::string_view name) const;
};

// Metoda Beast → `HttpMethod`; `known = false` dla metod spoza kontraktu (jedyne mapowanie, także TlsServer).
[[nodiscard]] api::HttpMethod method_of(bhttp::verb v, bool& known) noexcept;

// Ścieżka bez zapytania, z prefiksem /api/v1. Trasa dosłowna wygrywa z parametryczną.
[[nodiscard]] std::optional<RouteMatch> match_route(api::HttpMethod method, std::string_view path);

// -------------------------------------------------------------------------------------------- dyspozytor
struct Context {
    api::NetworkZone zone = api::NetworkZone::private_;  // strefa nasłuchu, nie nagłówek
    std::string peer_addr;
};

struct ServerIdentity {
    std::string server_id;                   // 32 hex
    std::optional<std::string> name;         // tylko w strefie prywatnej
    std::optional<std::string> version;      // tylko w strefie prywatnej
    std::optional<std::string> spki_sha256;  // tylko w strefie prywatnej (pin i tak pochodzi z rejestracji)
    std::vector<std::string> hosts;          // dopuszczalne wartości `Host` (bez portu, małe litery)
};

// Wynik kontroli żądania upgrade na `/api/v1/events`: uwierzytelnienie nagłówkiem (wariant A) albo brak
// (wariant B: ramka `auth` po upgrade).
struct EventsAdmission {
    std::optional<app::Principal> principal;
    std::string access_token;
};

// Wycinek pliku do wysłania przez transport strumieniem (trasa `getChunk`, ARCHITECTURE §5).
struct FileSlice {
    infra::ChunkFile file;
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
};

class WebPortal;

class Dispatcher {
public:
    Dispatcher(app::AuthService& auth, app::LibraryService& library, app::GameService& games,
               app::MediaService& media, app::PackageService& packages, ServerIdentity identity,
               std::function<app::UnixMs()> now, db::Database* emu_db = nullptr);

    // `stream` podany: trasa z treścią z pliku zostawia w nim wycinek, a odpowiedź ma tylko nagłówki z
    // `Content-Length`. Bez niego wycinek trafia do treści odpowiedzi.
    [[nodiscard]] Response handle(const Request& request, const Context& ctx,
                                  std::optional<FileSlice>* stream = nullptr);

    // Kontrole przed upgrade WebSocket (events.md §2): Host i `Origin` jak dla tras, parametr query → 400,
    // nagłówek `Authorization` sprawdzony od razu (zły → 401). Błąd zwracany jako gotowa odpowiedź.
    [[nodiscard]] std::expected<EventsAdmission, Response> admit_events(const Request& request);

    // Stan pakietu `rom:<wersja>`; wywołanie dla niegotowego zleca jego przygotowanie (ADR 0021). Bez
    // ustawienia trasa indeksu zna tylko gotowe pakiety.
    using RomPackageState = std::function<std::expected<emu::RomState, std::string>(std::int64_t variant_id)>;
    void set_rom_packages(RomPackageState state) { rom_state_ = std::move(state); }

    [[nodiscard]] const ServerIdentity& identity() const noexcept { return identity_; }
    // Dopuszczalne nazwy po (prze)ładowaniu konfiguracji; tylko gdy żaden `TlsServer` nie działa.
    void set_hosts(std::vector<std::string> hosts) { identity_.hosts = std::move(hosts); }
    void set_name(std::string name) { identity_.name = std::move(name); }
    void set_media_limit(int per_minute) noexcept { media_per_minute_ = per_minute; }  // testy
    // Strona serwera (6b-16); bez niej żądania spoza `/api/` dostają 404.
    void set_portal(WebPortal* portal) noexcept { portal_ = portal; }
    // Katalog wydań klienta (8-1); pusty = brak wydań.
    void set_clients_dir(std::filesystem::path dir) { clients_dir_ = std::move(dir); }
    // Pobranie opisów po poprawce administratora (8-70); false = nie udało się zlecić.
    void set_description_refresh(std::function<bool()> refresh) {
        refresh_descriptions_ = std::move(refresh);
    }
    // Poprawka wydania gry (8-75): klucz gry, treść, wykonawca.
    using ReleaseFixer = std::function<std::expected<void, api::ErrorCode>(
        std::string_view, const api::ReleaseFix&, std::string_view)>;
    void set_release_fixer(ReleaseFixer fixer) { fix_release_ = std::move(fixer); }
    void set_series_art(infra::SeriesArt* art) { series_art_ = art; }
    void set_saves(infra::SaveStore* saves) { saves_ = saves; }  // bez niego trasy zapisów dają 404
    [[nodiscard]] const WebPortal* portal() const noexcept { return portal_; }
    // Token z ramki `auth` kanału zdarzeń; te same reguły co nagłówek `Authorization`.
    [[nodiscard]] app::AuthResult<app::Principal> authenticate(std::string_view access_token) {
        return auth_->authenticate(access_token);
    }

private:
    std::function<bool()> refresh_descriptions_;
    ReleaseFixer fix_release_;
    [[nodiscard]] Response saves_route(const RouteMatch& m, const Request& req, const app::Principal& who,
                                       std::optional<FileSlice>* stream);
    [[nodiscard]] std::optional<Response> check_host_and_origin(const Request& request) const;

    app::AuthService* auth_;
    app::LibraryService* library_;
    app::GameService* games_;
    app::MediaService* media_;
    app::PackageService* packages_;
    // Limity na urządzenie (openapi `x-es-rate-limit`), okno minutowe: `getMedia` ≤ 600, `checkUpdates` ≤ 12.
    int media_per_minute_ = 600;
    std::map<app::Id, std::pair<std::int64_t, int>> media_rate_;
    std::map<app::Id, std::pair<std::int64_t, int>> updates_rate_;
    std::map<app::Id, std::pair<std::int64_t, int>> lookup_rate_;
    std::map<app::Id, std::pair<std::int64_t, int>> saves_rate_;
    ServerIdentity identity_;
    std::function<app::UnixMs()> now_;
    db::Database* emu_db_ = nullptr;
    RomPackageState rom_state_;
    WebPortal* portal_ = nullptr;
    std::filesystem::path clients_dir_;
    infra::SeriesArt* series_art_ = nullptr;
    infra::SaveStore* saves_ = nullptr;

    struct VaultKeyEntry {
        std::string device_name;
        std::string public_key;
        std::optional<api::VaultKeyGrant> grant;
        app::UnixMs expires_at = 0;
    };
    std::map<app::Id, std::map<app::Id, VaultKeyEntry>> vault_requests_;
};

}  // namespace es::srv::http
