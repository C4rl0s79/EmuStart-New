#pragma once
// Katalogi systemów, emulatorów i rdzeni (Etap 6b-1, ADR 0004/0017).

#include "es/api/enums.hpp"
#include "es/crypto/hash.hpp"
#include "es/db/sqlite.hpp"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace es::srv::emu {

struct SystemDef {
    std::string id;
    std::string name;
    std::string plat;
    std::string family;  // console | computer | arcade | other
    std::string kind;    // cart | disc | arcade | mixed
    std::string exts;    // lista rozszerzeń po przecinku
    std::string libretro_db;
    std::string launchbox_platform;
    std::vector<std::string> aliases;
};

struct SystemsCatalog {
    int rev = 0;
    std::vector<SystemDef> systems;
    std::unordered_map<std::string, std::size_t> by_key;  // id i aliasy (małe litery) -> indeks
    // `releases.json` (8-20): system → `launchbox_key` tytułu → numer gry; ten sam numer = wydania jednej
    // gry.
    std::unordered_map<std::string, std::unordered_map<std::string, int>> releases;

    [[nodiscard]] const SystemDef* find(std::string_view key) const noexcept;
    [[nodiscard]] std::string family_of(std::string_view key) const;
};

// Plik systemowy konsoli potrzebny rdzeniowi albo emulatorowi.
struct Firmware {
    std::string path;  // względem folderu pakietu, z `/`
    bool required = false;
    std::optional<crypto::Md5Digest> md5;  // brak = suma nieznana albo różna w wydaniach
    std::optional<std::uint64_t> size;     // tylko z katalogu: pozwala szukać pliku pod inną nazwą
};

struct EmulatorDef {
    std::string id;
    api::EmulatorFamily family = api::EmulatorFamily::retroarch;
    std::string display;
    api::ReleaseSourceType source_type = api::ReleaseSourceType::github_release;
    std::string source_ref;
    std::string asset_regex;
    api::UpdatePolicy update_policy = api::UpdatePolicy::manual;
    api::SavestateRuleKind savestate_kind = api::SavestateRuleKind::manual;
    std::string savestate_rule_json;
    std::string args;
    std::string portable;
    std::vector<std::string> keep;
    // Kody platform (`systems.json` `plat`), dla których ten emulator samodzielny ma pierwszeństwo przed
    // RetroArchem (EmustartNXT `STANDALONE_PREF`, 6b-8b); kolejność w katalogu = kolejność preferencji.
    std::vector<std::string> plats;
    // Pliki systemowe emulatora samodzielnego (8-34); pusto = niepotrzebne albo z innego źródła (`.info`,
    // PS2).
    std::vector<Firmware> firmware;
};

struct CoreDef {
    std::string name;
    std::string display;
    std::vector<std::string> systems;
    std::vector<std::string>
        folders;  // całe foldery plików systemowych; `.info` wymienia z nich pojedyncze pliki
    api::UpdatePolicy update_policy = api::UpdatePolicy::auto_;
};

struct EmulatorCatalog {
    int emulators_rev = 0;
    int cores_rev = 0;
    std::vector<EmulatorDef> emulators;
    std::vector<CoreDef> cores;
};

[[nodiscard]] std::expected<SystemsCatalog, std::string> load_systems_json(std::string_view text);
[[nodiscard]] std::expected<void, std::string> load_releases_json(std::string_view text,
                                                                  SystemsCatalog& systems);
// Razem z `releases.json` z tego samego folderu.
[[nodiscard]] std::expected<SystemsCatalog, std::string> load_systems_file(const std::filesystem::path& path);

[[nodiscard]] std::expected<EmulatorCatalog, std::string> load_emulators_json(std::string_view emulators_text,
                                                                              std::string_view cores_text,
                                                                              const SystemsCatalog& systems);
[[nodiscard]] std::expected<EmulatorCatalog, std::string> load_emulators_dir(
    const std::filesystem::path& data_dir, const SystemsCatalog& systems);

// Idempotentnie zasila tabele `systems`, `emulators`, `cores` i `system_defaults` (schema_0001).
[[nodiscard]] std::expected<void, std::string> seed_catalogs(db::Database& db, const SystemsCatalog& systems,
                                                             const EmulatorCatalog& emulators);

}  // namespace es::srv::emu
