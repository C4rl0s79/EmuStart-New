#pragma once

// DTO tras Etapu 3.0 (konta, urządzenia, rejestracja, tokeny) z docs/api/openapi.yaml, `components/schemas`.
//
// Parsowanie jest ścisłe (openapi.yaml, „Konwencje”): treść > limit trasy → `limit_exceeded` (413);
// niepoprawny JSON albo pusta treść → `bad_request` (400); zły typ, brak pola wymaganego, nieznane pole,
// wartość poza wzorcem lub zakresem, nadmiarowa tablica → `validation_failed` (422). Wynik zawsze niesie
// `ErrorCode` z `es_api`; nigdy wartość domyślna w miejsce błędu (THREAT-MODEL R2-04). Parsery nie rzucają
// wyjątków.
//
// `to_json` zwraca zwarty JSON UTF-8; `parse_*(to_json(x)) == x` dla każdej poprawnej wartości (round-trip).
// Pola opcjonalne `anyOf [UnixMs, null]` są pomijane, gdy puste; przy parsowaniu `null` równa się brakowi
// pola.
//
// DTO zawierające sekrety (`EnrollRequest::password`, tokeny) nie mają `operator<<` ani formatowania: nie
// trafiają do logów (redakcja: es::common::redact).

#include "es/api/enums.hpp"
#include "es/api/errors.hpp"
#include "es/api/routes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace es::api {

// Błąd walidacji: kod z `ErrorCode`, wskaźnik JSON Pointer do pola (puste = cała treść) i powód (bez wartości
// pola).
struct ApiError {
    ErrorCode code = ErrorCode::internal;
    std::string pointer;
    std::string reason;

    friend bool operator==(const ApiError&, const ApiError&) = default;
};

template <class T>
using ParseResult = std::expected<T, ApiError>;

// Limity z openapi.yaml.
inline constexpr std::size_t kMaxResponseBody = 1U << 20;  // odpowiedzi serwera parsowane przez klienta
inline constexpr std::int64_t kMaxId = 9007199254740991;   // Id64 / UnixMs: 2^53 - 1
inline constexpr std::size_t kMaxDevices = 64;             // DeviceList.items
inline constexpr std::size_t kMaxEnrollRequests = 256;     // EnrollRequestList.items
inline constexpr std::size_t kMaxFeatures = 16;            // ServerInfo.features
inline constexpr std::size_t kMaxProblemErrors = 32;       // Problem.errors
inline constexpr int kTokenExpiresInS = 3600;              // TokenResponse.expires_in
inline constexpr std::size_t kMaxLibraryPageItems = 5000;  // LibraryPage.upserts / deletes, limit strony
inline constexpr std::size_t kDefaultLibraryPage = 1000;   // GET /library?limit, wartość domyślna
inline constexpr std::size_t kMaxGameFlags = 16;           // LibraryItem.flags
inline constexpr std::size_t kMaxRootSystems = 512;        // LibraryRoot.systems / unknown
// Strona biblioteki to do 5000 pozycji po około 300 B: większy limit niż ogólny dla odpowiedzi.
inline constexpr std::size_t kMaxLibraryPageBody = std::size_t{8} << 20U;

// ----------------------------------------------------------------------------------------------------
// public, auth
struct ServerInfo {
    std::string server_id;  // 32 znaki hex
    std::optional<std::string> name;
    std::optional<std::string> version;  // Semver
    int api = kApiVersion;
    NetworkZone zone = NetworkZone::private_;
    std::optional<std::vector<ServerFeature>> features;
    std::optional<std::string> spki_sha256;
    std::int64_t server_time = 0;

    friend bool operator==(const ServerInfo&, const ServerInfo&) = default;
};

struct EnrollRequest {
    // Oba puste = logowanie samym kodem: konto wynika z `enroll_code` (6b-16).
    std::string login;                       // ^[a-z0-9._-]{3,32}$
    std::string password;                    // 12..256 znaków
    std::string device_name;                 // 1..64 znaków bez znaków sterujących
    std::optional<std::string> enroll_code;  // 13 znaków Crockford base32

    friend bool operator==(const EnrollRequest&, const EnrollRequest&) = default;
};

struct EnrollPollRequest {
    std::int64_t enroll_id = 0;
    std::string poll_secret;  // 43 znaki base64url

    friend bool operator==(const EnrollPollRequest&, const EnrollPollRequest&) = default;
};

struct VaultBox {
    std::string nonce;       // 12 bajtów
    std::string ciphertext;  // klucz: 32 bajty; treść: do kMaxVaultData znaków
    std::string tag;         // 16 bajtów

    friend bool operator==(const VaultBox&, const VaultBox&) = default;
};

struct EnrollResponse {
    EnrollState state = EnrollState::pending;
    std::string server_id;
    std::optional<std::int64_t> enroll_id;
    std::optional<std::string> poll_secret;
    std::optional<int> poll_interval_s;  // 5..60
    std::optional<std::int64_t> expires_at;
    std::optional<std::int64_t> device_id;
    std::optional<std::string> device_token;  // esd_ + 43 znaki; tylko przy state = approved
    std::optional<VaultBox> vault_transfer;   // jednorazowa paczka klucza sejfu dla parowania QR

    friend bool operator==(const EnrollResponse&, const EnrollResponse&) = default;
};

struct TokenRequest {
    std::string device_token;

    friend bool operator==(const TokenRequest&, const TokenRequest&) = default;
};

struct UserSelf {
    std::int64_t id = 0;
    std::string login;
    UserRole role = UserRole::user;

    friend bool operator==(const UserSelf&, const UserSelf&) = default;
};

struct TokenResponse {
    std::string access_token;  // esa_ + 43 znaki
    NetworkZone zone = NetworkZone::private_;
    std::int64_t expires_at = 0;
    std::int64_t device_id = 0;
    UserSelf user;
    // `token_type` ("Bearer") i `expires_in` (3600) są stałymi kontraktu: to_json je dopisuje, parser je
    // wymaga.

    friend bool operator==(const TokenResponse&, const TokenResponse&) = default;
};

// ----------------------------------------------------------------------------------------------------
// urządzenia
struct Device {
    std::int64_t id = 0;
    std::string name;
    DeviceState state = DeviceState::pending;
    std::int64_t created_at = 0;
    std::optional<std::int64_t> last_seen;
    std::optional<std::int64_t> revoked_at;
    bool current = false;

    friend bool operator==(const Device&, const Device&) = default;
};

struct DeviceList {
    std::vector<Device> items;  // ≤ kMaxDevices

    friend bool operator==(const DeviceList&, const DeviceList&) = default;
};

struct EnrollRequestInfo {
    std::int64_t id = 0;
    std::int64_t user_id = 0;
    std::string login;
    std::string device_name;
    std::int64_t created_at = 0;
    std::int64_t expires_at = 0;
    EnrollState state = EnrollState::pending;

    friend bool operator==(const EnrollRequestInfo&, const EnrollRequestInfo&) = default;
};

struct EnrollRequestList {
    std::vector<EnrollRequestInfo> items;  // ≤ kMaxEnrollRequests

    friend bool operator==(const EnrollRequestList&, const EnrollRequestList&) = default;
};

struct EnrollDecision {
    bool allow = false;

    friend bool operator==(const EnrollDecision&, const EnrollDecision&) = default;
};

// ------------------------------------------------------------------------------------------------ biblioteka
// Klucz gry (5c-29): numer platformy, stały między serwerami — `gog:<numer produktu>`, `steam:<appid>`
// (1–20 cyfr bez zer wiodących). `emu:<system>:<nazwa>` dochodzi w Etapie 6. Jedna reguła dla serwera i
// klienta.
inline constexpr std::size_t kMaxGameKey = 64;
[[nodiscard]] bool valid_game_key(std::string_view key) noexcept;
// Faza zadania, np. `scan` albo `wersja 0.1.956`: małe litery, cyfry, `_`, spacja i kropka, ≤ 32 znaki.
[[nodiscard]] bool valid_job_phase(std::string_view s) noexcept;
// Tekst z zewnątrz bez znaków, które odrzuca parser (sterujące, niewidoczne, zły UTF-8), ucięty do `max`
// znaków. Jedna zła nazwa nie może zatrzymać całej strony biblioteki u klienta.
[[nodiscard]] std::string clean_text(std::string_view s, std::size_t max = 256);

// Pozycja biblioteki (wspólnej dla wszystkich kont, C-22): to, co widać na liście gier.
struct LibraryItem {
    std::string id;  // klucz gry (`valid_game_key`)
    GameSource source = GameSource::gog;
    std::optional<std::string> system_id;  // ^[a-z0-9_]{1,32}$
    std::string title;                     // 1–256 znaków
    std::string sort_title;                // 1–256 znaków
    std::optional<int> year;               // 1950–2100
    std::optional<std::string> cover_sha256;
    std::vector<GameFlag> flags;           // unikalne, ≤ kMaxGameFlags; serializacja zachowuje kolejność
    std::vector<std::string> genres;       // unikalne, ≤ 16; puste = nieznane
    std::optional<int> players;            // największa liczba graczy, 1–1000
    std::optional<std::string> developer;  // 1–256 znaków
    std::vector<std::string> regions;      // regiony wersji gry, np. „USA”; unikalne, ≤ 16
    std::optional<std::int64_t> size;      // bajty: największa wersja albo pliki gry; brak = nieznany
    std::int64_t rev = 1;

