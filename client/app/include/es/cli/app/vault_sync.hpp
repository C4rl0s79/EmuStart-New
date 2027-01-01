#pragma once

// Te same klucze serwisów na komputerach gracza (8-65): paczka z serwera (`secret_vault.hpp`) i sejf tego
// komputera. Ostatnia uzgodniona paczka leży w sejfie, więc zmiany bez połączenia i zmiany z innego komputera
// widać jako różnice od niej. Funkcje z `Session` czekają na sieć; sejf zmienia tylko wątek, który go ma.

#include "es/cli/app/enrollment.hpp"
#include "es/cli/app/secret_vault.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace es::cli::app {

enum class VaultStatus {
    off,           // na serwerze nie ma paczki, ten komputer jej nie używał
    locked,        // na serwerze jest paczka, której ten komputer nie umie otworzyć: potrzebny kod
    on,            // uzgodnione
    missing,       // paczka zniknęła z serwera; klucze na tym komputerze zostają
    conflict,      // ten sam klucz zmieniony w dwóch miejscach: wybiera gracz
    suspicious,    // serwer oddał starszą albo podmienioną paczkę: nic nie zostało zmienione
    bad_code,      // kod nie pasuje do paczki
    bad_password,  // hasło konta odrzucone
    too_big,
};

struct VaultState {
    VaultOwner owner;
    std::optional<crypto::SecretKey> key;
    std::optional<api::SecretVault> base;  // ostatnia uzgodniona; brak po podaniu kodu, a przed uzgodnieniem
    bool fresh = false;                    // nowa paczka, której serwer jeszcze nie potwierdził
    std::string replaces;                  // przy `fresh`: paczka zastąpiona, gdy serwer przyjmie nową
    std::vector<std::string> retired;      // numery paczek zastąpionych: ich powrót to cofnięty serwer
    VaultRecords local;                    // klucze serwisów z tego komputera
};

struct VaultSync {
    VaultStatus status = VaultStatus::off;
    std::optional<crypto::SecretKey> key;
    std::optional<api::SecretVault> base;
    VaultRecords records;                // przy `on`: wspólna treść
    std::vector<std::string> conflicts;  // przy `conflict`: nazwy do wyboru
};

// Wybór gracza przy konflikcie: nazwa → czy zostaje klucz z tego komputera.
using VaultChoices = std::map<std::string, bool, std::less<>>;

// Połączenie trzech wersji. `base` puste = brak wspólnej wersji: różnice bez zgadywania trafiają do
// `conflicts`.
struct VaultMerge {
    VaultRecords records;
    std::vector<std::string> conflicts;
};
[[nodiscard]] VaultMerge merge_vault(const VaultRecords* base, const VaultRecords& local,
                                     const VaultRecords& remote, const VaultChoices& choices = {});

// Klucze serwisów i logowanie RetroAchievements należą do konta na danym serwerze (8-65). Po połączeniu z
// innym kontem albo serwerem są odkładane i wracają razem z nim; nazwa konta nie ma znaczenia. `nullopt` =
// błąd zapisu, inaczej czy coś się zmieniło.
[[nodiscard]] std::optional<bool> claim_keys(storage::SecretStore& keys, const VaultOwner& owner);

// Do kogo należą teraz; `nullopt` = jeszcze nieprzypisane.
[[nodiscard]] std::optional<VaultOwner> keys_owner(const storage::SecretStore& keys);

// Usuwa z tego komputera klucz serwisu, którego klient już nie pyta (`kDroppedKey`).
bool drop_unused_keys(storage::SecretStore& keys);

// Stan z sejfu tego komputera. Paczka innego konta albo serwera jest pomijana.
[[nodiscard]] VaultState load_vault(const storage::SecretStore& keys, const VaultOwner& owner);
// Nowa paczka z kluczami tego komputera, jeszcze niewysłana. Zapis przed wysłaniem: po przerwanym połączeniu
// ten komputer nadal ją otworzy.
[[nodiscard]] VaultResult<VaultState> start_vault(VaultState state, std::string_view code);
[[nodiscard]] bool save_vault(storage::SecretStore& keys, const VaultState& state);
[[nodiscard]] bool has_vault(const storage::SecretStore& keys);
[[nodiscard]] bool forget_vault(storage::SecretStore& keys);  // klucze serwisów zostają

[[nodiscard]] ClientResult<VaultSync> sync_vault(Session& session, const VaultState& state,
                                                 const VaultChoices& choices = {});
struct PendingVaultTransfer {
    crypto::SecretKey pairing_key;
    api::VaultBox box;
};

[[nodiscard]] bool save_pending_transfer(storage::SecretStore& keys, const VaultOwner& owner,
                                         const PendingVaultTransfer& transfer);
[[nodiscard]] std::optional<PendingVaultTransfer> load_pending_transfer(const storage::SecretStore& keys,
                                                                        const VaultOwner& owner);
[[nodiscard]] bool clear_pending_transfer(storage::SecretStore& keys);

// Nowy komputer: otwarcie paczki kodem i uzgodnienie.
[[nodiscard]] ClientResult<VaultSync> join_vault(Session& session, VaultState state, std::string_view code);
// Nowy komputer sparowany przez QR/link z innego urządzenia: odszyfrowuje klucz i podwójnie go weryfikuje.
[[nodiscard]] ClientResult<VaultSync> join_vault_with_transfer(Session& session, VaultState state,
                                                               const crypto::SecretKey& pairing_key,
                                                               const api::VaultBox& transfer);

// Synchronizacja z automatycznym przekazaniem klucza sejfu między zalogowanymi urządzeniami tego samego
// konta.
[[nodiscard]] ClientResult<VaultSync> relay_vault_keys(Session& session, VaultState state,
                                                       std::optional<crypto::X25519Keypair>& pending_kp,
                                                       const VaultChoices& choices = {});
// Nowy kod zamiast poprzedniego; inne komputery działają dalej bez wpisywania go.
[[nodiscard]] ClientResult<VaultSync> renew_vault_code(Session& session, const VaultState& state,
                                                       std::string_view code);
// Usunięcie paczki z serwera. `off` = usunięta albo jej nie było.
[[nodiscard]] ClientResult<VaultStatus> delete_vault(Session& session, const std::string& password);

// Zapis wyniku do sejfu. Klucz zmieniony przez gracza już po odczycie `before` zostaje i pójdzie następnym
// razem. `nullopt` = błąd zapisu, inaczej czy zmienił się któryś klucz serwisu.
[[nodiscard]] std::optional<bool> apply_vault(storage::SecretStore& keys, const VaultState& before,
                                              const VaultSync& result);

}  // namespace es::cli::app
