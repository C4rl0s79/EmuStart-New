#include "es/cli/app/secret_vault.hpp"

#include "es/crypto/base64.hpp"
#include "es/crypto/hex.hpp"
#include "es/crypto/random.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace es::cli::app {

namespace {

using Bytes = std::vector<std::uint8_t>;

constexpr std::string_view kAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";  // Crockford base32
constexpr std::size_t kCodeChars = 32;
constexpr std::array kPortable = {api::ArtProvider::steamgriddb, api::ArtProvider::iidb,
                                  api::ArtProvider::igdb, api::ArtProvider::thegamesdb};
constexpr std::uint8_t kFormat = 1;

// Tymczasowe bajty jawne, zerowane na końcu zakresu.
struct Clear {
    Bytes bytes;
    Clear() = default;
    explicit Clear(Bytes b) : bytes(std::move(b)) {}
    Clear(const Clear&) = delete;
    Clear& operator=(const Clear&) = delete;
    ~Clear() { crypto::wipe(bytes); }
};

std::span<const std::uint8_t> as_bytes(std::string_view s) {
    return {reinterpret_cast<const std::uint8_t*>(s.data()), s.size()};  // NOLINT: tekst → bajty
}

// Liczby little-endian o stałej szerokości, teksty z długością: dwa różne zestawy pól nie dają tych samych
// bajtów.
void put(Bytes& out, std::uint64_t n, int width) {
    for (int i = 0; i < width; ++i) {
        out.push_back(static_cast<std::uint8_t>(n >> static_cast<unsigned>(8 * i)));
    }
}
void put(Bytes& out, std::string_view s) {
    put(out, s.size(), 4);
    const auto b = as_bytes(s);
    out.insert(out.end(), b.begin(), b.end());
}

Bytes context(std::string_view what, const VaultOwner& owner, const api::SecretVault& v) {
    Bytes out;
    put(out, what);
    put(out, kFormat, 4);
    put(out, owner.server_id);
    put(out, static_cast<std::uint64_t>(owner.user_id), 8);
    put(out, v.vault_id);
    return out;
}

Bytes payload_context(const VaultOwner& owner, const api::SecretVault& v) {
    Bytes out = context("EmuStart vault payload", owner, v);
    put(out, static_cast<std::uint64_t>(v.revision), 8);
    // Zawinięty klucz razem z treścią: starego kodu nie da się podłożyć do nowszej wersji.
    for (const std::string& s : {v.salt, v.wrapped_dek.nonce, v.wrapped_dek.ciphertext, v.wrapped_dek.tag}) {
        put(out, s);
    }
    return out;
}

Bytes key_context(const VaultOwner& owner, const api::SecretVault& v) {
    Bytes out = context("EmuStart vault key", owner, v);
    put(out, "argon2id");
    put(out, v.salt);
    put(out, static_cast<std::uint64_t>(v.memory_kib), 4);
    put(out, static_cast<std::uint64_t>(v.iterations), 4);
    put(out, static_cast<std::uint64_t>(v.parallelism), 4);
    return out;
}

std::string encoded(std::span<const std::uint8_t> bytes) {
    return crypto::base64url_encode(bytes);
}

api::VaultBox to_box(const crypto::Sealed& s) {
    return {encoded(s.nonce), encoded(s.data), encoded(s.tag)};
}

template <std::size_t N>
bool read_exact(const std::string& text, std::array<std::uint8_t, N>& out) {
    const auto raw = crypto::base64url_decode(text);
    if (!raw || raw->size() != N) {
        return false;
    }
    std::ranges::copy(as_bytes(*raw), out.begin());
    return true;
}

std::optional<crypto::Sealed> from_box(const api::VaultBox& box) {
    crypto::Sealed out;
    const auto data = crypto::base64url_decode(box.ciphertext);
    if (!data || !read_exact(box.nonce, out.nonce) || !read_exact(box.tag, out.tag)) {
        return std::nullopt;
    }
    const auto b = as_bytes(*data);
    out.data.assign(b.begin(), b.end());
    return out;
}

// Znaki mylone przy przepisywaniu czytane jak w Crockford base32: O to 0, a I i L to 1.
std::optional<storage::SecretValue> normalized(std::string_view code) {
    std::string out;
    out.reserve(kCodeChars + 1);  // bez realokacji zostawiającej kopię w pamięci
    bool ok = true;
    for (char c : code) {
        if (c == ' ' || c == '-' || c == '\t' || c == '\r' || c == '\n') {
            continue;
        }
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
        c = c == 'O' ? '0' : c == 'I' || c == 'L' ? '1' : c;
        if (!kAlphabet.contains(c) || out.size() == kCodeChars) {
            ok = false;
            break;
        }
        out.push_back(c);
    }
    ok = ok && out.size() == kCodeChars;
    storage::SecretValue value(std::move(out));
    return ok ? std::optional(std::move(value)) : std::nullopt;
}

VaultResult<crypto::SecretKey> code_key(const api::SecretVault& v, std::string_view code) {
    const auto text = normalized(code);
    if (!text) {
        return std::unexpected(VaultErrc::bad_code);
    }
    std::array<std::uint8_t, 16> salt{};
    if (!read_exact(v.salt, salt)) {
        return std::unexpected(VaultErrc::rejected);
    }
    auto key = crypto::argon2id(as_bytes(text->reveal()), salt,
                                {.memory_kib = static_cast<std::uint32_t>(v.memory_kib),
                                 .iterations = static_cast<std::uint32_t>(v.iterations),
                                 .parallelism = static_cast<std::uint32_t>(v.parallelism)});
    if (!key) {
        return std::unexpected(VaultErrc::internal);
    }
    return *key;
}

// Nowa sól i klucz paczki zamknięty kodem.
VaultResult<void> wrap(const VaultOwner& owner, api::SecretVault& v, const crypto::SecretKey& key,
                       std::string_view code) {
    std::array<std::uint8_t, 16> salt{};
    if (!crypto::random_fill(salt)) {
        return std::unexpected(VaultErrc::internal);
    }
    const crypto::Argon2Cost cost;
    v.salt = encoded(salt);
    v.memory_kib = static_cast<int>(cost.memory_kib);
    v.iterations = static_cast<int>(cost.iterations);
    v.parallelism = static_cast<int>(cost.parallelism);
    const auto kek = code_key(v, code);
    if (!kek) {
        return std::unexpected(kek.error());
    }
    const auto sealed = crypto::aead_seal(*kek, key_context(owner, v), key.bytes);
    if (!sealed) {
        return std::unexpected(VaultErrc::internal);
    }
    v.wrapped_dek = to_box(*sealed);
    return {};
}

VaultResult<void> fill(const VaultOwner& owner, api::SecretVault& v, const crypto::SecretKey& key,
                       const VaultRecords& records) {
    std::size_t size = 4;
    for (const auto& [name, value] : records) {
        if (!vault_allows(name)) {
            return std::unexpected(VaultErrc::rejected);
        }
        size += 8 + name.size() + value.reveal().size();
    }
    if (size > api::kMaxVaultData / 4 * 3) {
        return std::unexpected(VaultErrc::too_big);
    }
    Clear plain;
    plain.bytes.reserve(size);  // bez realokacji zostawiającej kopię w pamięci
    put(plain.bytes, records.size(), 4);
    for (const auto& [name, value] : records) {
        put(plain.bytes, name);
        put(plain.bytes, value.reveal());
    }
    const auto sealed = crypto::aead_seal(key, payload_context(owner, v), plain.bytes);
    if (!sealed) {
        return std::unexpected(VaultErrc::internal);
    }
    v.payload = to_box(*sealed);
    return {};
}

// Kolejne pola treści; `nullopt` = urwane dane.
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> in) : in_(in) {}

    std::optional<std::uint32_t> number() {
        if (in_.size() < 4) {
            return std::nullopt;
        }
        std::uint32_t n = 0;
        for (unsigned i = 0; i < 4; ++i) {
            n |= static_cast<std::uint32_t>(in_[i]) << (8U * i);
        }
        in_ = in_.subspan(4);
        return n;
    }
    std::optional<std::string> text() {
        const auto n = number();
        if (!n || in_.size() < *n) {
            return std::nullopt;
        }
        std::string out(reinterpret_cast<const char*>(in_.data()), *n);  // NOLINT: bajty → tekst
        in_ = in_.subspan(*n);
        return out;
    }
    [[nodiscard]] bool done() const { return in_.empty(); }