    friend bool operator==(const LibraryItem&, const LibraryItem&) = default;
};

// Strona `GET /library`: migawka (bez `since`) albo delta (`since`), openapi `getLibrary`.
struct LibraryPage {
    std::int64_t rev = 0;
    std::int64_t server_rev = 0;
    bool reset = false;
    std::vector<LibraryItem> upserts;        // ≤ kMaxLibraryPageItems
    std::vector<std::string> deletes;        // klucze gier, ≤ kMaxLibraryPageItems
    std::optional<std::string> next_cursor;  // w JSON zawsze obecne, `null` = koniec

    friend bool operator==(const LibraryPage&, const LibraryPage&) = default;
};

// `GET /library/releases` (8-11): wydanie pod innym tytułem jest wersją gry `main` i nie stoi w bibliotece.
inline constexpr std::size_t kMaxReleasePage = 2000;  // ReleasePage.items
struct GameRelease {
    std::string id;    // klucz gry dołączonego wydania
    std::string main;  // klucz gry na liście
    std::string title;

    friend bool operator==(const GameRelease&, const GameRelease&) = default;
};
struct ReleasePage {
    std::vector<GameRelease> items;
    std::int64_t rev = 0;  // następne `since`
    bool more = false;

    friend bool operator==(const ReleasePage&, const ReleasePage&) = default;
};

// ---------------------------------------------------------------------------------------------- szczegóły
// gry
inline constexpr std::size_t kMaxDescriptionBlocks = 512;
inline constexpr std::size_t kMaxDescriptionSpans = 64;
inline constexpr std::size_t kMaxSpanChars = 4096;  // punkty kodowe

// Zsanityzowany opis (ADR 0012, T-63): struktura, nie HTML. Klient renderuje span jako `Text.PlainText`.
struct DescriptionSpan {
    std::string t;  // 1–4096 znaków, bez znaków sterujących poza \t i \n
    bool b = false;
    bool i = false;

    friend bool operator==(const DescriptionSpan&, const DescriptionSpan&) = default;
};

struct DescriptionBlock {
    DescriptionBlockType type = DescriptionBlockType::paragraph;
    std::vector<DescriptionSpan> spans;  // 1–64

    friend bool operator==(const DescriptionBlock&, const DescriptionBlock&) = default;
};

struct GameDescription {
    std::vector<DescriptionBlock> blocks;  // ≤ 512
    DescriptionSource source = DescriptionSource::manual;
    std::string lang;  // BCP 47
    DescriptionRefState ref_state = DescriptionRefState::none;

    friend bool operator==(const GameDescription&, const GameDescription&) = default;
};

struct GameExt {
    std::optional<std::string> gog_product_id;  // ^[0-9]{1,20}$
    std::optional<std::int64_t> steam_appid;    // 1–4294967295

    friend bool operator==(const GameExt&, const GameExt&) = default;
};

struct GameMeta {
    std::optional<std::string> developer;
    std::optional<std::string> publisher;
    std::optional<std::vector<std::string>> genres;  // ≤ 16, każdy ≤ 64 znaki
    std::optional<std::string> release_date;         // RRRR-MM-DD
    std::optional<std::string> serial;               // ^[A-Z0-9._-]{1,32}$
    std::optional<int> discs;                        // 1–16

    friend bool operator==(const GameMeta&, const GameMeta&) = default;
};

// Grafika gry: `sha256` to hash oryginału, warianty pod `GET /media/{sha256}?v=` (ADR 0020).
inline constexpr std::size_t kMaxGameMedia = 64;
inline constexpr std::size_t kMaxMediaVariants = 6;
struct MediaRef {
    MediaKind kind = MediaKind::cover;
    std::string sha256;
    std::string mime;  // image/webp, image/png, image/jpeg
    int w = 1;         // 1–16384
    int h = 1;
    bool animated = false;
    std::vector<MediaVariant> variants;  // unikalne, ≤ 6

    friend bool operator==(const MediaRef&, const MediaRef&) = default;
};

// `/me/preferences`: kolejność regionów i języki gracza (7-15).
struct AccountPreferences {
    std::vector<std::string> rom_regions{"USA", "World", "Europe", "Japan"};  // ≤ 16
    std::vector<std::string> rom_languages{"en"};                             // ≤ 16, pierwszy = główny
    bool prefer_translation = false;
    bool show_hidden_variants = false;
    bool saved = false;  // tylko odpowiedź: false = konto nic nie zapisało, to wartości startowe

    friend bool operator==(const AccountPreferences&, const AccountPreferences&) = default;
};

inline constexpr std::size_t kMaxGameVariants = 512;

// Wersja gry z ROM-ów (ADR 0021), pakiet `rom:<id>`.
struct RomVariant {
    std::int64_t id = 0;
    std::string package;
    std::string name;
    std::vector<std::string> regions;             // ≤ 16
    std::vector<std::string> languages;           // ≤ 32
    std::vector<RomVariantTag> tags;              // unikalne
    std::optional<std::string> translation_lang;  // tłumaczenie fanowskie; `und` = język nieznany
    std::optional<std::string> system_id;         // tylko gdy inna platforma niż gry (MAME obok FBNeo)
    int discs = 1;                                // 1..16
    std::int64_t size = 0;
    bool verified = false;
    bool hidden = false;
    bool is_default = false;

    friend bool operator==(const RomVariant&, const RomVariant&) = default;
};

// `GET /games/{id}`. `packages` i `dlcs` są w JSON zawsze (puste), dopóki nie powstaną ścieżki pakietów (3c)
// i GOG (5a); parser odrzuca niepuste, bo ich elementów ten DTO jeszcze nie opisuje. `variants` i
// `me.variant_id` tylko dla gier z ROM-ów.
struct GameDetails {
    std::string id;  // klucz gry
    GameSource source = GameSource::gog;
    std::optional<std::string> system_id;
    std::string title;
    std::string sort_title;
    std::optional<int> year;
    std::int64_t rev = 1;
    std::optional<GameExt> ext;
    std::optional<GameMeta> meta;
    std::optional<GameDescription> description;
    std::vector<MediaRef> media;                 // ≤ kMaxGameMedia
    std::vector<std::string> languages;          // unikalne, ≤ 64
    std::vector<RomVariant> variants;            // najlepsza dla konta pierwsza, ≤ kMaxGameVariants
    std::optional<std::int64_t> variant_choice;  // `me.variant_id`: wybór konta

    friend bool operator==(const GameDetails&, const GameDetails&) = default;
};

// ---------------------------------------------------------------------------- uruchamianie gier emulowanych
struct EmulatorChoice {
    std::string emulator;
    std::optional<std::string> core;  // tylko RetroArch
    ReleaseChannel channel = ReleaseChannel::stable;

    friend bool operator==(const EmulatorChoice&, const EmulatorChoice&) = default;
};
struct EmulatorChoiceRequest {
    std::optional<EmulatorChoice> choice;  // brak = przywróć dziedziczenie
};
struct EmulatorOption {
    EmulatorChoice choice;
    std::string display;
    bool is_default = false;

    friend bool operator==(const EmulatorOption&, const EmulatorOption&) = default;
};
// Emulatory systemu i wybór gracza albo panelu (8-31); `choice` = null: domyślny.
struct SystemEmulators {
    std::string system_id;
    std::string title;
    std::optional<EmulatorChoice> choice;
    std::vector<EmulatorOption> options;

    friend bool operator==(const SystemEmulators&, const SystemEmulators&) = default;
};
struct SystemEmulatorList {
    std::vector<SystemEmulators> items;

    friend bool operator==(const SystemEmulatorList&, const SystemEmulatorList&) = default;
};
struct EmulatorSetting {
    std::string section;
    std::string key;
    std::string value;

    friend bool operator==(const EmulatorSetting&, const EmulatorSetting&) = default;
};
struct LaunchProfile {
    EmulatorFamily family = EmulatorFamily::retroarch;
    std::string entry;     // plik w pakiecie `rom`
    std::string save_key;  // folder zapisów wersji gry, ten sam po przebudowie bazy serwera (ADR 0022)
    std::optional<std::string> set;  // zestaw z automatu
    std::optional<std::string> serial;
    int disc_count = 1;
    bool keyboard = false;                  // komputer: klawiatura należy do gry
    std::vector<std::string> exts;          // rozszerzenia gier systemu bez archiwów, ≤ 32
    std::vector<EmulatorSetting> settings;  // ≤ 64

    friend bool operator==(const LaunchProfile&, const LaunchProfile&) = default;
};
// `GET /games/{id}/runtime`: komplet pakietów i dane do uruchomienia gry.
struct RuntimeResolution {
    std::string game_id;
    std::string system_id;
    std::int64_t variant_id = 0;
    VariantChoiceSource variant_source = VariantChoiceSource::default_;
    std::string rom;
    std::string emulator;
    std::optional<std::string> core;
    std::vector<std::string> bios;  // ≤ 8
    RuntimeChoiceSource choice_source = RuntimeChoiceSource::default_;
    LaunchProfile launch_profile;
    std::vector<EmulatorOption> options;  // ≤ 32

