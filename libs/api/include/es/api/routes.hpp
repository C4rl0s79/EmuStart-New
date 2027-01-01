#pragma once

// Tabela tras sieciowego API (docs/api/openapi.yaml, prefiks /api/v1): jedno źródło metody, ścieżki,
// wymaganego uwierzytelnienia, roli, strefy i limitu treści. Test `api.openapi_routes`
// (tests/check_routes.py) porównuje ten plik z openapi.yaml: ścieżki, metody, `operationId`, `x-es-requires`
// i `x-es-max-body` (domyślnie 65536). Skrypt czyta listę `ES_ROUTES` tekstowo, więc zachowaj format `R(id,
// metoda, "ścieżka", auth, rola, sieć, limit)`.
// `/admin/*` nie istnieje w API sieciowym (ADR 0019): nie dodawaj takich wpisów.
//
// Pola: auth = none | bearer; rola = any_role | admin; sieć = any_network | private_ (trasa tylko w strefie
// prywatnej, ADR 0007); limit = `x-es-max-body` w bajtach (0 = treść niedozwolona).

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

// clang-format off
#define ES_ROUTES(R) \
    R(getInfo, get, "/info", none, any_role, any_network, 0) \
    R(enrollDevice, post, "/devices/enroll", none, any_role, any_network, 4096) \
    R(pollEnrollment, post, "/devices/enroll/poll", none, any_role, any_network, 1024) \
    R(issueAccessToken, post, "/auth/token", none, any_role, any_network, 1024) \
    R(logout, post, "/auth/logout", bearer, any_role, any_network, 0) \
    R(listMyDevices, get, "/devices", bearer, any_role, any_network, 0) \
    R(revokeMyDevice, delete_, "/devices/{device_id}", bearer, any_role, any_network, 0) \
    R(listPendingDevices, get, "/devices/pending", bearer, admin, private_, 0) \
    R(decidePendingDevice, post, "/devices/pending/{request_id}/decision", bearer, admin, private_, 256) \
    R(getLibrary, get, "/library", bearer, any_role, any_network, 0) \
    R(getReleases, get, "/library/releases", bearer, any_role, any_network, 0) \
    R(getGame, get, "/games/{id}", bearer, any_role, any_network, 0) \
    R(findDescription, post, "/games/{id}/description/search", bearer, admin, private_, 2048) \
    R(setDescriptionMatch, put, "/games/{id}/description", bearer, admin, private_, 2048) \
    R(setReleaseFix, put, "/games/{id}/release", bearer, admin, private_, 512) \
    R(getGameRuntime, get, "/games/{id}/runtime", bearer, any_role, any_network, 0) \
    R(setGameEmulatorChoice, put, "/me/games/{id}/emulator", bearer, any_role, any_network, 1024) \
    R(setGameFavorite, put, "/me/games/{id}/favorite", bearer, any_role, any_network, 256) \
    R(setGameVariantChoice, put, "/me/games/{id}/variant", bearer, any_role, any_network, 256) \
    R(getMyPreferences, get, "/me/preferences", bearer, any_role, any_network, 0) \
    R(putMyPreferences, put, "/me/preferences", bearer, any_role, any_network, 2048) \
    R(listSystemEmulators, get, "/me/systems/emulators", bearer, any_role, any_network, 0) \
    R(setSystemEmulatorChoice, put, "/me/systems/{system_id}/emulator", bearer, any_role, any_network, 1024) \
    R(listRuntimePackages, get, "/runtime/packages", bearer, any_role, any_network, 0) \
    R(getArtChoices, get, "/me/art-choices", bearer, any_role, any_network, 0) \
    R(putArtChoices, put, "/me/art-choices", bearer, any_role, any_network, 262144) \
    R(getSeries, get, "/me/series", bearer, any_role, any_network, 0) \
    R(putSeries, put, "/me/series", bearer, any_role, any_network, 262144) \
    R(lookupSeries, post, "/me/series/lookup", bearer, any_role, any_network, 262144) \
    R(getCollections, get, "/me/collections", bearer, any_role, any_network, 0) \
    R(putCollections, put, "/me/collections", bearer, any_role, any_network, 262144) \
    R(getAccountSettings, get, "/me/settings", bearer, any_role, any_network, 0) \
    R(putAccountSettings, put, "/me/settings", bearer, any_role, any_network, 300000) \
    R(getSecretVault, get, "/me/secret-vault", bearer, any_role, any_network, 0) \
    R(putSecretVault, put, "/me/secret-vault", bearer, any_role, any_network, 72000) \
    R(resetSecretVault, post, "/me/secret-vault/reset", bearer, any_role, any_network, 1024) \
    R(requestVaultKey, post, "/me/secret-vault/requests", bearer, any_role, any_network, 256) \
    R(listVaultKeyRequests, get, "/me/secret-vault/requests", bearer, any_role, any_network, 0) \
    R(grantVaultKey, put, "/me/secret-vault/grants/{device_id}", bearer, any_role, any_network, 512) \
    R(takeVaultKeyGrant, get, "/me/secret-vault/grant", bearer, any_role, any_network, 0) \
    R(createMyEnrollCode, post, "/me/enroll-codes", bearer, any_role, any_network, 4096) \
    R(getSaveChanges, get, "/me/saves", bearer, any_role, any_network, 0) \
    R(getSaves, get, "/me/saves/{game}", bearer, any_role, any_network, 0) \
    R(getSaveFiles, get, "/me/saves/{game}/{version}", bearer, any_role, any_network, 0) \
    R(commitSave, post, "/me/saves/{game}", bearer, any_role, any_network, 1048576) \
    R(putSaveSlot, put, "/me/saves/{game}/slot", bearer, any_role, any_network, 256) \
    R(putSaveChunk, put, "/me/save-chunks/{sha256}", bearer, any_role, any_network, 4194304) \
    R(getSaveChunk, get, "/me/save-chunks/{sha256}", bearer, any_role, any_network, 0) \
    R(getMediaPlan, get, "/me/media-plan", bearer, any_role, any_network, 0) \
    R(reportDeviceMedia, put, "/devices/me/media", bearer, any_role, any_network, 262144) \
    R(forgetDeviceMedia, delete_, "/devices/me/media", bearer, any_role, any_network, 0) \
    R(getMedia, get, "/media/{sha256}", bearer, any_role, any_network, 0) \
    R(getSeriesArtList, get, "/series-art", bearer, any_role, any_network, 0) \
    R(getSeriesArt, get, "/series-art/{sha256}", bearer, any_role, any_network, 0) \
    R(getPackageIndex, get, "/packages/{pkg}/index", bearer, any_role, any_network, 0) \
    R(getManifest, get, "/manifests/{sha256}", bearer, any_role, any_network, 0) \
    R(getChunk, get, "/packages/{pkg}/v/{index_sha256}/chunks/{sha256}", bearer, any_role, any_network, 0) \
    R(checkUpdates, post, "/updates/check", bearer, any_role, any_network, 262144) \
    R(reportInstall, put, "/devices/me/installs/{pkg}", bearer, any_role, any_network, 1024) \
    R(reportJob, put, "/devices/me/jobs/{job_id}", bearer, any_role, any_network, 1024) \
    R(reportSteam, put, "/devices/me/steam", bearer, any_role, any_network, 1048576) \
    R(uploadPlaySessions, post, "/me/sessions", bearer, any_role, any_network, 65536) \
    R(getClientRelease, get, "/client/{platform}/release", bearer, any_role, any_network, 0) \
    R(getClientFile, get, "/client/{platform}/file", bearer, any_role, any_network, 0) \
    R(openEvents, get, "/events", bearer, any_role, any_network, 0)
