#pragma once

// Katalog klienta przenośnego i tożsamość urządzenia (ADR 0014, ADR 0006).
// - `<root>`: jedyne miejsce danych klienta; odrzucane katalogi systemowe, Program Files, ProgramData, korzeń
//   dysku systemowego i udziały sieciowe; wymagany NTFS albo exFAT (exFAT z ostrzeżeniem).
// - `<root>/data/device.bin`: token urządzenia i dane połączenia, szyfrowane DPAPI bieżącego użytkownika
// Windows,
//   entropia `server_id:device_id`, zapis atomowy. Plik z innego komputera albo konta nie da się odszyfrować:
//   to stan „obcy”, po którym klient pokazuje rejestrację (bez systemowego magazynu poświadczeń).

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::infra {

enum class RootErrc { not_absolute, system_location, network_share, unsupported_fs, io_error };

struct RootError {
    RootErrc code = RootErrc::io_error;
    std::string message;
};

struct ClientRoot {
    std::filesystem::path root;
    bool exfat = false;  // bez ACL i punktów ponownej analizy: klient ostrzega

    [[nodiscard]] std::filesystem::path data() const { return root / "data"; }
    std::filesystem::path account;  // folder wybranego gracza (6d-1); pusty = `data`
    [[nodiscard]] std::filesystem::path account_dir() const { return account.empty() ? data() : account; }
    [[nodiscard]] std::filesystem::path device_file() const { return account_dir() / "device.bin"; }

    // Sprawdza `root` i tworzy `<root>/data`.
    [[nodiscard]] static std::expected<ClientRoot, RootError> open(const std::filesystem::path& root);
    // Te same warunki dla istniejącego folderu gier z ustawień (6b-18), bez tworzenia `data`.
    [[nodiscard]] static std::expected<ClientRoot, RootError> check(const std::filesystem::path& root,
                                                                    bool create_data = false);
};

struct ServerEndpoint {
    std::string host;
    std::uint16_t port = 0;
    bool ca = false;  // adres za tunelem: zwykły certyfikat zamiast pinu (`net::Endpoint::ca`)
    friend bool operator==(const ServerEndpoint&, const ServerEndpoint&) = default;
};

struct DeviceIdentity {
    std::string server_id;  // 32 hex
    std::int64_t device_id = 0;
    std::string device_token;  // esd_…; tylko w pamięci i w zaszyfrowanym pliku
    std::string spki_sha256;   // pin serwera
    std::string host;          // nagłówek Host
    std::vector<ServerEndpoint> endpoints;

    friend bool operator==(const DeviceIdentity&, const DeviceIdentity&) = default;
};

enum class DeviceFileErrc {
    missing,  // brak pliku: urządzenie niezarejestrowane
    foreign,  // nie da się odszyfrować (inny komputer albo konto Windows) albo plik zmieniony
    invalid,  // uszkodzony format
    io_error,
};

struct DeviceFileError {
    DeviceFileErrc code = DeviceFileErrc::io_error;
    std::string message;
};

[[nodiscard]] std::expected<void, DeviceFileError> save_device(const std::filesystem::path& file,
                                                               const DeviceIdentity& id);
[[nodiscard]] std::expected<DeviceIdentity, DeviceFileError> load_device(const std::filesystem::path& file);

}  // namespace es::cli::infra