    friend bool operator==(const RuntimeResolution&, const RuntimeResolution&) = default;
};
// `GET /runtime/packages`
struct RuntimePackage {
    std::string package;
    PackageKind kind = PackageKind::emulator;
    std::string index_sha256;
    std::int64_t size = 0;
    std::vector<std::string> systems;  // ≤ 128
    std::int64_t games = 0;

    friend bool operator==(const RuntimePackage&, const RuntimePackage&) = default;
};
struct RuntimeSet {
    std::vector<RuntimePackage> items;  // ≤ 4096, kolejność instalacji
};

// Parametry zapytania `GET /library` (bez `?`). Tryb wynika z `since` albo `cursor` (oba naraz → 400).
struct LibraryQuery {
    std::optional<std::int64_t> since;
    std::optional<std::string> cursor;
    std::size_t limit = kDefaultLibraryPage;

    friend bool operator==(const LibraryQuery&, const LibraryQuery&) = default;
};

// --------------------------------------------------------------------------------------------------- pakiety
inline constexpr std::size_t kMaxUpdateCheckItems = 1000;

// Id pakietu zgodne z wyrażeniem rodzaju (C-24); jedno miejsce reguły dla serwera, klienta i es_manifest.
[[nodiscard]] bool valid_package_id(PackageKind kind, std::string_view id) noexcept;
// Rodzaj pakietu z prefiksu id; nullopt, gdy id nie pasuje do żadnego wyrażenia.
[[nodiscard]] std::optional<PackageKind> package_kind_of(std::string_view id) noexcept;

struct PackageVersionRef {
    std::string package;
    std::string index_sha256;  // 64 znaki hex, małe litery

    friend bool operator==(const PackageVersionRef&, const PackageVersionRef&) = default;
};

// `POST /updates/check` (ADR 0002): 1–1000 pozycji, każdy pakiet raz (duplikat → `validation_failed`).
struct UpdateCheckRequest {
    std::vector<PackageVersionRef> items;

    friend bool operator==(const UpdateCheckRequest&, const UpdateCheckRequest&) = default;
};

struct UpdateCheckResponse {
    std::vector<PackageVersionRef> changed;  // bieżący `index_sha256` inny niż podany
    std::vector<std::string> gone;           // brak pakietu albo wersji `current`

    friend bool operator==(const UpdateCheckResponse&, const UpdateCheckResponse&) = default;
};

// ------------------------------------------------------------------- lokalna kopia grafik (ADR 0020)
inline constexpr std::size_t kMaxMediaPlanItems = 5000;  // MediaPlanPage.items, `limit`
inline constexpr std::size_t kDefaultMediaPlanItems = 1000;
inline constexpr std::size_t kMaxDeviceMediaItems = 1000;  // DeviceMediaReport.items

struct MediaPlanSource {
    MediaFetchSource type = MediaFetchSource::server;
    std::optional<std::string> ref;  // identyfikator u dostawcy; brak dla `server`

    friend bool operator==(const MediaPlanSource&, const MediaPlanSource&) = default;
};

// Pozycja do pobrania: `sha256` = identyfikator grafiki (`GET /media/{sha256}?v=<variant>`).
struct MediaPlanItem {
    std::string game_id;  // klucz gry
    MediaKind kind = MediaKind::cover;
    std::string sha256;
    MediaVariant variant = MediaVariant::orig;
    std::vector<MediaPlanSource> sources;  // 1–4, pierwsze zawsze `server`

    friend bool operator==(const MediaPlanItem&, const MediaPlanItem&) = default;
};

struct MediaPlanPage {
    std::vector<MediaPlanItem> items;
    std::optional<std::string> next_cursor;  // w JSON zawsze obecne, `null` = koniec

    friend bool operator==(const MediaPlanPage&, const MediaPlanPage&) = default;
};

// Grafika, którą urządzenie ma lokalnie (`sha256` jak w planie).
struct DeviceMediaItem {
    std::string game_id;  // klucz gry
    MediaKind kind = MediaKind::cover;
    std::string sha256;
    MediaFetchSource source = MediaFetchSource::server;

    friend bool operator==(const DeviceMediaItem&, const DeviceMediaItem&) = default;
};

struct DeviceMediaReport {
    std::vector<DeviceMediaItem> items;  // 1–1000

    friend bool operator==(const DeviceMediaReport&, const DeviceMediaReport&) = default;
};

// ------------------------------------------------------------------------- wybór grafik (ADR 0020, Etap 7)
inline constexpr std::size_t kMaxArtChoices = 1000;      // ArtChoicePage.items
inline constexpr std::size_t kMaxArtChoiceReport = 500;  // ArtChoiceReport.items

// Która grafika u dostawcy jest wybrana. Serwer nie zna jej treści ani adresu: `ref` to identyfikator zasobu,
// z którego klient składa adres według wbudowanego szablonu dostawcy.
struct ArtChoice {
    std::string target;                 // klucz gry albo `sys:<id systemu>`
    MediaKind kind = MediaKind::cover;  // cover, hero, logo
    bool animated = false;
    std::optional<ArtProvider> provider;  // brak (razem z `ref`) = wybór cofnięty
    std::string ref;
    bool manual = false;  // ręczny wybór konta; inaczej wspólny wybór automatyczny

    friend bool operator==(const ArtChoice&, const ArtChoice&) = default;
};

// `ref` grafiki u dostawcy. Nazwy plików Libretro mają spacje i znaki spoza ASCII; odpada wszystko, co
// mogłoby zmienić adres.
[[nodiscard]] bool valid_art_ref(std::string_view s) noexcept;
struct ArtChoicePage {
    std::vector<ArtChoice> items;  // zmiany po `since`, od najstarszej
    std::int64_t rev = 0;          // następne `since`
    bool more = false;

    friend bool operator==(const ArtChoicePage&, const ArtChoicePage&) = default;
};

struct ArtChoiceReport {
    std::vector<ArtChoice> items;  // 1–500

    friend bool operator==(const ArtChoiceReport&, const ArtChoiceReport&) = default;
};

inline constexpr std::size_t kMaxSeriesPage = 500;    // GameSeriesPage.items
inline constexpr std::size_t kMaxSeriesReport = 100;  // GameSeriesReport.items
inline constexpr std::size_t kMaxSeriesNames = 8;     // GameSeries.series, GameSeries.groups
inline constexpr std::size_t kMaxSeriesBytes = 800;   // wszystkie nazwy wpisu razem z `target`
inline constexpr std::string_view kSeriesTarget = "series:";

// Serie gry albo serie nadrzędne serii (7-7c). Wynik automatyczny jest wspólny, poprawka gracza należy do
// konta i wygrywa.
struct GameSeries {
    std::string target;                              // klucz gry albo `series:<nazwa>`
    std::optional<std::vector<std::string>> series;  // pusta = bez serii (nadrzędnych); brak = wpis cofnięty
    std::vector<std::string> groups;                 // światy i marki; tylko dla gry
    std::int64_t order = 0;  // premiera w sekundach UTC, także przed 1970; 0 = nieznana
    bool manual = false;

    friend bool operator==(const GameSeries&, const GameSeries&) = default;
};
struct GameSeriesPage {
    std::vector<GameSeries> items;  // zmiany po `since`, od najstarszej
    std::int64_t rev = 0;           // następne `since`
    bool more = false;

    friend bool operator==(const GameSeriesPage&, const GameSeriesPage&) = default;
};
// Poprawianie dopasowania opisu przez administratora (8-70).
inline constexpr std::size_t kMaxDescriptionCandidates = 50;
struct DescriptionQuery {
    std::string query;  // pusta = tytuł, po którym serwer szuka teraz

    friend bool operator==(const DescriptionQuery&, const DescriptionQuery&) = default;
};
struct DescriptionCandidate {
    std::int64_t id = 0;
    std::string title;
    std::optional<int> year;

    friend bool operator==(const DescriptionCandidate&, const DescriptionCandidate&) = default;
};
struct DescriptionCandidates {
    std::string title;  // nazwa, po której serwer szuka teraz
    bool manual = false;
    std::vector<DescriptionCandidate> items;

    friend bool operator==(const DescriptionCandidates&, const DescriptionCandidates&) = default;
};
struct DescriptionMatch {
    std::string title;               // pusta = dopasowanie automatyczne
    std::optional<std::int64_t> id;  // pozycja z listy; brak = sama nazwa

    friend bool operator==(const DescriptionMatch&, const DescriptionMatch&) = default;
};
// Miejsce wydania ustalone przez administratora (8-75).
struct ReleaseFix {
    bool automatic = false;           // true = znów według list serwera, wtedy bez `main`
    std::optional<std::string> main;  // klucz gry, do której należy wydanie; brak = osobna gra

    friend bool operator==(const ReleaseFix&, const ReleaseFix&) = default;
};
// Gry, których serwer nie ma w bibliotece (Steam, 8-58): numer w sklepie i tytuł wystarczą do rozpoznania.
struct SeriesLookup {
    struct Game {
        std::string game;  // `steam:<numer>`
        std::string title;

        friend bool operator==(const Game&, const Game&) = default;
    };
    std::vector<Game> games;  // 1–100

    friend bool operator==(const SeriesLookup&, const SeriesLookup&) = default;
};
struct GameSeriesReport {
    std::vector<GameSeries> items;  // 1–100

    friend bool operator==(const GameSeriesReport&, const GameSeriesReport&) = default;
};
[[nodiscard]] bool valid_series_name(std::string_view s) noexcept;