// clang-format on

namespace es::api {

enum class HttpMethod : std::uint8_t { get, post, put, delete_ };
enum class AuthRequirement : std::uint8_t { none, bearer };
enum class RoleRequirement : std::uint8_t { any_role, admin };
enum class NetworkRequirement : std::uint8_t { any_network, private_ };

// Domyślne limity treści żądania (openapi.yaml, „Limit treści żądania”): GET i DELETE nie mają treści.
inline constexpr std::uint32_t kDefaultMaxBody = 65536;
inline constexpr std::uint32_t kDefaultMaxBodyNoContent = 0;

#define ES_ROUTE_ID(id, method, path, auth, role, network, max_body) id,
enum class RouteId : std::uint8_t { ES_ROUTES(ES_ROUTE_ID) };
#undef ES_ROUTE_ID

struct RouteSpec {
    RouteId id;
    std::string_view operation_id;
    HttpMethod method;
    std::string_view path;  // szablon względem kApiPrefix, np. "/devices/{device_id}"
    AuthRequirement auth;
    RoleRequirement role;
    NetworkRequirement network;
    std::uint32_t max_body;
};

#define ES_ROUTE_ROW(id, method, path, auth, role, network, max_body) \
    RouteSpec{RouteId::id,                                            \
              #id,                                                    \
              HttpMethod::method,                                     \
              path,                                                   \
              AuthRequirement::auth,                                  \
              RoleRequirement::role,                                  \
              NetworkRequirement::network,                            \
              max_body},
inline constexpr RouteSpec kRoutes[] = {ES_ROUTES(ES_ROUTE_ROW)};
#undef ES_ROUTE_ROW

inline constexpr std::size_t kRouteCount = sizeof(kRoutes) / sizeof(kRoutes[0]);

// Wpis tabeli dla trasy (indeks = wartość enumeratora, sprawdzane `static_assert`em w routes.cpp).
[[nodiscard]] const RouteSpec& route(RouteId id) noexcept;

// Wyszukiwanie po `operationId`; `nullopt` dla nieznanego.
[[nodiscard]] std::optional<RouteId> find_route(std::string_view operation_id) noexcept;

[[nodiscard]] std::string_view to_string(HttpMethod method) noexcept;  // "GET", "POST", "PUT", "DELETE"

}  // namespace es::api
