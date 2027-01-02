#pragma once

// Jedyne źródło enumów przekraczających granicę serwer/klient (docs/spec/enums.md, ADR 0013).
//
// Każdy enum to lista X-macro `ES_<NAZWA>(X)`; z niej powstają `enum class`, tablica nazw na drodze
// (`EnumTraits<E>::names`), `to_string`, `parse` i `static_assert` rozmiaru tablicy. Reguły:
//   - nazwy w `snake_case`; kolejność wpisów = wartość liczbowa (0, 1, 2, ...), a dla `RomVariantTag` i
//   `GameFlag`
//     także numer bitu w masce (`mask_bit`);
//   - nazwa na drodze jest nazwą enumeratora bez ostatniego `_`: słowa kluczowe C++ zapisujemy jako
//   `private_`,
//     `public_`, `default_`, `auto_` (na drodze: "private", "public", "default", "auto");
//   - lista z drugim argumentem `X(id, "nazwa")` ustawia nazwę na drodze jawnie (tylko `EventType`:
//   "library.delta");
//   - po zamrożeniu kontraktu (koniec Etapu 3) wartości nie są usuwane ani przenumerowywane w `/api/v1`.
// Test `api.openapi_enums` (tests/check_openapi_enums.py) porównuje ten plik z docs/spec/enums.md i z
// docs/api/openapi.yaml. Skrypt czyta listy poniżej tekstowo, więc zachowaj format `#define ES_XXX(X) \` oraz
// `X(nazwa)` i wpisy w rejestrze `ES_API_ENUMS`.
//
// Kompilować z -std=c++23, nie gnu++23: tryb GNU definiuje makro `linux`, które psuje `OsPlatform::linux`.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#ifdef linux
#error "Makro `linux` jest zdefiniowane (-std=gnu++XX). Użyj -std=c++23 (CMAKE_CXX_EXTENSIONS OFF)."
#endif

// clang-format off

#define ES_PACKAGE_KIND(X) \
    X(gog_game) X(gog_extras) X(gog_redist) X(rom) X(emulator) X(emu_core) X(bios_set) X(client_app)
#define ES_UNIT_KIND(X) \
    X(depot) X(dependency) X(extras) X(files)
#define ES_CHUNK_COMPRESSION(X) \
    X(none) X(zlib)
#define ES_FILE_FLAG(X) \
    X(support) X(keep)
#define ES_RELEASE_SOURCE_TYPE(X) \
    X(gog_build) X(github_release) X(buildbot_stable) X(rom_index) X(admin_upload) X(client_release) \
    X(buildbot_nightly) X(dolphin_cdn) X(eden_page)
#define ES_GAME_SOURCE(X) \
    X(gog) X(steam) X(emu)
#define ES_OS_PLATFORM(X) \
    X(windows) X(linux) X(mac)
#define ES_RELEASE_CHANNEL(X) \
    X(stable) X(nightly)
#define ES_EMULATOR_FAMILY(X) \
    X(retroarch) X(duckstation) X(pcsx2) X(ppsspp) X(dolphin) X(cemu) X(melonds) X(ares) X(snes9x) X(mgba) \
    X(flycast) X(xemu) X(mame) X(rpcs3) X(vita3k) X(eden) X(citron) X(azahar) X(xenia) X(shadps4)
#define ES_VERIFICATION_METHOD(X) \
    X(github_digest) X(vendor_checksums) X(tofu_pinned)
#define ES_EMULATOR_RELEASE_STATE(X) \
    X(pending_approval) X(approved) X(current) X(retired) X(rejected)
#define ES_RELEASE_HOLD_REASON(X) \
    X(manual_policy) X(savestate_incompatible) X(savestate_unknown) X(version_jump)
#define ES_SAVESTATE_RULE_KIND(X) \
    X(none) X(source_constant) X(core_info_version) X(manual)
#define ES_UPDATE_POLICY(X) \
    X(auto_) X(manual)
#define ES_VERSION_STATE(X) \
    X(staging) X(current) X(retiring) X(retired)
#define ES_INSTALL_STATE(X) \
    X(not_installed) X(queued) X(downloading) X(paused) X(verifying) X(finalizing) X(installed) \
    X(update_available) X(updating) X(repair_needed) X(uninstalling) X(failed)
#define ES_JOB_KIND(X) \
    X(install) X(update) X(repair) X(verify) X(uninstall) X(finalize)
#define ES_JOB_STATE(X) \
    X(queued) X(running) X(pausing) X(paused) X(cancelling) X(cancelled) X(failed) X(completed)
#define ES_SERVER_JOB_KIND(X) \
    X(gog_library_refresh) X(gog_check) X(gog_ingest) X(gog_verify) X(rom_index) X(dat_load) \
    X(emu_check) X(emu_ingest) X(launchbox_sync) X(media_fetch) X(description_resolve) X(client_release_check) \
    X(gc)