inline constexpr std::size_t kMaxSeriesArt = 3000;     // SeriesArtList.items; mieści się w `kMaxResponseBody`
inline constexpr std::size_t kMaxSeriesArtName = 200;  // bajty
[[nodiscard]] bool valid_series_art_name(std::string_view s) noexcept;

// Ilustracje serii (8-6): nazwa pliku u właściciela serwera i identyfikator (`GET /series-art/{sha256}`).
struct SeriesArtItem {
    std::string name;
    std::string id;

    friend bool operator==(const SeriesArtItem&, const SeriesArtItem&) = default;
};
struct SeriesArtList {
    std::vector<SeriesArtItem> items;  // przy powtórzonej nazwie obowiązuje pierwsza

    friend bool operator==(const SeriesArtList&, const SeriesArtList&) = default;
};
[[nodiscard]] bool valid_series_entry(
    const GameSeries& v) noexcept;  // rozmiar, seria nie jest swoją nadrzędną

inline constexpr std::int64_t kSaveChunk = 4LL << 20U;      // każdy kawałek pliku poza ostatnim
inline constexpr std::int64_t kMaxSaveBundle = 1LL << 30U;  // bajty wszystkich plików paczki
inline constexpr std::size_t kMaxSaveFiles = 1000;
inline constexpr std::size_t kMaxSaveBundles = 256;  // SaveList.bundles
inline constexpr std::size_t kMaxSaveVersions = 11;  // bieżąca i 10 poprzednich
inline constexpr int kSaveSlots = 4;

// Paczka zapisów gry (6c). Pojęcia emulatora są tylko nazwami; serwer nie zna ich formatów.
struct SaveBundleKey {
    std::string family;
    std::string core;  // `_` = rodzina bez rdzeni
    int slot = 1;      // „przejście” gry
    SaveKind kind = SaveKind::saves;

    friend bool operator==(const SaveBundleKey&, const SaveBundleKey&) = default;
};
struct SaveVersion {
    std::int64_t id = 0;        // rosną w obrębie serwera
    std::int64_t saved_at = 0;  // UTC ms, zegar serwera
    std::string device;         // pusta = urządzenie usunięte
    std::int64_t files = 0;
    std::int64_t size = 0;

    friend bool operator==(const SaveVersion&, const SaveVersion&) = default;
};
struct SaveBundle {
    SaveBundleKey key;
    std::vector<SaveVersion> versions;  // od bieżącej

    friend bool operator==(const SaveBundle&, const SaveBundle&) = default;
};
// Slot, w którym gracz gra (6c-3); wspólny dla urządzeń konta, wygrywa późniejszy wybór.
struct SaveSlot {
    int slot = 1;
    std::int64_t at = 0;  // UTC ms, zegar urządzenia; 0 = nikt nie wybierał

    friend bool operator==(const SaveSlot&, const SaveSlot&) = default;
};
struct SaveList {
    std::vector<SaveBundle> bundles;
    SaveSlot active;

    friend bool operator==(const SaveList&, const SaveList&) = default;
};
// Bieżące wersje nowsze niż `since`, rosnąco po numerze; pełna strona = pytać dalej od ostatniego numeru.
inline constexpr std::size_t kMaxSaveChanges = 500;
struct SaveChange {
    std::string game;
    SaveBundleKey key;
    std::int64_t version = 0;

    friend bool operator==(const SaveChange&, const SaveChange&) = default;
};
struct SaveChanges {
    std::vector<SaveChange> items;

    friend bool operator==(const SaveChanges&, const SaveChanges&) = default;
};
struct SaveFile {
    std::string name;  // ścieżka względna, `/`
    std::int64_t size = 0;
    std::int64_t mtime = 0;           // UTC ms
    std::vector<std::string> chunks;  // SHA-256

    friend bool operator==(const SaveFile&, const SaveFile&) = default;
};
struct SaveFiles {
    std::vector<SaveFile> files;

    friend bool operator==(const SaveFiles&, const SaveFiles&) = default;
};
struct SaveCommit {
    SaveBundleKey key;
    std::int64_t base = 0;  // bieżąca wersja, od której zaczynał klient; 0 = nie było żadnej
    std::vector<SaveFile> files;

    friend bool operator==(const SaveCommit&, const SaveCommit&) = default;
};
struct SaveCommitResult {
    std::int64_t version = 0;          // 0 = jeszcze nie zapisano, najpierw `missing`
    std::vector<std::string> missing;  // kawałki do wysłania

    friend bool operator==(const SaveCommitResult&, const SaveCommitResult&) = default;
};
[[nodiscard]] bool valid_save_game(std::string_view s) noexcept;
[[nodiscard]] bool valid_sha256_hex(std::string_view s) noexcept;

inline constexpr std::size_t kMaxCollectionPage = 500;    // CollectionPage.items
inline constexpr std::size_t kMaxCollectionReport = 100;  // CollectionReport.items

// Kolekcja gracza (7-7b) to zbiór wpisów „gra należy / nie należy”, więc dwa urządzenia nie kasują sobie
// zmian.
struct CollectionEntry {
    std::string name;
    std::string game;  // klucz gry
    bool member = false;

    friend bool operator==(const CollectionEntry&, const CollectionEntry&) = default;
};
struct CollectionPage {
    std::vector<CollectionEntry> items;  // zmiany po `since`, od najstarszej
    std::int64_t rev = 0;                // następne `since`
    bool more = false;

    friend bool operator==(const CollectionPage&, const CollectionPage&) = default;
};
struct CollectionReport {
    std::vector<CollectionEntry> items;  // 1–100

    friend bool operator==(const CollectionReport&, const CollectionReport&) = default;
};
[[nodiscard]] bool valid_collection_name(std::string_view s) noexcept;

// Ustawienia gracza (6d-2): treść wartości zna tylko klient. Odpowiedź niesie całość, żądanie same zmiany.
inline constexpr std::size_t kMaxAccountSettings = 64;
inline constexpr std::size_t kMaxAccountSettingValue = 128U * 1024U;
inline constexpr std::size_t kMaxAccountSettingsBytes = 384U * 1024U;  // suma wartości konta
struct AccountSetting {
    std::string key;
    std::string value;

    friend bool operator==(const AccountSetting&, const AccountSetting&) = default;
};
struct AccountSettings {
    std::vector<AccountSetting> items;

    friend bool operator==(const AccountSettings&, const AccountSettings&) = default;
};
[[nodiscard]] bool valid_account_setting(const AccountSetting& s) noexcept;

// Zaszyfrowane klucze serwisów gracza (8-64). Serwer zna tylko właściciela, numer i wymiary; treść odczytuje
// wyłącznie klient. Pola binarne w base64url bez dopełnienia.
inline constexpr std::size_t kMaxVaultData = 65536;  // znaków, czyli 48 KiB
struct SecretVault {
    std::string vault_id;       // 32 znaki hex, nowy po każdym wyzerowaniu
    std::int64_t revision = 1;  // każdy zapis o 1 więcej
    std::string salt;           // 16 bajtów
    int memory_kib = 65536;     // 65536–262144
    int iterations = 3;         // 3–10
    int parallelism = 4;        // 1–8
    VaultBox wrapped_dek;
    VaultBox payload;

    friend bool operator==(const SecretVault&, const SecretVault&) = default;
};
struct SecretVaultReset {
    std::string password;  // hasło konta
    std::string vault_id;  // usuwana paczka

    friend bool operator==(const SecretVaultReset&, const SecretVaultReset&) = default;
};

struct VaultKeyRequest {
    std::string public_key;  // X25519 32 bajty (base64url, 43 znaki)

    friend bool operator==(const VaultKeyRequest&, const VaultKeyRequest&) = default;
};

struct VaultKeyRequestItem {
    std::int64_t device_id = 0;
    std::string device_name;
    std::string public_key;

    friend bool operator==(const VaultKeyRequestItem&, const VaultKeyRequestItem&) = default;
};

struct VaultKeyRequestList {
    std::vector<VaultKeyRequestItem> items;

    friend bool operator==(const VaultKeyRequestList&, const VaultKeyRequestList&) = default;
};

struct VaultKeyGrant {
    std::string ephemeral_public;  // X25519 32 bajty (base64url, 43 znaki)
    VaultBox box;                  // zaszyfrowany klucz sejfu (32 bajty)

    friend bool operator==(const VaultKeyGrant&, const VaultKeyGrant&) = default;
};

// ------------------------------------------------------------------------------------------ sesje gry
inline constexpr std::size_t kMaxPlaySessions = 100;  // PlaySessionsRequest.sessions

struct PlaySession {
    std::int64_t client_session_id = 0;
    std::string game_id;  // klucz gry
    std::int64_t started_at = 0;
    std::int64_t ended_at = 0;

    friend bool operator==(const PlaySession&, const PlaySession&) = default;
};

struct PlaySessionsRequest {
    std::vector<PlaySession> sessions;  // 1–100

    friend bool operator==(const PlaySessionsRequest&, const PlaySessionsRequest&) = default;
};

struct PlaySessionsResponse {
    std::vector<std::int64_t> accepted;  // także wcześniej przyjęte (C-9)

    friend bool operator==(const PlaySessionsResponse&, const PlaySessionsResponse&) = default;
};

