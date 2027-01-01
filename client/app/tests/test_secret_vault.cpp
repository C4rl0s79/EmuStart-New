// Wyłącznie zmyślone klucze.

#include "es/cli/app/secret_vault.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>

using namespace es;
using namespace es::cli::app;

namespace {

const VaultOwner kOwner{std::string(32, 'a'), 7};

VaultRecords records() {
    VaultRecords r;
    r.emplace("art.iidb", storage::SecretValue("klucz-probny-iidb"));
    r.emplace("art.igdb", storage::SecretValue("id:sekret-probny"));
    r.emplace("art.thegamesdb", storage::SecretValue(""));
    return r;
}

bool same(const VaultRecords& a, const VaultRecords& b) {
    return a.size() == b.size() && std::ranges::equal(a, b, [](const auto& x, const auto& y) {
               return x.first == y.first && x.second.reveal() == y.second.reveal();
           });
}

char other(char c) {
    return c == 'A' ? 'B' : 'A';
}

}  // namespace

TEST_CASE("8-64: paczka kluczy wraca na drugim komputerze po kodzie", "[fast][vault]") {
    const auto code = make_recovery_code().value();
    CHECK(code.reveal().size() == 39);
    CHECK(code.reveal() != make_recovery_code().value().reveal());
    const auto made = create_vault(kOwner, code.reveal(), records()).value();
    CHECK(made.vault.revision == 1);

    // Przez sieć idzie JSON; nie ma w nim nazw serwisów, kluczy ani kodu.
    const std::string sent = api::to_json(made.vault);
    CHECK_FALSE(sent.contains("iidb"));
    CHECK_FALSE(sent.contains("probny"));
    CHECK_FALSE(sent.contains(code.reveal()));
    const auto received = api::parse_secret_vault(sent).value();
    CHECK(received == made.vault);

    std::string typed;
    for (const char c : code.reveal()) {  // przepisany małymi literami, z odstępami i pomyloną cyfrą
        typed += c == '-' ? ' ' : c == '0' ? 'o' : c == '1' ? 'l' : static_cast<char>(c | 0x20);
    }
    const auto key = unlock_vault(kOwner, received, typed);
    REQUIRE(key);
    CHECK(same(open_vault(kOwner, received, *key).value(), records()));
    CHECK(unlock_vault(kOwner, received, make_recovery_code().value().reveal()).error() ==
          VaultErrc::bad_code);
    CHECK(unlock_vault(kOwner, received, "ZA-KROTKI").error() == VaultErrc::bad_code);
    CHECK(unlock_vault({kOwner.server_id, 8}, received, typed).error() == VaultErrc::bad_code);

    auto weaker = received;
    ++weaker.iterations;
    CHECK(unlock_vault(kOwner, weaker, typed).error() == VaultErrc::bad_code);
}

TEST_CASE("8-64: zmieniona albo cudza paczka jest odrzucana", "[fast][vault]") {
    const auto made = create_vault(kOwner, make_recovery_code().value().reveal(), records()).value();
    const auto refused = [&](const VaultOwner& owner, const api::SecretVault& v) {
        const auto r = open_vault(owner, v, made.key);
        return !r && r.error() == VaultErrc::rejected;
    };
    CHECK_FALSE(refused(kOwner, made.vault));
    CHECK(refused({kOwner.server_id, 8}, made.vault));
    CHECK(refused({std::string(32, 'b'), 7}, made.vault));
    auto bad = made.vault;
    bad.revision = 2;
    CHECK(refused(kOwner, bad));
    bad = made.vault;
    bad.vault_id = std::string(32, 'c');
    CHECK(refused(kOwner, bad));
    bad = made.vault;
    bad.payload.ciphertext.front() = other(bad.payload.ciphertext.front());
    CHECK(refused(kOwner, bad));
    bad = made.vault;
    bad.payload.tag.front() = other(bad.payload.tag.front());
    CHECK(refused(kOwner, bad));
    bad = made.vault;
    bad.payload.nonce.front() = other(bad.payload.nonce.front());
    CHECK(refused(kOwner, bad));
}

TEST_CASE("8-64: kolejna wersja paczki i nowy kod", "[fast][vault]") {
    const auto first = make_recovery_code().value();
    const auto made = create_vault(kOwner, first.reveal(), records()).value();
    auto changed = records();
    changed["art.steamgriddb"] = storage::SecretValue("nowy-probny");
    const auto second = update_vault(kOwner, made.vault, made.key, changed).value();
    CHECK(second.revision == 2);
    CHECK(second.payload.nonce != made.vault.payload.nonce);
    CHECK(second.wrapped_dek == made.vault.wrapped_dek);
    CHECK(same(open_vault(kOwner, second, made.key).value(), changed));

    const auto code = make_recovery_code().value();
    const auto third = change_code(kOwner, second, made.key, code.reveal()).value();
    CHECK(third.revision == 3);
    CHECK(third.salt != second.salt);
    CHECK(unlock_vault(kOwner, third, first.reveal()).error() == VaultErrc::bad_code);
    const auto key = unlock_vault(kOwner, third, code.reveal()).value();
    CHECK(same(open_vault(kOwner, third, key).value(), changed));
    auto old_code = third;  // serwer podkłada zawinięcie poprzedniego kodu
    old_code.salt = second.salt;
    old_code.wrapped_dek = second.wrapped_dek;
    CHECK(open_vault(kOwner, old_code, key).error() == VaultErrc::rejected);
}

TEST_CASE("8-64: do paczki wchodza tylko klucze serwisow", "[fast][vault]") {
    CHECK(vault_allows("art.steamgriddb"));
    CHECK(vault_allows("art.iidb"));
    CHECK(vault_allows("art.igdb"));
    CHECK(vault_allows("art.thegamesdb"));
    for (const char* name : {"pin", "device_token", "ra.token", "art.", "art.libretro", "ART.IIDB", ""}) {
        INFO(name);
        CHECK_FALSE(vault_allows(name));
    }
    VaultRecords r;
    r.emplace("pin", storage::SecretValue("1234"));
    const auto code = make_recovery_code().value();
    CHECK(create_vault(kOwner, code.reveal(), r).error() == VaultErrc::rejected);
    r.clear();
    r.emplace("art.iidb", storage::SecretValue(std::string(api::kMaxVaultData, 'x')));
    CHECK(create_vault(kOwner, code.reveal(), r).error() == VaultErrc::too_big);
}

TEST_CASE("A4-12: jednorazowe zawiniecie klucza sejfu przy parowaniu urzadzenia", "[fast][vault]") {
    es::crypto::SecretKey pairing_key{};
    es::crypto::SecretKey vault_key{};
    pairing_key.bytes.fill(0x11);
    vault_key.bytes.fill(0x22);

    const auto box = seal_vault_transfer(kOwner, pairing_key, vault_key);
    REQUIRE(box.has_value());
    const auto opened = open_vault_transfer(kOwner, pairing_key, *box);
    REQUIRE(opened.has_value());
    CHECK(opened->bytes == vault_key.bytes);

    auto wrong_pairing = pairing_key;
    wrong_pairing.bytes[0] ^= 0xff;
    CHECK(open_vault_transfer(kOwner, wrong_pairing, *box).error() == VaultErrc::rejected);
    CHECK(open_vault_transfer({kOwner.server_id, kOwner.user_id + 1}, pairing_key, *box).error() ==
          VaultErrc::rejected);
}