#define ES_SERVER_JOB_STATE(X) \
    X(queued) X(running) X(paused) X(retry_wait) X(failed) X(completed) X(cancelled)
#define ES_MEDIA_KIND(X) \
    X(cover) X(background) X(logo) X(icon) X(screenshot) X(hero)
#define ES_MEDIA_SOURCE(X) \
    X(manual) X(gog) X(steam) X(steamgriddb) X(igdb) X(launchbox)
#define ES_MEDIA_VARIANT(X) \
    X(orig) X(w256) X(w512) X(w1024) X(w1920) X(w3840)
#define ES_DESCRIPTION_SOURCE(X) \
    X(manual) X(gog) X(steam) X(launchbox) X(igdb) X(local_file)
#define ES_DESCRIPTION_REF_STATE(X) \
    X(none) X(resolved) X(unresolved) X(cycle) X(fetch_failed)
#define ES_DESCRIPTION_BLOCK_TYPE(X) \
    X(paragraph) X(heading) X(list_item)
#define ES_ROM_VARIANT_TAG(X) \
    X(translation) X(hack) X(revision) X(alternate) X(beta) X(demo) X(prototype) X(unlicensed) X(pirate) \
    X(program) X(bad_dump)
#define ES_VARIANT_CHOICE_SOURCE(X) \
    X(account) X(request) X(default_)
#define ES_ROM_IDENTITY_METHOD(X) \
    X(dat_sha1) X(dat_crc32_size) X(arcade_set) X(disc_serial) X(file_sha256) X(name)
#define ES_EXTRAS_CLASS(X) \
    X(manual) X(soundtrack) X(artwork) X(wallpaper) X(video) X(goodies) X(game_version) X(language_patch) \
    X(patch) X(installer) X(other)
#define ES_EXTRAS_DECISION(X) \
    X(include) X(pending) X(include_admin) X(exclude_admin)
#define ES_USER_ROLE(X) \
    X(admin) X(user)
#define ES_DEVICE_STATE(X) \
    X(pending) X(active) X(revoked)
#define ES_ENROLL_STATE(X) \
    X(pending) X(approved) X(denied) X(expired)
#define ES_NETWORK_ZONE(X) \
    X(private_) X(public_)
#define ES_GOG_ACCOUNT_STATE(X) \
    X(disconnected) X(connected) X(auth_required)
#define ES_LIBRARY_ROOT_KIND(X) \
    X(gog) X(roms)
#define ES_CHUNK_LOCATION(X) \
    X(store) X(gog_chunk) X(root_file) X(sfc_slice)
#define ES_ROOT_FILE_STATE(X) \
    X(ok) X(changed) X(missing)
#define ES_GOG_GAME_STATE(X) \
    X(ingested) X(ingesting) X(queued) X(update_available) X(failed) X(not_ingested) X(excluded)
#define ES_DAT_KIND(X) \
    X(no_intro) X(redump) X(mame) X(fbneo) X(libretro_rdb)
#define ES_BIOS_VERIFICATION(X) \
    X(verified) X(unverified) X(mismatch)
#define ES_GAME_FLAG(X)                                                                           \
    X(has_dlc) X(has_extras) X(multi_disc) X(needs_bios) X(multi_variant) X(beta) X(demo)         \
    X(prototype) X(program) X(pirate) X(unlicensed) X(bad_dump) X(mature) X(casino) X(mahjong)    \
    X(quiz) X(non_arcade)
#define ES_RUNTIME_CHOICE_SOURCE(X) \
    X(game) X(system) X(default_)
#define ES_SERVER_FEATURE(X) \
    X(gog) X(steam) X(emulation) X(client_updates) X(public_access)
#define ES_SECRET_NAME(X)                                                                                \
    X(igdb_client_id) X(igdb_client_secret) X(steam_web_api_key) X(steamgriddb_api_key) X(github_token) \
        X(google_client_id) X(google_client_secret)
#define ES_ART_PROVIDER(X) \
    X(steamgriddb) X(iidb) X(igdb) X(libretro) X(arcadedb) X(thegamesdb)
#define ES_SAVE_KIND(X) \
    X(saves) X(states)
#define ES_MEDIA_FETCH_SOURCE(X) \
    X(server) X(steamgriddb) X(launchbox) X(igdb)
#define ES_SERVER_JOB_ACTION(X) \
    X(pause) X(resume) X(cancel) X(retry) X(start)
#define ES_GAME_CHANGED_FIELD(X) \
    X(meta) X(description) X(media) X(packages) X(dlcs) X(runtime)
#define ES_RESYNC_REASON(X) \
    X(delta_too_large) X(queue_overflow) X(bulk_change)