// ----------------------------------------------------------------------- panel lokalny (admin-local.yaml)
inline constexpr std::size_t kMaxAdminPage = 1000;
inline constexpr std::size_t kMaxEnrollCodes = 256;
inline constexpr std::size_t kMaxWebRows = 1000;  // zaproszenia i połączenia Google, każde osobno
inline constexpr std::size_t kMaxSecretValue = 4096;

struct AdminUser {
    std::int64_t id = 0;
    std::string login;
    UserRole role = UserRole::user;
    std::optional<std::string> steam_id64;  // 17 cyfr
    std::int64_t created_at = 0;
    std::optional<std::int64_t> disabled_at;
    int devices = 0;

    friend bool operator==(const AdminUser&, const AdminUser&) = default;
};

struct AdminUserPage {
    std::vector<AdminUser> items;  // ≤ kMaxAdminPage
    std::optional<std::string> next_cursor;

    friend bool operator==(const AdminUserPage&, const AdminUserPage&) = default;
};

struct AdminUserCreate {
    std::string login;
    std::string password;
    UserRole role = UserRole::user;
    std::optional<std::string> steam_id64;

    friend bool operator==(const AdminUserCreate&, const AdminUserCreate&) = default;
};

// Zmiana konta: brak pola = bez zmiany; `steam_id64` może zostać jawnie wyczyszczone (`null`).
struct AdminUserPatch {
    std::optional<UserRole> role;
    std::optional<std::string> password;
    std::optional<std::optional<std::string>> steam_id64;
    std::optional<bool> disabled;

    friend bool operator==(const AdminUserPatch&, const AdminUserPatch&) = default;
};

struct EnrollCodeCreate {
    std::int64_t user_id = 0;
    int ttl_s = 600;  // 60–600

    friend bool operator==(const EnrollCodeCreate&, const EnrollCodeCreate&) = default;
};

struct UserEnrollCodeCreate {
    std::optional<VaultBox> vault_transfer;

    friend bool operator==(const UserEnrollCodeCreate&, const UserEnrollCodeCreate&) = default;
};

struct EnrollCodeCreated {
    std::int64_t id = 0;
    std::string code;
    std::int64_t user_id = 0;
    std::int64_t expires_at = 0;
    std::string server_id;
    std::string cert_sha256;
    std::string enroll_uri;  // esn-enroll:?host=…&port=…&code=…&fp=…

    friend bool operator==(const EnrollCodeCreated&, const EnrollCodeCreated&) = default;
};

struct EnrollCodeInfo {
    std::int64_t id = 0;
    std::int64_t user_id = 0;
    std::int64_t created_at = 0;
    std::int64_t expires_at = 0;
    std::optional<std::int64_t> used_at;

    friend bool operator==(const EnrollCodeInfo&, const EnrollCodeInfo&) = default;
};

// Strona serwera w panelu (6b-16): zaproszenia i konta połączone z Google.
struct WebInviteInfo {
    std::int64_t id = 0;
    std::string email;
    std::optional<std::string> login;  // konto do połączenia; brak = gość zakłada nowe
    std::int64_t expires_at = 0;

    friend bool operator==(const WebInviteInfo&, const WebInviteInfo&) = default;
};

struct WebLinkInfo {
    std::int64_t user_id = 0;
    std::string login;
    std::string email;

    friend bool operator==(const WebLinkInfo&, const WebLinkInfo&) = default;
};

struct WebAdminState {
    bool google_ready = false;
    std::string redirect_uri;  // do wpisania w Google Cloud; pusty = strona wyłączona w konfiguracji
    std::vector<WebInviteInfo> invites;
    std::vector<WebLinkInfo> links;

    friend bool operator==(const WebAdminState&, const WebAdminState&) = default;
};

// Adres nasłuchu serwera w panelu (`/admin/server/listen`): pierwszy nasłuch prywatny.
struct ServerListen {
    std::string address;
    int port = 0;
    bool local_only = false;             // żaden nasłuch nie jest osiągalny z innego urządzenia
    std::vector<std::string> addresses;  // adresy IPv4 tego komputera do wyboru
    friend bool operator==(const ServerListen&, const ServerListen&) = default;
};

struct ServerListenChange {
    std::string address;
    int port = 0;
    friend bool operator==(const ServerListenChange&, const ServerListenChange&) = default;
};

// Wersja programu serwera w panelu (`/admin/server/update`, 8-3).
struct ServerUpdate {
    std::string version;
    std::optional<std::string> available;  // nowsza, pobrana i podpisana
    std::optional<std::string> failed;     // próba z tego uruchomienia: wróciła poprzednia wersja
    friend bool operator==(const ServerUpdate&, const ServerUpdate&) = default;
};

struct WebInviteCreate {
    std::string email;
    std::optional<std::string> login;

    friend bool operator==(const WebInviteCreate&, const WebInviteCreate&) = default;
};

struct WebInviteCreated {
    std::string url;  // zwracany tylko raz

    friend bool operator==(const WebInviteCreated&, const WebInviteCreated&) = default;
};

struct EnrollCodeList {
    std::vector<EnrollCodeInfo> items;  // ≤ kMaxEnrollCodes

    friend bool operator==(const EnrollCodeList&, const EnrollCodeList&) = default;
};

// Korzeń biblioteki na dysku serwera (`/admin/library-roots`, ADR 0016).
inline constexpr std::size_t kMaxLibraryRoots = 64;

struct LibraryRoot {
    std::int64_t id = 0;
    LibraryRootKind kind = LibraryRootKind::roms;
    std::string path;
    std::string label;
    std::optional<std::string> system_hint;
    int io_threads = 2;
    std::optional<int> scan_interval_h;
    int files = 0;
    int games = 0;
    int files_missing = 0;             // ROM-y: pliki gier, których ostatni skan nie znalazł (8-98)
    std::vector<std::string> systems;  // ROM-y: systemy z grami w korzeniu (6b-4)
    std::vector<std::string> unknown;  // ROM-y: foldery bez rozpoznanego systemu
    std::optional<std::int64_t> last_scan_at;

    friend bool operator==(const LibraryRoot&, const LibraryRoot&) = default;
};

struct LibraryRootList {
    std::vector<LibraryRoot> items;  // ≤ kMaxLibraryRoots

    friend bool operator==(const LibraryRootList&, const LibraryRootList&) = default;
};

struct LibraryRootCreate {
    LibraryRootKind kind = LibraryRootKind::roms;
    std::string path;  // filtr wstępny `ServerAbsPath`; reguły dysku sprawdza serwer
    std::string label;
    std::optional<std::string> system_hint;
    int io_threads = 2;
    int scan_interval_h = 24;

    friend bool operator==(const LibraryRootCreate&, const LibraryRootCreate&) = default;
};

// Gra GOG w panelu (lista gier GOG): tylko posiadane gry, bez DLC. `size` = suma manifestów bieżącej wersji.
inline constexpr std::size_t kMaxGogGames = 2000;
struct GogGame {
    std::string product_id;
    std::string title;  // ≤ 256 znaków; pusty = metadane jeszcze nie pobrane
    std::optional<std::string> build_id;
    std::optional<std::int64_t> size;
    std::optional<std::int64_t> download_bytes;
    std::optional<std::int64_t> reused_bytes;
    GogGameState state = GogGameState::not_ingested;
    std::optional<std::string> error;  // tylko `failed`

    friend bool operator==(const GogGame&, const GogGame&) = default;
};

struct GogGameList {
    std::vector<GogGame> items;  // ≤ kMaxGogGames, alfabetycznie

    friend bool operator==(const GogGameList&, const GogGameList&) = default;
};

// Extras gier GOG w panelu (5c-12): najpierw czekające na decyzję (`pending`), potem tytuł gry i nazwa.
inline constexpr std::size_t kMaxGogExtras = 50000;
struct GogExtraItem {
    std::string product_id;
    std::string title;  // tytuł gry ≤ 256 znaków; pusty = metadane jeszcze nie pobrane
    std::string extra_id;
    std::string name;  // ≤ 256 znaków
    std::int64_t size = 0;
    ExtrasClass cls = ExtrasClass::other;
    ExtrasDecision decision = ExtrasDecision::include;
    bool unavailable = false;  // GOG nie wydaje pliku; bez ponawiania do ręcznego pobrania gry (5c-14)

    friend bool operator==(const GogExtraItem&, const GogExtraItem&) = default;
};

struct GogExtraList {
    std::vector<GogExtraItem> items;  // ≤ kMaxGogExtras

    friend bool operator==(const GogExtraList&, const GogExtraList&) = default;
};

// Decyzja administratora dla pozycji extras: POBIERZ (`true`) albo POMIŃ (`false`), na stałe.
struct GogExtraDecision {
    bool download = false;

    friend bool operator==(const GogExtraDecision&, const GogExtraDecision&) = default;
};

// Folder extras GOG na serwerze wybrany przez administratora (5b-5); nullopt = nie wybrano, extras czekają.
struct GogExtrasFolder {
    std::optional<std::string> path;

    friend bool operator==(const GogExtrasFolder&, const GogExtrasFolder&) = default;
};

