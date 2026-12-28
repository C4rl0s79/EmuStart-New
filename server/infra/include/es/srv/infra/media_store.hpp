#pragma once

// Magazyn grafik (docs/db/server-schema.md: `media`, `media_variants`, `game_media`; ADR 0020; T-66).
// Przyjmuje wyłącznie wynik ponownego kodowania (`ReencodedImage`), nigdy bajtów źródłowych z internetu:
// klient dostaje tylko to, co serwer sam zakodował. Producentem `ReencodedImage` jest potok `es-imgdec`
// (3b-4c).
//
// Pliki wariantów leżą pod `<dir>/<aa>/<bb>/<sha256>.<ext>`: nazwa pochodzi wyłącznie z SHA-256 zapisanych
// bajtów, więc żadna wartość z wejścia nie trafia do ścieżki. Odczyt sprawdza SHA-256 pliku: plik zmieniony
// na dysku nie jest serwowany.

#include "es/api/dto.hpp"
#include "es/crypto/hash.hpp"
#include "es/imgdec/image_decoder.hpp"
#include "es/srv/domain/account.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace es::srv::infra {

// Wynik `es-imgdec` i błędy grafik: wspólne z klientem (libs/imgdec).
using imgdec::MediaErrc;
using imgdec::MediaError;
using imgdec::MediaResult;
using imgdec::ReencodedImage;
using imgdec::ReencodedVariant;

struct MediaFile {
    std::string mime;
    crypto::Sha256Digest sha256{};  // hash bajtów wariantu (ETag)
    std::filesystem::path path;
};

class MediaStore {
public:
    MediaStore(std::filesystem::path dir, Database& db) : dir_(std::move(dir)), db_(&db) {}

    // Zapis grafiki; ten sam `source_sha256` drugi raz zwraca istniejące `media.id` bez zmian.
    [[nodiscard]] MediaResult<domain::Id> add(const ReencodedImage& image);
    // Powiązanie z grą; `is_default` zdejmuje domyślność z innych grafik tego rodzaju tej gry.
    [[nodiscard]] MediaResult<void> link(domain::Id game_id, api::MediaKind kind, domain::Id media_id,
                                         api::MediaSource source, bool is_default);
    // Źródło domyślnej grafiki danego rodzaju; nullopt = gra nie ma domyślnej.
    [[nodiscard]] MediaResult<std::optional<api::MediaSource>> default_source(domain::Id game_id,
                                                                              api::MediaKind kind);
    // Grafiki gry (domyślne najpierw), najwyżej `kMaxGameMedia`.
    [[nodiscard]] MediaResult<std::vector<api::MediaRef>> game_media(domain::Id game_id);

    // Wariant do serwowania; `nullopt` = brak grafiki albo wariantu.
    [[nodiscard]] MediaResult<std::optional<MediaFile>> find(const crypto::Sha256Digest& source_sha256,
                                                             api::MediaVariant variant);
    // `GET /me/media-plan` (ADR 0020): wybrana (konto) albo domyślna grafika okładki, tła, logo i ikony
    // każdej gry, której urządzenie nie ma w tej wersji (`device_media`); po `game_id`, `kind`, najwyżej
    // `limit`.
    [[nodiscard]] MediaResult<api::MediaPlanPage> plan(domain::Id user_id, domain::Id device_id,
                                                       std::size_t limit);
    // `PUT /devices/me/media`: zapis, co urządzenie ma lokalnie.
    [[nodiscard]] MediaResult<void> report(domain::Id device_id, const api::DeviceMediaReport& report,
                                           std::int64_t now_ms);
    // `DELETE /devices/me/media` (5c-20): serwer zapomina, co urządzenie ma; następny plan obejmuje wszystko,
    // a klient zgłasza z powrotem to, co naprawdę ma na dysku.
    [[nodiscard]] MediaResult<void> forget(domain::Id device_id);

    // Bajty pliku po sprawdzeniu SHA-256; niezgodność → `io_error`.
    // Wybór grafik u dostawców (7-3): zmiany po `since` wspólne i własne konta, od najstarszej.
    [[nodiscard]] MediaResult<api::ArtChoicePage> art_choices(domain::Id user_id, std::int64_t since);
    // Ręczne trafiają do konta, automatyczne do wspólnych. Nieznana gra jest pomijana, ten sam wybór nic nie
    // zmienia.
    [[nodiscard]] MediaResult<void> save_art_choices(domain::Id user_id, const api::ArtChoiceReport& report);

    // Serie gier (7-7): te same zasady co wybór grafik.
    [[nodiscard]] MediaResult<api::GameSeriesPage> series(domain::Id user_id, std::int64_t since);
    // `server` = wynik samego serwera: także gry spoza biblioteki (Steam, 8-58).
    [[nodiscard]] MediaResult<void> save_series(domain::Id user_id, const api::GameSeriesReport& report,
                                                bool server = false);
    struct SeriesAnswer {
        api::GameSeriesPage page;  // rozpoznane gry z pytania
        bool added = false;        // doszły tytuły, o które nikt nie pytał
        bool open = false;         // część czeka na rozpoznanie
    };
    // Gry ze Steama: zapamiętuje tytuły do rozpoznania i oddaje to, co już wiadomo.
    [[nodiscard]] MediaResult<SeriesAnswer> lookup_series(const api::SeriesLookup& ask,
                                                          domain::UnixMs now_ms);
    // Kolekcje konta (7-7b). Nowe wpisy ponad limit (500 kolekcji, 100 000 wpisów) są pomijane.
    [[nodiscard]] MediaResult<api::CollectionPage> collections(domain::Id user_id, std::int64_t since);
    [[nodiscard]] MediaResult<void> save_collections(domain::Id user_id, const api::CollectionReport& report);
    [[nodiscard]] MediaResult<api::AccountSettings> settings(domain::Id user_id);
    // false = konto przekroczyłoby limit; nic nie zapisano.
    [[nodiscard]] MediaResult<bool> save_settings(domain::Id user_id, const api::AccountSettings& changes);

    // Zaszyfrowane klucze gracza (8-64). `false` = paczka na serwerze jest inna, niż zakłada zapis. Powtórka
    // przyjętego zapisu daje `true`.
    [[nodiscard]] MediaResult<std::optional<api::SecretVault>> secret_vault(domain::Id user_id);
    [[nodiscard]] MediaResult<bool> save_secret_vault(domain::Id user_id, const api::SecretVault& vault);
    // Po wyzerowaniu zostaje numer paczki, żeby spóźniony zapis nie przywrócił jej z powrotem.
    [[nodiscard]] MediaResult<bool> reset_secret_vault(domain::Id user_id, const std::string& vault_id,
                                                       const std::optional<api::SecretVault>& next);

    [[nodiscard]] MediaResult<std::string> read(const MediaFile& file) const;
    // Logo gry GOG do panelu (5c-27): logo gry z biblioteki (domyślne najpierw), inaczej pobrane przy
    // synchronizacji (`gog_media`); wariant w512, w256, potem pozostałe. nullopt = gra bez logo.
    [[nodiscard]] MediaResult<std::optional<MediaFile>> gog_logo(std::string_view product_id);

private:
    std::filesystem::path dir_;
    Database* db_;
};

}  // namespace es::srv::infra