private:
    std::span<const std::uint8_t> in_;
};

}  // namespace

bool vault_allows(std::string_view name) noexcept {
    return std::ranges::any_of(kPortable, [&](api::ArtProvider p) {
        return name.starts_with("art.") && name.substr(4) == api::to_string(p);
    });
}

VaultResult<storage::SecretValue> make_recovery_code() {
    crypto::SecretKey random;
    if (!crypto::random_fill(random.bytes)) {
        return std::unexpected(VaultErrc::internal);
    }
    std::string out;
    out.reserve(40);
    for (std::size_t i = 0; i < kCodeChars; ++i) {
        if (i != 0 && i % 4 == 0) {
            out.push_back('-');
        }
        out.push_back(kAlphabet[random.bytes.at(i) & 0x1FU]);  // 256 dzieli się przez 32, więc bez odchylenia
    }
    return storage::SecretValue(std::move(out));
}

VaultResult<NewVault> create_vault(const VaultOwner& owner, std::string_view code,
                                   const VaultRecords& records) {
    NewVault out;
    std::array<std::uint8_t, 16> id{};
    if (!crypto::random_fill(id) || !crypto::random_fill(out.key.bytes)) {
        return std::unexpected(VaultErrc::internal);
    }
    out.vault.vault_id = crypto::to_hex(id);
    out.vault.revision = 1;
    if (auto r = wrap(owner, out.vault, out.key, code); !r) {
        return std::unexpected(r.error());
    }
    if (auto r = fill(owner, out.vault, out.key, records); !r) {
        return std::unexpected(r.error());
    }
    return out;
}