// Weryfikacja magazynu GOG w tle (5b-4a): chunki razem i sprawdzone w okresie `gog.verify_interval`, złe
// (usunięte i naprawiane pobieraniem), sieroty z ostatniego przeglądu katalogów, bieżące zadanie.
struct GogVerifyStatus {
    std::int64_t chunks_total = 0;
    std::int64_t chunks_verified = 0;
    std::int64_t bad_total = 0;
    std::optional<std::int64_t> last_bad_at;
    std::int64_t orphan_files = 0;
    std::int64_t orphan_bytes = 0;
    std::optional<std::int64_t> scanned_at;
    std::int64_t micro_deleted = 0;  // mikrochunki GogGui usunięte (treść w kontenerze SFC, 5b-4b)
    std::int64_t micro_bytes = 0;
    std::optional<ServerJobState> job_state;  // nullopt = brak aktywnego zadania `gog_verify`

    friend bool operator==(const GogVerifyStatus&, const GogVerifyStatus&) = default;
};

struct AdminDevice {
    std::int64_t id = 0;
    std::int64_t user_id = 0;
    std::string login;
    std::string name;
    DeviceState state = DeviceState::active;
    std::int64_t created_at = 0;
    std::optional<std::int64_t> last_seen;
    std::optional<std::int64_t> revoked_at;

    friend bool operator==(const AdminDevice&, const AdminDevice&) = default;
};

struct AdminDevicePage {
    std::vector<AdminDevice> items;  // ≤ kMaxAdminPage
    std::optional<std::string> next_cursor;

    friend bool operator==(const AdminDevicePage&, const AdminDevicePage&) = default;
};

struct SecretStatus {
    SecretName name = SecretName::github_token;
    bool set = false;
    std::optional<std::int64_t> updated_at;

    friend bool operator==(const SecretStatus&, const SecretStatus&) = default;
};

struct SecretStatusList {
    std::vector<SecretStatus> items;

    friend bool operator==(const SecretStatusList&, const SecretStatusList&) = default;
};

// Tylko zapis: wartości nie ma w żadnej odpowiedzi ani logu.
// Panel „Emulatory” (6b-9a, `/admin/emulators`): emulator albo rdzeń potrzebny bibliotece ROM-ów.
struct AdminEmulatorItem {
    std::string id;  // id emulatora albo nazwa rdzenia
    bool core = false;
    std::string title;
    std::string source;
    UpdatePolicy update_policy = UpdatePolicy::auto_;
    std::optional<std::string> version;  // pakiet dla klientów; brak = jeszcze niepobrany
    std::optional<std::int64_t> size;
    std::optional<std::int64_t> release_id;       // wydanie `current` (wycofanie); rdzenie nie mają
    std::optional<std::string> previous_version;  // do niej wraca wycofanie; brak = nie ma do czego wrócić
    std::optional<std::int64_t> pending_id;  // wydanie czekające na zgodę; rdzeń: tylko `pending_version`
    std::optional<std::string> pending_version;
    std::optional<std::string> pending_sha256;
    std::optional<ReleaseHoldReason> hold_reason;
    friend bool operator==(const AdminEmulatorItem&, const AdminEmulatorItem&) = default;
};
struct AdminEmulatorList {
    std::vector<AdminEmulatorItem> items;
    friend bool operator==(const AdminEmulatorList&, const AdminEmulatorList&) = default;
};
// BIOS-y (6b-9b, `/admin/bios`): pliki potrzebne rdzeniom i emulatorom biblioteki.
struct AdminBiosItem {
    std::string path;  // względem folderu BIOS-ów
    bool required = false;
    std::vector<std::string> used_by;
    std::optional<std::int64_t> size;       // brak = pliku nie ma
    std::optional<BiosVerification> state;  // brak = pliku nie ma
    friend bool operator==(const AdminBiosItem&, const AdminBiosItem&) = default;
};
struct AdminBios {
    std::optional<std::string> folder;
    std::vector<AdminBiosItem> items;
    friend bool operator==(const AdminBios&, const AdminBios&) = default;
};
// Nieużywane pliki (8-102, `/admin/unused`): stare i usunięte wersje, które serwer skasuje. `held` = czeka na
// zgodę. `items` od największych, najwyżej 2000; `count` i `bytes` obejmują wszystkie.
struct AdminUnusedItem {
    std::string title;
    PackageKind kind = PackageKind::gog_game;
    std::string label;
    std::int64_t size = 0;
    bool replaced = false;  // jest nowsza wersja; false = usunięte z serwera
    friend bool operator==(const AdminUnusedItem&, const AdminUnusedItem&) = default;
};
struct AdminUnused {
    bool held = false;
    std::int64_t count = 0;
    std::int64_t bytes = 0;
    std::vector<AdminUnusedItem> items;
    friend bool operator==(const AdminUnused&, const AdminUnused&) = default;
};
// Kopie zapasowe bazy (6b-17, `/admin/backup`).
struct AdminBackupCopy {
    std::string name;
    std::int64_t at = 0;
    std::int64_t size = 0;
    bool delivered = false;  // jest w wybranym folderze, nie tylko na serwerze
    friend bool operator==(const AdminBackupCopy&, const AdminBackupCopy&) = default;
};
struct AdminBackup {
    std::optional<std::string> folder;
    bool running = false;
    std::optional<std::string> error;     // ostatnia próba nieudana
    std::vector<AdminBackupCopy> copies;  // od najnowszej
    friend bool operator==(const AdminBackup&, const AdminBackup&) = default;
};
struct ReleaseApprove {
    std::string expected_sha256;  // skrót widziany przez administratora
    friend bool operator==(const ReleaseApprove&, const ReleaseApprove&) = default;
};

// Logowanie serwera do GOG (admin-local.yaml `/admin/gog/*`, ADR 0001).
struct GogLoginStart {
    std::string login_id;  // 22 znaki base64url
    std::string auth_url;  // https://auth.gog.com/…, bez sekretów
    std::int64_t expires_at = 0;

    friend bool operator==(const GogLoginStart&, const GogLoginStart&) = default;
};

// Dokładnie jedno z `redirect_url` (wklejony adres końcowy) i `code`.
struct GogLoginFinish {
    std::string login_id;
    std::optional<std::string> redirect_url;
    std::optional<std::string> code;

    friend bool operator==(const GogLoginFinish&, const GogLoginFinish&) = default;
};

struct GogStatus {
    GogAccountState state = GogAccountState::disconnected;
    std::optional<std::string> gog_user_id;
    int products_owned = 0;
    int products_ingested = 0;
    std::optional<std::int64_t> last_library_refresh_at;
    std::optional<std::int64_t> next_check_at;
    std::optional<std::string> last_error;

    friend bool operator==(const GogStatus&, const GogStatus&) = default;
};

// Ręczne odświeżenie listy gier albo sprawdzenie buildów (`POST /admin/gog/sync`).
struct GogSyncRequest {
    ServerJobKind job = ServerJobKind::gog_library_refresh;  // tylko `gog_library_refresh` i `gog_check`
    std::optional<std::vector<std::string>> product_ids;     // tylko `gog_check`; brak = wszystkie posiadane

    friend bool operator==(const GogSyncRequest&, const GogSyncRequest&) = default;
};

struct JobsCreated {
    std::vector<std::int64_t> job_ids;

    friend bool operator==(const JobsCreated&, const JobsCreated&) = default;
};

struct SecretPut {
    std::string value;  // 1–4096 znaków, bez znaków sterujących

    friend bool operator==(const SecretPut&, const SecretPut&) = default;
};

// Zadanie serwera w panelu (`Job`). `error.code` = `internal` z opisem z kolejki (bez danych wrażliwych).
struct JobError {
    ErrorCode code = ErrorCode::internal;
    std::optional<std::string> detail;  // ≤ 512 bajtów

    friend bool operator==(const JobError&, const JobError&) = default;
};

struct Job {
    std::int64_t id = 0;
    ServerJobKind kind = ServerJobKind::gc;
    std::optional<std::string> target;
    ServerJobState state = ServerJobState::queued;
    int priority = 0;  // 0–100
    int attempts = 0;  // 0–1000
    std::optional<std::int64_t> next_run_at;
    std::int64_t progress_done = 0;
    std::int64_t progress_total = 0;
    std::optional<std::string> progress_phase;  // faza zadania wieloetapowego, patrz `valid_job_phase`
    std::optional<JobError> error;
    std::int64_t created_at = 0;
    std::int64_t updated_at = 0;

    friend bool operator==(const Job&, const Job&) = default;
};

struct JobPage {
    std::vector<Job> items;  // ≤ kMaxAdminPage
    std::optional<std::string> next_cursor;

    friend bool operator==(const JobPage&, const JobPage&) = default;
};

// Ręczne uruchomienie (`POST /admin/jobs`): rodzaje z listy kontraktu, `target` = id (cyfry) albo nazwa.
struct JobCreate {
    ServerJobKind kind = ServerJobKind::gc;
    std::optional<std::string> target;

    friend bool operator==(const JobCreate&, const JobCreate&) = default;
};

// Ustawienia serwera (C-17): stała lista kluczy z zakresem i wartością domyślną; jedno miejsce reguły. `unit`
// i `text` — jednostka i opis dla panelu i `es-admin-cli` (5d-9).
struct SettingSpec {
    std::string_view key;
    int min = 0;
    int max = 0;
    int def = 0;
    std::string_view unit;
    std::string_view text;
};

