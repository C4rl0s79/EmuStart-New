#pragma once

// Klucze serwisów gracza w jednej zaszyfrowanej paczce (8-64). Paczkę przechowuje serwer, a odczytuje ją
// tylko klient: kluczem zapisanym na tym komputerze albo kodem odzyskiwania podanym na nowym. Tu nie ma sieci
// ani plików.

#include "es/api/dto.hpp"
#include "es/crypto/aead.hpp"
#include "es/storage/secret_store.hpp"

#include <cstdint>
#include <expected>
#include <map>
#include <string>
#include <string_view>

namespace es::cli::app {

enum class VaultErrc {
    bad_code,  // kod odzyskiwania ma zły zapis albo nie pasuje do paczki
    rejected,  // zmieniona paczka, cudza paczka albo zły klucz
    too_big,
    internal,
};
template <class T>
using VaultResult = std::expected<T, VaultErrc>;

// Do kogo należy paczka: brane z zalogowanej sesji, nigdy z samej paczki.
struct VaultOwner {
    std::string server_id;  // 32 znaki hex
    std::int64_t user_id = 0;
    friend bool operator==(const VaultOwner&, const VaultOwner&) = default;
};

// Nazwa sekretu z sejfu klienta (`art.<serwis>`) → wartość. Pusta wartość = klucz usunięty przez gracza;
// zostaje w paczce, żeby drugi komputer nie przywrócił go z powrotem.
using VaultRecords = std::map<std::string, storage::SecretValue, std::less<>>;

// Czy sekret o tej nazwie wolno przenosić. Lista jest zamknięta: tokeny, hasła i PIN zostają na komputerze.
[[nodiscard]] bool vault_allows(std::string_view name) noexcept;
// IGDB pyta już tylko serwer (8-84). Nazwa zostaje na liście, bo paczki sprzed zmiany muszą się otworzyć, ale
// klucz jest z nich usuwany przy pierwszym uzgodnieniu.
inline constexpr std::string_view kDroppedKey = "art.igdb";

// Kod odzyskiwania: 160 losowych bitów, 8 grup po 4 znaki. Wielkość liter, spacje i kreski nie mają
// znaczenia.
[[nodiscard]] VaultResult<storage::SecretValue> make_recovery_code();

struct NewVault {
    api::SecretVault vault;
    crypto::SecretKey key;
};
// Nowa paczka z losowym numerem i kluczem. Liczy się około sekundy, więc poza wątkiem okna.
[[nodiscard]] VaultResult<NewVault> create_vault(const VaultOwner& owner, std::string_view code,
                                                 const VaultRecords& records);
// Klucz paczki z kodu odzyskiwania. Też trwa około sekundy.
[[nodiscard]] VaultResult<crypto::SecretKey> unlock_vault(const VaultOwner& owner,
                                                          const api::SecretVault& vault,
                                                          std::string_view code);
[[nodiscard]] VaultResult<VaultRecords> open_vault(const VaultOwner& owner, const api::SecretVault& vault,
                                                   const crypto::SecretKey& key);
// Następna wersja paczki z nową treścią.
[[nodiscard]] VaultResult<api::SecretVault> update_vault(const VaultOwner& owner,
                                                         const api::SecretVault& vault,
                                                         const crypto::SecretKey& key,
                                                         const VaultRecords& records);
// Następna wersja paczki z nowym kodem odzyskiwania i tą samą treścią.
[[nodiscard]] VaultResult<api::SecretVault> change_code(const VaultOwner& owner,
                                                        const api::SecretVault& vault,
                                                        const crypto::SecretKey& key, std::string_view code);

// Jednorazowe przekazanie klucza sejfu przy parowaniu kolejnego urządzenia przez QR/link.
[[nodiscard]] VaultResult<api::VaultBox> seal_vault_transfer(const VaultOwner& owner,
                                                             const crypto::SecretKey& pairing_key,
                                                             const crypto::SecretKey& vault_key);
[[nodiscard]] VaultResult<crypto::SecretKey> open_vault_transfer(const VaultOwner& owner,
                                                                 const crypto::SecretKey& pairing_key,
                                                                 const api::VaultBox& box);

// Automatyczne przekazanie klucza sejfu między już zalogowanymi urządzeniami tego samego konta (X25519).
[[nodiscard]] VaultResult<api::VaultKeyGrant> seal_vault_grant(const VaultOwner& owner,
                                                               std::int64_t device_id,
                                                               std::string_view recipient_pk_b64,
                                                               const crypto::SecretKey& vault_key);
[[nodiscard]] VaultResult<crypto::SecretKey> open_vault_grant(const VaultOwner& owner, std::int64_t device_id,
                                                              const crypto::X25519Keypair& recipient,
                                                              const api::VaultKeyGrant& grant);

}  // namespace es::cli::app