VaultResult<crypto::SecretKey> unlock_vault(const VaultOwner& owner, const api::SecretVault& vault,
                                            std::string_view code) {
    const auto sealed = from_box(vault.wrapped_dek);
    if (!sealed) {
        return std::unexpected(VaultErrc::rejected);
    }
    const auto kek = code_key(vault, code);
    if (!kek) {
        return std::unexpected(kek.error());
    }
    auto plain = crypto::aead_open(*kek, key_context(owner, vault), *sealed);
    if (!plain) {
        return std::unexpected(VaultErrc::bad_code);
    }
    const Clear clear(std::move(*plain));
    crypto::SecretKey key;
    if (clear.bytes.size() != key.bytes.size()) {
        return std::unexpected(VaultErrc::rejected);
    }
    std::ranges::copy(clear.bytes, key.bytes.begin());
    return key;
}

VaultResult<VaultRecords> open_vault(const VaultOwner& owner, const api::SecretVault& vault,
                                     const crypto::SecretKey& key) {
    const auto sealed = from_box(vault.payload);
    if (!sealed) {
        return std::unexpected(VaultErrc::rejected);
    }
    auto plain = crypto::aead_open(key, payload_context(owner, vault), *sealed);
    if (!plain) {
        return std::unexpected(VaultErrc::rejected);
    }
    const Clear clear(std::move(*plain));
    Reader in(clear.bytes);
    VaultRecords out;
    const auto count = in.number();
    for (std::uint32_t i = 0; count && i < *count; ++i) {
        auto name = in.text();
        auto value = in.text();
        if (!name || !value || !vault_allows(*name) ||
            !out.emplace(std::move(*name), storage::SecretValue(std::move(*value))).second) {
            return std::unexpected(VaultErrc::rejected);
        }
    }
    if (!count || !in.done()) {
        return std::unexpected(VaultErrc::rejected);
    }
    return out;
}

VaultResult<api::SecretVault> update_vault(const VaultOwner& owner, const api::SecretVault& vault,
                                           const crypto::SecretKey& key, const VaultRecords& records) {
    api::SecretVault next = vault;
    ++next.revision;
    if (auto r = fill(owner, next, key, records); !r) {
        return std::unexpected(r.error());
    }
    return next;
}