#define ES_UPDATE_CHECK_INTERVAL(X) \
    X(daily) X(weekly)
#define ES_UPDATE_APPLY_POLICY(X) \
    X(auto_) X(ask)
// EventType: nazwa na drodze ma kropkę (docs/api/events.md §3), więc każdy wpis podaje ją jawnie.
#define ES_EVENT_TYPE(X) \
    X(hello, "hello") X(auth, "auth") X(ping, "ping") X(pong, "pong") \
    X(library_delta, "library.delta") X(library_resync_hint, "library.resync_hint") \
    X(game_changed, "game.changed") X(media_changed, "media.changed") X(job_progress, "job.progress") \
    X(gog_auth_required, "gog.auth_required") X(device_revoked, "device.revoked") \
    X(device_enroll_requested, "device.enroll_requested")
#define ES_ERROR_CODE(X) \
    X(bad_request) X(validation_failed) X(unauthorized) X(forbidden) X(not_found) X(conflict) X(rate_limited) \
    X(version_gone) X(chunk_not_in_version) X(unsupported_format) X(non_canonical) X(invalid_path) \
    X(hash_mismatch) X(decompression_limit) X(limit_exceeded) X(gog_auth_required) X(upstream_unavailable) \
    X(insufficient_space) X(internal)

// Rejestr: E(Typ, LISTA) dla list `X(id)`, EW(Typ, LISTA) dla list `X(id, "nazwa")`.
#define ES_API_ENUMS(E, EW) \
    E(PackageKind, ES_PACKAGE_KIND) \
    E(UnitKind, ES_UNIT_KIND) \
    E(ChunkCompression, ES_CHUNK_COMPRESSION) \
    E(FileFlag, ES_FILE_FLAG) \
    E(ReleaseSourceType, ES_RELEASE_SOURCE_TYPE) \
    E(GameSource, ES_GAME_SOURCE) \
    E(OsPlatform, ES_OS_PLATFORM) \
    E(ReleaseChannel, ES_RELEASE_CHANNEL) \
    E(EmulatorFamily, ES_EMULATOR_FAMILY) \
    E(VerificationMethod, ES_VERIFICATION_METHOD) \
    E(EmulatorReleaseState, ES_EMULATOR_RELEASE_STATE) \
    E(ReleaseHoldReason, ES_RELEASE_HOLD_REASON) \
    E(SavestateRuleKind, ES_SAVESTATE_RULE_KIND) \
    E(UpdatePolicy, ES_UPDATE_POLICY) \
    E(VersionState, ES_VERSION_STATE) \
    E(InstallState, ES_INSTALL_STATE) \
    E(JobKind, ES_JOB_KIND) \
    E(JobState, ES_JOB_STATE) \
    E(ServerJobKind, ES_SERVER_JOB_KIND) \
    E(ServerJobState, ES_SERVER_JOB_STATE) \
    E(MediaKind, ES_MEDIA_KIND) \
    E(MediaSource, ES_MEDIA_SOURCE) \
    E(MediaVariant, ES_MEDIA_VARIANT) \
    E(DescriptionSource, ES_DESCRIPTION_SOURCE) \
    E(DescriptionRefState, ES_DESCRIPTION_REF_STATE) \
    E(DescriptionBlockType, ES_DESCRIPTION_BLOCK_TYPE) \
    E(RomVariantTag, ES_ROM_VARIANT_TAG) \
    E(VariantChoiceSource, ES_VARIANT_CHOICE_SOURCE) \
    E(RomIdentityMethod, ES_ROM_IDENTITY_METHOD) \
    E(ExtrasClass, ES_EXTRAS_CLASS) \
    E(ExtrasDecision, ES_EXTRAS_DECISION) \
    E(UserRole, ES_USER_ROLE) \
    E(DeviceState, ES_DEVICE_STATE) \
    E(EnrollState, ES_ENROLL_STATE) \
    E(NetworkZone, ES_NETWORK_ZONE) \
    E(GogAccountState, ES_GOG_ACCOUNT_STATE) \
    E(GogGameState, ES_GOG_GAME_STATE) \
    E(LibraryRootKind, ES_LIBRARY_ROOT_KIND) \
    E(ChunkLocation, ES_CHUNK_LOCATION) \
    E(RootFileState, ES_ROOT_FILE_STATE) \
    E(DatKind, ES_DAT_KIND) \
    E(BiosVerification, ES_BIOS_VERIFICATION) \
    E(GameFlag, ES_GAME_FLAG) \
    E(RuntimeChoiceSource, ES_RUNTIME_CHOICE_SOURCE) \
    E(ServerFeature, ES_SERVER_FEATURE) \
    E(SecretName, ES_SECRET_NAME) \
    E(ArtProvider, ES_ART_PROVIDER) \
    E(MediaFetchSource, ES_MEDIA_FETCH_SOURCE) \
    E(SaveKind, ES_SAVE_KIND) \
    E(ServerJobAction, ES_SERVER_JOB_ACTION) \
    E(GameChangedField, ES_GAME_CHANGED_FIELD) \
    E(ResyncReason, ES_RESYNC_REASON) \
    E(UpdateCheckInterval, ES_UPDATE_CHECK_INTERVAL) \
    E(UpdateApplyPolicy, ES_UPDATE_APPLY_POLICY) \
    EW(EventType, ES_EVENT_TYPE) \
    E(ErrorCode, ES_ERROR_CODE)