inline constexpr std::array<SettingSpec, 9> kSettings{{
    {"gog.check_interval", 1, 30, 7, "dni", "Jak często szukać nowych wersji gier GOG"},
    {"gog.library_refresh_interval", 1, 168, 24, "godziny", "Jak często odświeżać listę gier z konta GOG"},
    {"emu.check_interval", 1, 168, 24, "godziny", "Jak często szukać nowych wersji emulatorów"},
    {"media.fetch_concurrency", 1, 8, 4, "naraz", "Ile grafik pobierać jednocześnie"},
    {"gog.verify_interval", 7, 365, 90, "dni",
     "Jak często sprawdzać, czy pobrane pliki GOG nie są uszkodzone"},
    {"client.check_interval", 1, 168, 24, "godziny", "Jak często szukać nowej wersji EmuStart"},
    {"descriptions.recheck_days", 1, 90, 7, "dni", "Jak często ponawiać szukanie brakujących opisów gier"},
    {"library.tombstone_days", 7, 365, 90, "dni",
     "Jak długo pamiętać usunięte gry, żeby zniknęły też u graczy"},
    {"gog.auto_download", 0, 2, 2, "tryb",
     "Co serwer sam pobiera z GOG: 0 = nic, 1 = nowe wersje pobranych gier, 2 = wszystkie gry"},
}};

[[nodiscard]] const SettingSpec* setting_spec(std::string_view key) noexcept;

using Settings = std::map<std::string, int, std::less<>>;

struct SettingsView {
    Settings values;
    Settings defaults;

    friend bool operator==(const SettingsView&, const SettingsView&) = default;
};

// Zmiana ustawień: wartość `nullopt` (JSON `null`) przywraca domyślną.
struct SettingsPatch {
    std::map<std::string, std::optional<int>, std::less<>> changes;

    friend bool operator==(const SettingsPatch&, const SettingsPatch&) = default;
};