VaultResult<api::SecretVault> change_code(const VaultOwner& owner, const api::SecretVault& vault,
                                          const crypto::SecretKey& key, std::string_view code) {
    const auto records = open_vault(owner, vault, key);
    if (!records) {
        return std::unexpected(records.error());
    }
    api::SecretVault next = vault;
    if (auto r = wrap(owner, next, key, code); !r) {
        return std::unexpected(r.error());
    }
    return update_vault(owner, next, key, *records);
}

namespace {
Bytes transfer_context(const VaultOwner& owner) {
    Bytes out;
    put(out, "EmuStart vault transfer");
    put(out, kFormat, 4);
    put(out, owner.server_id);
    put(out, static_cast<std::uint64_t>(owner.user_id), 8);
    return out;
}
}  // namespace

VaultResult<api::VaultBox> seal_vault_transfer(const VaultOwner& owner, const crypto::SecretKey& pairing_key,
                                               const crypto::SecretKey& vault_key) {
    const auto sealed = crypto::aead_seal(pairing_key, transfer_context(owner), vault_key.bytes);
    if (!sealed) {
        return std::unexpected(VaultErrc::internal);
    }
    return to_box(*sealed);
}

VaultResult<crypto::SecretKey> open_vault_transfer(const VaultOwner& owner,
                                                   const crypto::SecretKey& pairing_key,
                                                   const api::VaultBox& box) {
    const auto sealed = from_box(box);
    if (!sealed) {
        return std::unexpected(VaultErrc::rejected);
    }
    auto plain = crypto::aead_open(pairing_key, transfer_context(owner), *sealed);
    if (!plain) {
        return std::unexpected(VaultErrc::rejected);
    }
    const Clear clear(std::move(*plain));
    crypto::SecretKey key;
    if (clear.bytes.size() != key.bytes.size()) {
        return std::unexpected(VaultErrc::rejected);
    }
    std::ranges::copy(clear.bytes, key.bytes.begin());
    return key;
}

namespace {
Bytes grant_context(const VaultOwner& owner, std::int64_t device_id) {
    Bytes out;
    put(out, "EmuStart vault grant");
    put(out, kFormat, 4);
    put(out, owner.server_id);
    put(out, static_cast<std::uint64_t>(owner.user_id), 8);
    put(out, static_cast<std::uint64_t>(device_id), 8);
    return out;
}
}  // namespace

VaultResult<api::VaultKeyGrant> seal_vault_grant(const VaultOwner& owner, std::int64_t device_id,
                                                 std::string_view recipient_pk_b64,
                                                 const crypto::SecretKey& vault_key) {
    std::array<std::uint8_t, crypto::kAeadKeySize> pk{};
    if (!read_exact(std::string(recipient_pk_b64), pk)) {
        return std::unexpected(VaultErrc::rejected);
    }
    const auto sealed = crypto::x25519_seal(pk, grant_context(owner, device_id), vault_key.bytes);
    if (!sealed) {
        return std::unexpected(VaultErrc::internal);
    }
    return api::VaultKeyGrant{encoded(sealed->ephemeral_public), to_box(sealed->box)};
}

VaultResult<crypto::SecretKey> open_vault_grant(const VaultOwner& owner, std::int64_t device_id,
                                                const crypto::X25519Keypair& recipient,
                                                const api::VaultKeyGrant& grant) {
    crypto::X25519Sealed sealed;
    if (!read_exact(grant.ephemeral_public, sealed.ephemeral_public)) {
        return std::unexpected(VaultErrc::rejected);
    }
    const auto box = from_box(grant.box);
    if (!box) {
        return std::unexpected(VaultErrc::rejected);
    }
    sealed.box = *box;
    auto plain = crypto::x25519_open(recipient, grant_context(owner, device_id), sealed);
    if (!plain) {
        return std::unexpected(VaultErrc::rejected);
    }
    const Clear clear(std::move(*plain));
    crypto::SecretKey key;
    if (clear.bytes.size() != key.bytes.size()) {
        return std::unexpected(VaultErrc::rejected);
    }
    std::ranges::copy(clear.bytes, key.bytes.begin());
    return key;
}

}  // namespace es::cli::app