// clang-format on

namespace es::api {

template <class E>
struct EnumTraits;  // specjalizacje generuje ES_API_ENUMS poniżej

namespace detail {

// Nazwa na drodze: enumerator bez końcowego `_` (private_ -> "private").
constexpr std::string_view wire_name(std::string_view id) noexcept {
    return (!id.empty() && id.back() == '_') ? id.substr(0, id.size() - 1) : id;
}

// Nazwy niepuste i parami różne (sprawdzane w czasie kompilacji).
template <std::size_t N>
constexpr bool names_valid(const std::array<std::string_view, N>& names) noexcept {
    for (std::size_t i = 0; i < N; ++i) {
        if (names[i].empty()) {
            return false;
        }
        for (std::size_t j = i + 1; j < N; ++j) {
            if (names[i] == names[j]) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace detail

#define ES_DETAIL_ID(id) id,
#define ES_DETAIL_NAME(id) ::es::api::detail::wire_name(#id),
#define ES_DETAIL_COUNT(id) +1
#define ES_DETAIL_WID(id, wire) id,
#define ES_DETAIL_WNAME(id, wire) std::string_view(wire),
#define ES_DETAIL_WCOUNT(id, wire) +1

#define ES_DETAIL_DEFINE_ENUM(Type, LIST, ID, NAME, COUNT)                                  \
    enum class Type : std::uint8_t { LIST(ID) };                                            \
    template <>                                                                             \
    struct EnumTraits<Type> {                                                               \
        static constexpr std::size_t count = 0 LIST(COUNT);                                 \
        static constexpr std::array<std::string_view, count> names = {{LIST(NAME)}};        \
    };                                                                                      \
    static_assert(EnumTraits<Type>::names.size() == EnumTraits<Type>::count,                \
                  #Type ": rozmiar tablicy nazw różni się od liczby enumeratorów");         \
    static_assert(EnumTraits<Type>::count <= 255, #Type ": enum nie mieści się w uint8_t"); \
    static_assert(detail::names_valid(EnumTraits<Type>::names), #Type ": puste lub powtórzone nazwy");

#define ES_API_DEFINE_ENUM(Type, LIST) \
    ES_DETAIL_DEFINE_ENUM(Type, LIST, ES_DETAIL_ID, ES_DETAIL_NAME, ES_DETAIL_COUNT)
#define ES_API_DEFINE_ENUM_WIRE(Type, LIST) \
    ES_DETAIL_DEFINE_ENUM(Type, LIST, ES_DETAIL_WID, ES_DETAIL_WNAME, ES_DETAIL_WCOUNT)

ES_API_ENUMS(ES_API_DEFINE_ENUM, ES_API_DEFINE_ENUM_WIRE)

// Liczba enumeratorów.
template <class E>
inline constexpr std::size_t enum_count = EnumTraits<E>::count;

// Nazwa na drodze; pusty widok dla wartości spoza zakresu.
template <class E>
    requires requires { EnumTraits<E>::count; }
constexpr std::string_view to_string(E value) noexcept {
    const auto index = static_cast<std::size_t>(value);
    return index < EnumTraits<E>::count ? EnumTraits<E>::names[index] : std::string_view{};
}

// Odwrotność `to_string`. Nieznana nazwa (także pusta, inna wielkość liter, z białymi znakami) daje
// `nullopt`: nigdy wartość domyślna (THREAT-MODEL R2-04).
template <class E>
    requires requires { EnumTraits<E>::count; }
constexpr std::optional<E> parse(std::string_view name) noexcept {
    for (std::size_t i = 0; i < EnumTraits<E>::count; ++i) {
        if (EnumTraits<E>::names[i] == name) {
            return static_cast<E>(i);
        }
    }
    return std::nullopt;
}

// Bit enumeratora w maskach bitowych (`RomVariantTag` w `rom_variants.tags`, `GameFlag` w `games.flags`).
template <class E>
    requires requires { EnumTraits<E>::count; }
constexpr std::uint32_t mask_bit(E value) noexcept {
    static_assert(EnumTraits<E>::count <= 32, "enum nie mieści się w masce 32-bitowej");
    return std::uint32_t{1} << static_cast<unsigned>(value);
}

}  // namespace es::api