[[nodiscard]] ParseResult<Job> parse_job(std::string_view body) noexcept;
[[nodiscard]] ParseResult<JobPage> parse_job_page(std::string_view body) noexcept;
[[nodiscard]] ParseResult<JobCreate> parse_job_create(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SettingsView> parse_settings_view(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SettingsPatch> parse_settings_patch(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const Job& value);
[[nodiscard]] std::string to_json(const JobPage& value);
[[nodiscard]] std::string to_json(const JobCreate& value);
[[nodiscard]] std::string to_json(const SettingsView& value);
[[nodiscard]] std::string to_json(const SettingsPatch& value);

[[nodiscard]] ParseResult<AdminUserCreate> parse_admin_user_create(std::string_view body) noexcept;
[[nodiscard]] ParseResult<AdminUserPatch> parse_admin_user_patch(std::string_view body) noexcept;
[[nodiscard]] ParseResult<EnrollCodeCreate> parse_enroll_code_create(std::string_view body) noexcept;
[[nodiscard]] ParseResult<UserEnrollCodeCreate> parse_user_enroll_code_create(std::string_view body) noexcept;
[[nodiscard]] ParseResult<VaultBox> parse_vault_box(std::string_view body) noexcept;
[[nodiscard]] ParseResult<WebAdminState> parse_web_admin_state(std::string_view body) noexcept;
[[nodiscard]] ParseResult<ServerListen> parse_server_listen(std::string_view body) noexcept;
[[nodiscard]] ParseResult<ServerListenChange> parse_server_listen_change(std::string_view body) noexcept;
[[nodiscard]] ParseResult<ServerUpdate> parse_server_update(std::string_view body) noexcept;
[[nodiscard]] ParseResult<WebInviteCreate> parse_web_invite_create(std::string_view body) noexcept;
[[nodiscard]] ParseResult<WebInviteCreated> parse_web_invite_created(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SecretPut> parse_secret_put(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GogLoginStart> parse_gog_login_start(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GogLoginFinish> parse_gog_login_finish(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GogStatus> parse_gog_status(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GogSyncRequest> parse_gog_sync_request(std::string_view body) noexcept;
[[nodiscard]] ParseResult<JobsCreated> parse_jobs_created(std::string_view body) noexcept;
[[nodiscard]] ParseResult<AdminUser> parse_admin_user(std::string_view body) noexcept;
[[nodiscard]] ParseResult<AdminUserPage> parse_admin_user_page(std::string_view body) noexcept;
[[nodiscard]] ParseResult<EnrollCodeCreated> parse_enroll_code_created(std::string_view body) noexcept;
[[nodiscard]] ParseResult<EnrollCodeList> parse_enroll_code_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<AdminDevicePage> parse_admin_device_page(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SecretStatusList> parse_secret_status_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<LibraryRootCreate> parse_library_root_create(std::string_view body) noexcept;
[[nodiscard]] ParseResult<LibraryRoot> parse_library_root(std::string_view body) noexcept;
[[nodiscard]] ParseResult<LibraryRootList> parse_library_root_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GogVerifyStatus> parse_gog_verify_status(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GogExtrasFolder> parse_gog_extras_folder(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GogGameList> parse_gog_game_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GogExtraList> parse_gog_extra_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GogExtraDecision> parse_gog_extra_decision(std::string_view body) noexcept;
[[nodiscard]] ParseResult<AdminEmulatorList> parse_admin_emulator_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<AdminBios> parse_admin_bios(std::string_view body) noexcept;
[[nodiscard]] ParseResult<AdminBackup> parse_admin_backup(std::string_view body) noexcept;
[[nodiscard]] ParseResult<AdminUnused> parse_admin_unused(std::string_view body) noexcept;
[[nodiscard]] ParseResult<ReleaseApprove> parse_release_approve(std::string_view body) noexcept;

[[nodiscard]] std::string to_json(const AdminUser& value);
[[nodiscard]] std::string to_json(const AdminUserPage& value);
[[nodiscard]] std::string to_json(const AdminUserCreate& value);
[[nodiscard]] std::string to_json(const AdminUserPatch& value);
[[nodiscard]] std::string to_json(const EnrollCodeCreate& value);
[[nodiscard]] std::string to_json(const UserEnrollCodeCreate& value);
[[nodiscard]] std::string to_json(const VaultBox& value);
[[nodiscard]] std::string to_json(const WebAdminState& value);
[[nodiscard]] std::string to_json(const ServerListen& value);
[[nodiscard]] std::string to_json(const ServerListenChange& value);
[[nodiscard]] std::string to_json(const ServerUpdate& value);
[[nodiscard]] std::string to_json(const WebInviteCreate& value);
[[nodiscard]] std::string to_json(const WebInviteCreated& value);
[[nodiscard]] std::string to_json(const EnrollCodeCreated& value);
[[nodiscard]] std::string to_json(const EnrollCodeList& value);
[[nodiscard]] std::string to_json(const AdminDevicePage& value);
[[nodiscard]] std::string to_json(const SecretStatusList& value);
[[nodiscard]] std::string to_json(const LibraryRoot& value);
[[nodiscard]] std::string to_json(const LibraryRootList& value);
[[nodiscard]] std::string to_json(const LibraryRootCreate& value);
[[nodiscard]] std::string to_json(const GogVerifyStatus& value);
[[nodiscard]] std::string to_json(const AdminUnused& value);
[[nodiscard]] std::string to_json(const GogExtrasFolder& value);
[[nodiscard]] std::string to_json(const GogGameList& value);
[[nodiscard]] std::string to_json(const GogExtraList& value);
[[nodiscard]] std::string to_json(const GogExtraDecision& value);
[[nodiscard]] std::string to_json(const AdminEmulatorList& value);
[[nodiscard]] std::string to_json(const AdminBios& value);
[[nodiscard]] std::string to_json(const AdminBackup& value);
[[nodiscard]] std::string to_json(const ReleaseApprove& value);
[[nodiscard]] std::string to_json(const SecretPut& value);
[[nodiscard]] std::string to_json(const GogLoginStart& value);
[[nodiscard]] std::string to_json(const GogLoginFinish& value);
[[nodiscard]] std::string to_json(const GogStatus& value);
[[nodiscard]] std::string to_json(const GogSyncRequest& value);
[[nodiscard]] std::string to_json(const JobsCreated& value);

// ---------------------------------------------------------------------------------------------------- błędy
struct ProblemError {
    std::string pointer;
    std::string reason;

    friend bool operator==(const ProblemError&, const ProblemError&) = default;
};

// application/problem+json (RFC 9457). `type` = "urn:es:problem:<code>", `status` = http_status(code).
struct Problem {
    std::string type;
    std::string title;
    int status = 500;
    std::optional<std::string> detail;
    std::optional<std::string> instance;  // X-Request-Id
    ErrorCode code = ErrorCode::internal;
    std::optional<std::vector<ProblemError>> errors;
    std::optional<int> retry_after_s;

    friend bool operator==(const Problem&, const Problem&) = default;
};

// Problem dla kodu: `type`, `title` (nazwa kodu) i `status` z tablic es_api. `detail` i `instance` są
// obcinane do limitów schematu (1024 i 64 bajty), żeby zbudowana odpowiedź zawsze przechodziła
// `parse_problem`.
[[nodiscard]] Problem make_problem(ErrorCode code, std::string_view detail = {},
                                   std::string_view instance = {});

// Problem opisujący błąd walidacji żądania (`errors[0]` = {pointer, reason}).
[[nodiscard]] Problem make_problem(const ApiError& error, std::string_view instance = {});

// ----------------------------------------------------------------------------------------------------
// parsery Żądania: limit treści z tablicy tras (`route(...).max_body`).
[[nodiscard]] ParseResult<EnrollRequest> parse_enroll_request(std::string_view body) noexcept;
[[nodiscard]] ParseResult<EnrollPollRequest> parse_enroll_poll_request(std::string_view body) noexcept;
[[nodiscard]] ParseResult<TokenRequest> parse_token_request(std::string_view body) noexcept;
[[nodiscard]] ParseResult<EnrollDecision> parse_enroll_decision(std::string_view body) noexcept;
[[nodiscard]] ParseResult<UpdateCheckRequest> parse_update_check_request(std::string_view body) noexcept;
[[nodiscard]] ParseResult<PlaySessionsRequest> parse_play_sessions_request(std::string_view body) noexcept;
[[nodiscard]] ParseResult<PlaySessionsResponse> parse_play_sessions_response(std::string_view body) noexcept;

// Zapytanie `GET /library`: nieznany albo powtórzony parametr, `since` razem z `cursor`, pusta wartość →
// `bad_request` (400); liczba spoza zakresu albo kursor spoza wzorca → `validation_failed` (422).
[[nodiscard]] ParseResult<LibraryQuery> parse_library_query(std::string_view query) noexcept;
[[nodiscard]] bool valid_cursor(std::string_view s) noexcept;     // ^[A-Za-z0-9_-]{1,256}$
[[nodiscard]] bool is_language_tag(std::string_view s) noexcept;  // BCP 47 wg wzorca `LanguageTag`
[[nodiscard]] bool is_media_mime(std::string_view s) noexcept;
// Zapytanie `GET /media/{sha256}`: puste → `orig`; nieznany albo powtórzony parametr → 400; zły wariant →
// 422.
[[nodiscard]] ParseResult<MediaVariant> parse_media_query(std::string_view query) noexcept;
// `GET /me/media-plan`: tylko `limit` (1–5000, domyślnie 1000); serwer nie wydaje kursorów.
[[nodiscard]] ParseResult<std::size_t> parse_media_plan_query(std::string_view query) noexcept;
[[nodiscard]] ParseResult<MediaPlanPage> parse_media_plan_page(std::string_view body) noexcept;
[[nodiscard]] ParseResult<DeviceMediaReport> parse_device_media_report(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const MediaPlanPage& v);
[[nodiscard]] std::string to_json(const DeviceMediaReport& v);
// `GET /me/art-choices`: tylko `since` (domyślnie 0).
[[nodiscard]] ParseResult<std::int64_t> parse_since_query(std::string_view query) noexcept;
[[nodiscard]] ParseResult<GameSeriesPage> parse_game_series_page(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GameSeriesReport> parse_game_series_report(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const GameSeriesPage& v);
[[nodiscard]] std::string to_json(const GameSeriesReport& v);
[[nodiscard]] ParseResult<DescriptionQuery> parse_description_query(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const DescriptionQuery& v);
[[nodiscard]] ParseResult<DescriptionCandidates> parse_description_candidates(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const DescriptionCandidates& v);
[[nodiscard]] ParseResult<DescriptionMatch> parse_description_match(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const DescriptionMatch& v);
[[nodiscard]] ParseResult<ReleaseFix> parse_release_fix(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const ReleaseFix& v);
[[nodiscard]] ParseResult<SeriesLookup> parse_series_lookup(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const SeriesLookup& v);
[[nodiscard]] ParseResult<SaveChanges> parse_save_changes(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SaveList> parse_save_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SaveSlot> parse_save_slot(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SaveFiles> parse_save_files(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SaveCommit> parse_save_commit(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SaveCommitResult> parse_save_commit_result(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const SaveChanges& v);
[[nodiscard]] std::string to_json(const SaveList& v);
[[nodiscard]] std::string to_json(const SaveSlot& v);
[[nodiscard]] std::string to_json(const SaveFiles& v);
[[nodiscard]] std::string to_json(const SaveCommit& v);
[[nodiscard]] std::string to_json(const SaveCommitResult& v);
[[nodiscard]] ParseResult<SeriesArtList> parse_series_art_list(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const SeriesArtList& v);
[[nodiscard]] ParseResult<CollectionPage> parse_collection_page(std::string_view body) noexcept;
[[nodiscard]] ParseResult<CollectionReport> parse_collection_report(std::string_view body) noexcept;
[[nodiscard]] ParseResult<AccountPreferences> parse_account_preferences(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const CollectionPage& v);
[[nodiscard]] std::string to_json(const CollectionReport& v);
[[nodiscard]] ParseResult<AccountSettings> parse_account_settings(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SecretVault> parse_secret_vault(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SecretVaultReset> parse_secret_vault_reset(std::string_view body) noexcept;
[[nodiscard]] ParseResult<VaultKeyRequest> parse_vault_key_request(std::string_view body) noexcept;
[[nodiscard]] ParseResult<VaultKeyRequestList> parse_vault_key_request_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<VaultKeyGrant> parse_vault_key_grant(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const AccountSettings& v);
[[nodiscard]] std::string to_json(const SecretVault& v);
[[nodiscard]] std::string to_json(const SecretVaultReset& v);
[[nodiscard]] std::string to_json(const VaultKeyRequest& v);
[[nodiscard]] std::string to_json(const VaultKeyRequestList& v);
[[nodiscard]] std::string to_json(const VaultKeyGrant& v);
[[nodiscard]] std::string to_json(const AccountPreferences& v);
[[nodiscard]] ParseResult<ArtChoicePage> parse_art_choice_page(std::string_view body) noexcept;
[[nodiscard]] ParseResult<ArtChoiceReport> parse_art_choice_report(std::string_view body) noexcept;
[[nodiscard]] std::string to_json(const ArtChoicePage& v);
[[nodiscard]] std::string to_json(const ArtChoiceReport& v);

// Odpowiedzi (klient): limit `kMaxResponseBody`.
[[nodiscard]] ParseResult<ServerInfo> parse_server_info(std::string_view body) noexcept;
[[nodiscard]] ParseResult<EnrollResponse> parse_enroll_response(std::string_view body) noexcept;
[[nodiscard]] ParseResult<TokenResponse> parse_token_response(std::string_view body) noexcept;
[[nodiscard]] ParseResult<DeviceList> parse_device_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<EnrollRequestList> parse_enroll_request_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<UpdateCheckResponse> parse_update_check_response(std::string_view body) noexcept;
[[nodiscard]] ParseResult<Problem> parse_problem(std::string_view body) noexcept;
// Limit `kMaxLibraryPageBody`.
[[nodiscard]] ParseResult<LibraryPage> parse_library_page(std::string_view body) noexcept;
[[nodiscard]] ParseResult<ReleasePage> parse_release_page(std::string_view body) noexcept;
[[nodiscard]] ParseResult<GameDetails> parse_game_details(std::string_view body) noexcept;
[[nodiscard]] ParseResult<SystemEmulatorList> parse_system_emulator_list(std::string_view body) noexcept;
[[nodiscard]] ParseResult<EmulatorChoiceRequest> parse_emulator_choice_request(
    std::string_view body) noexcept;
[[nodiscard]] ParseResult<RuntimeResolution> parse_runtime_resolution(std::string_view body) noexcept;
[[nodiscard]] ParseResult<RuntimeSet> parse_runtime_set(std::string_view body) noexcept;
// Bloki opisu zapisane przez serwer (`descriptions.blocks_json`); te same reguły co w `GameDetails`.
[[nodiscard]] ParseResult<std::vector<DescriptionBlock>> parse_description_blocks(
    std::string_view body) noexcept;

// ----------------------------------------------------------------------------------------------------
// serializacja
[[nodiscard]] std::string to_json(const ServerInfo& value);
[[nodiscard]] std::string to_json(const EnrollRequest& value);
[[nodiscard]] std::string to_json(const EnrollPollRequest& value);
[[nodiscard]] std::string to_json(const EnrollResponse& value);
[[nodiscard]] std::string to_json(const TokenRequest& value);
[[nodiscard]] std::string to_json(const TokenResponse& value);
[[nodiscard]] std::string to_json(const Device& value);
[[nodiscard]] std::string to_json(const DeviceList& value);
[[nodiscard]] std::string to_json(const EnrollRequestInfo& value);
[[nodiscard]] std::string to_json(const EnrollRequestList& value);
[[nodiscard]] std::string to_json(const EnrollDecision& value);
[[nodiscard]] std::string to_json(const UpdateCheckRequest& value);
[[nodiscard]] std::string to_json(const UpdateCheckResponse& value);
[[nodiscard]] std::string to_json(const PlaySessionsRequest& value);
[[nodiscard]] std::string to_json(const PlaySessionsResponse& value);
[[nodiscard]] std::string to_json(const Problem& value);
[[nodiscard]] std::string to_json(const LibraryItem& value);
[[nodiscard]] std::string to_json(const LibraryPage& value);
[[nodiscard]] std::string to_json(const ReleasePage& value);
[[nodiscard]] std::string to_json(const GameDetails& value);
[[nodiscard]] std::string to_json(const EmulatorChoiceRequest& value);
[[nodiscard]] std::string to_json(const SystemEmulatorList& value);
[[nodiscard]] std::string to_json(const RuntimeResolution& value);
[[nodiscard]] std::string to_json(const RuntimeSet& value);
[[nodiscard]] std::string to_json(const std::vector<DescriptionBlock>& blocks);

}  // namespace es::api
