# Enumy przekraczające granicę serwer/klient

Stan: Etap 1, rewizja 2026-11-25 (z PODSUMOWANIE częściami 7–8). Jedno źródło: `libs/api/include/es/api/enums.hpp`. Każdy enum jest zdefiniowany listą X-macro; z niej powstają `enum class`, tablica nazw, `to_string`, `parse` i `static_assert(std::size(names) == count)`. Nazwy na granicy: `snake_case`. Po zamrożeniu kontraktu (koniec Etapu 3) wartości nie są usuwane ani przenumerowywane w `/api/v1`. Te same nazwy mają `docs/api/openapi.yaml` (`components/schemas`) i kolumny `CHECK` w `docs/db/*.md`.

```cpp
#define ES_PACKAGE_KIND(X) X(gog_game) X(gog_extras) X(gog_redist) X(rom) X(emulator) X(emu_core) X(bios_set) X(client_app)
```

| Enum | Wartości | Użycie |
|---|---|---|
| `PackageKind` | `gog_game`, `gog_extras`, `gog_redist`, `rom`, `emulator`, `emu_core`, `bios_set`, `client_app` | `packages.kind`, EsIndex; `client_app` = program klienta (ADR 0015) |
| `UnitKind` | `depot`, `dependency`, `extras`, `files` | EsManifest, EsIndex |
| `ChunkCompression` | `none`, `zlib` | EsManifest |
| `FileFlag` | `support`, `keep` | EsManifest |
| `ReleaseSourceType` | `gog_build`, `github_release`, `buildbot_stable`, `rom_index`, `admin_upload`, `client_release`, `buildbot_nightly`, `dolphin_cdn`, `eden_page` | `EsIndex.release.source.type` |
| `GameSource` | `gog`, `steam`, `emu` | `games.source` |
| `OsPlatform` | `windows`, `linux`, `mac` | EsIndex (serwer pobiera tylko `windows`) |
| `ReleaseChannel` | `stable`, `nightly` | id pakietu emulatora; `stable` = oficjalny kanał wydawcy, także „rolling” (ADR 0017) |
| `EmulatorFamily` | `retroarch`, `duckstation`, `pcsx2`, `ppsspp`, `dolphin`, `cemu`, `melonds`, `ares`, `snes9x`, `mgba`, `flycast`, `xemu`, `mame`, `rpcs3`, `vita3k`, `eden`, `citron`, `azahar`, `xenia`, `shadps4` | `emulators.family`, `LaunchProfile.family` |
| `VerificationMethod` | `github_digest`, `vendor_checksums`, `tofu_pinned` | `emulator_releases.verified_by` |
| `EmulatorReleaseState` | `pending_approval`, `approved`, `current`, `retired`, `rejected` | `emulator_releases.state` |
| `ReleaseHoldReason` | `manual_policy`, `savestate_incompatible`, `savestate_unknown`, `version_jump` | `emulator_releases.hold_reason` (ADR 0017) |
| `SavestateRuleKind` | `none`, `source_constant`, `core_info_version`, `manual` | reguła rodziny w `emulators.json` (ADR 0017) |
| `UpdatePolicy` (emulator) | `auto`, `manual` | `emulators.update_policy`; MAME zawsze `manual` |
| `VersionState` | `staging`, `current`, `retiring`, `retired` | `package_versions.state` |
| `InstallState` | `not_installed`, `queued`, `downloading`, `paused`, `verifying`, `finalizing`, `installed`, `update_available`, `updating`, `repair_needed`, `uninstalling`, `failed` | klient, `device_installs.state` |
| `JobKind` (klient) | `install`, `update`, `repair`, `verify`, `uninstall`, `finalize` | klient, `device_jobs.kind` |
| `JobState` | `queued`, `running`, `pausing`, `paused`, `cancelling`, `cancelled`, `failed`, `completed` | klient, `device_jobs.state` |
| `ServerJobKind` | `gog_library_refresh`, `gog_check`, `gog_ingest`, `gog_verify`, `rom_index`, `dat_load`, `emu_check`, `emu_ingest`, `launchbox_sync`, `media_fetch`, `description_resolve`, `client_release_check`, `gc` | `jobs.kind` |
| `ServerJobState` | `queued`, `running`, `paused`, `retry_wait`, `failed`, `completed`, `cancelled` | `jobs.state` |
| `MediaKind` | `cover`, `background`, `logo`, `icon`, `screenshot`, `hero` | `game_media.kind` |
| `MediaSource` | `manual`, `gog`, `steam`, `steamgriddb`, `igdb`, `launchbox` | `game_media.source` (ADR 0020) |
| `MediaVariant` | `orig`, `w256`, `w512`, `w1024`, `w1920`, `w3840` | `media_variants.variant`, `GET /media/{sha256}?v=` |
| `DescriptionSource` | `manual`, `gog`, `steam`, `launchbox`, `igdb`, `local_file` | `descriptions.source` |
| `DescriptionRefState` | `none`, `resolved`, `unresolved`, `cycle`, `fetch_failed` | `descriptions.ref_state` |
| `DescriptionBlockType` | `paragraph`, `heading`, `list_item` | `descriptions.blocks_json`, `GameDescription.blocks` (ADR 0012) |
| `RomVariantTag` (bitmaska w bazie) | `translation`, `hack`, `revision`, `alternate`, `beta`, `demo`, `prototype`, `unlicensed`, `pirate`, `program`, `bad_dump` | `rom_variants.tags`, `RomVariant.tags` (ADR 0021) |
| `VariantChoiceSource` | `account`, `request`, `default` | `RuntimeResolution.variant_source` (ADR 0021) |
| `RomIdentityMethod` | `dat_sha1`, `dat_crc32_size`, `arcade_set`, `disc_serial`, `file_sha256`, `name` | `rom_identity.method` |
| `ExtrasClass` | `manual`, `soundtrack`, `artwork`, `wallpaper`, `video`, `goodies`, `game_version`, `language_patch`, `patch`, `installer`, `other` | `gog_extras.class`; wykluczane: `game_version`, `language_patch`, `patch`, `installer` (ADR 0001) |
| `ExtrasDecision` | `include`, `pending`, `include_admin`, `exclude_admin` | `gog_extras.decision` |
| `UserRole` | `admin`, `user` | `users.role` |
| `DeviceState` | `pending`, `active`, `revoked` | `devices.state` |
| `EnrollState` | `pending`, `approved`, `denied`, `expired` | `/devices/enroll*`, `/devices/pending` |
| `NetworkZone` | `private`, `public` | strefa żądania (ADR 0007), `TokenResponse.zone`, `hello.zone`, `ServerInfo.zone` |
| `GogAccountState` | `disconnected`, `connected`, `auth_required` | `gog_account.state` |
| `GogGameState` | `ingested`, `ingesting`, `queued`, `update_available`, `failed`, `not_ingested`, `excluded` | stan gry na liście gier GOG w panelu (`GET /admin/gog/games`, wyliczany) |
| `LibraryRootKind` | `gog`, `roms` | `library_roots.kind` (ADR 0016) |
| `ChunkLocation` | `store`, `gog_chunk`, `root_file`, `sfc_slice` | `chunks.loc_kind`: magazyn serwera, plik chunka w magazynie GOG, zakres pliku w korzeniu, wycinek kontenera SFC (ADR 0016) |
| `RootFileState` | `ok`, `changed`, `missing` | `file_objects.state` (ADR 0016) |
| `DatKind` | `no_intro`, `redump`, `mame`, `fbneo`, `libretro_rdb` | `dat_sources.kind` |
| `BiosVerification` | `verified`, `unverified`, `mismatch` | `bios_files.verified` |
| `GameFlag` (bitmaska) | `has_dlc`, `has_extras`, `multi_disc`, `needs_bios`, `multi_variant`, `beta`, `demo`, `prototype`, `program`, `pirate`, `unlicensed`, `bad_dump`, `mature`, `casino`, `mahjong`, `quiz`, `non_arcade` | `games.flags`, `LibraryItem.flags`, `client.library.flags` (bit = pozycja w X-macro); od `beta` do `bad_dump`: oznaczenie mają wszystkie wersje gry; od `mature` do `non_arcade`: kategorie MAME |
| `RuntimeChoiceSource` | `game`, `system`, `default` | `RuntimeResolution.choice_source` |
| `ServerFeature` | `gog`, `steam`, `emulation`, `client_updates`, `public_access` | `GET /info` |
| `SecretName` | `igdb_client_id`, `igdb_client_secret`, `steam_web_api_key`, `steamgriddb_api_key`, `github_token`, `google_client_id`, `google_client_secret` | sekrety serwera, tylko panel lokalny (`admin-local.yaml`) |
| `ArtProvider` | `steamgriddb`, `iidb`, `igdb`, `libretro`, `arcadedb`, `thegamesdb` | `art_choice.provider`, `/me/art-choices` (ADR 0020) |
| `MediaFetchSource` | `server`, `steamgriddb`, `launchbox`, `igdb` | `/me/media-plan`, `/devices/me/media` (ADR 0020) |
| `SaveKind` | `saves`, `states` | `/me/saves` (6c, ADR 0022) |
| `ServerJobAction` | `pause`, `resume`, `cancel`, `retry`, `start` | panel lokalny `/admin/jobs/{id}/{action}`; `start` = zaplanowane zadanie rusza teraz |
| `GameChangedField` | `meta`, `description`, `media`, `packages`, `dlcs`, `runtime` | `game.changed.fields` |
| `ResyncReason` | `delta_too_large`, `queue_overflow`, `bulk_change` | `library.resync_hint.reason` |
| `UpdateCheckInterval` | `daily`, `weekly` | ustawienie klienta |
| `UpdateApplyPolicy` | `auto`, `ask` | ustawienie klienta |
| `EventType` | `hello`, `auth`, `ping`, `pong`, `library_delta`, `library_resync_hint`, `game_changed`, `media_changed`, `job_progress`, `gog_auth_required`, `device_revoked`, `device_enroll_requested` | `events.md`; na drodze kropka (`library.delta`), mapowanie w tablicy nazw |
| `ErrorCode` | `bad_request`, `validation_failed`, `unauthorized`, `forbidden`, `not_found`, `conflict`, `rate_limited`, `version_gone`, `chunk_not_in_version`, `unsupported_format`, `non_canonical`, `invalid_path`, `hash_mismatch`, `decompression_limit`, `limit_exceeded`, `gog_auth_required`, `upstream_unavailable`, `insufficient_space`, `internal` | problem+json |

Usunięte w rewizji 2026-11-25 (przed zamrożeniem, więc bez naruszenia reguły ADR 0013): enum praw konta (decyzja Q3, ADR 0018), wartości `rom_scan`, `rom_hash` i `goggui_import` w `ServerJobKind` (zastąpione `rom_index` i `gog_adopt`, ADR 0016), `server_scan` i `goggui_import` w `ReleaseSourceType`, `themes` w `ServerFeature` (motywy odłożone, ADR 0008).

## `ErrorCode` → HTTP (C-3)
Jedna tablica w `es_api`, używana przez serwer i klienta:

| code | HTTP |
|---|---|
| `bad_request` | 400 (także 415 i 416) |
| `validation_failed`, `unsupported_format`, `non_canonical`, `invalid_path`, `hash_mismatch` | 422 |
| `unauthorized` | 401 |
| `forbidden` | 403 |
| `not_found`, `chunk_not_in_version` | 404 |
| `conflict`, `gog_auth_required` | 409 |
| `version_gone` | 410 |
| `limit_exceeded`, `decompression_limit` | 413 |
| `rate_limited` | 429 (`Retry-After`) |
| `internal` | 500 |
| `upstream_unavailable` | 502 |
| `insufficient_space` | 507 |

## Stałe liczbowe (nie enum nazw, `es_api`)
`WsCloseCode`: `normal 1000`, `going_away 1001`, `protocol_error 1002`, `unsupported_data 1003`, `policy_violation 1008`, `message_too_big 1009`, `internal_error 1011`, `try_again_later 1013`, `auth_timeout 4000`, `unauthorized 4001`, `device_revoked 4004`, `heartbeat_timeout 4008`, `slow_consumer 4009`.
