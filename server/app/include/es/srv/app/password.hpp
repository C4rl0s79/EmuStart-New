#pragma once

// Hasła kont (ADR 0006, THREAT-MODEL T-04, R3-08): argon2id z libsodium w formacie `crypto_pwhash_str`
// (parametry zapisane w samym hashu). Produkcyjnie OPSLIMIT/MEMLIMIT_MODERATE (ok. 256 MiB na haszowanie),
// więc równoczesnych haszowań jest najwyżej kilka: `LimitedHasher` trzyma semafor i kolejkuje resztę.

#include <cstddef>
#include <memory>
#include <semaphore>
#include <string>
#include <string_view>

namespace es::srv::app {

class PasswordHasher {
public:
    PasswordHasher() = default;
    PasswordHasher(const PasswordHasher&) = delete;
    PasswordHasher& operator=(const PasswordHasher&) = delete;
    virtual ~PasswordHasher() = default;

    [[nodiscard]] virtual std::string hash(std::string_view password) = 0;
    [[nodiscard]] virtual bool verify(std::string_view stored, std::string_view password) = 0;
};

struct Argon2Params {
    unsigned long long opslimit = 0;
    std::size_t memlimit = 0;
    [[nodiscard]] static Argon2Params moderate() noexcept;  // produkcja
    [[nodiscard]] static Argon2Params minimum() noexcept;   // testy
};

class Argon2Hasher final : public PasswordHasher {
public:
    explicit Argon2Hasher(Argon2Params params);
    [[nodiscard]] std::string hash(std::string_view password) override;
    [[nodiscard]] bool verify(std::string_view stored, std::string_view password) override;

private:
    Argon2Params params_;
};

// Najwyżej `limit` równoczesnych haszowań lub weryfikacji; kolejne czekają (R3-08: brak wyczerpania pamięci).
class LimitedHasher final : public PasswordHasher {
public:
    LimitedHasher(PasswordHasher& inner, std::ptrdiff_t limit);
    [[nodiscard]] std::string hash(std::string_view password) override;
    [[nodiscard]] bool verify(std::string_view stored, std::string_view password) override;

private:
    PasswordHasher* inner_;
    std::counting_semaphore<> slots_;
};

// Haszowanie bez blokady bazy (audyt 2026-12-01 pkt 2): `hash` i `verify` (Argon2, około 0,7 s) działają
// w `DbLock::unlocked`, więc inne żądania nie czekają, a `LimitedHasher` pod spodem naprawdę ogranicza
// równoległość.
// Niezmiennik (przegląd R3-21): nie wołać wewnątrz otwartej transakcji SQLite. Na czas haszowania inny wątek
// dostaje to samo połączenie, a jego polecenia trafiłyby do cudzej transakcji. Dziś każde wywołanie
// (`enroll`, `create_user`, `set_password`) haszuje przed `begin()`.
class UnlockedHasher final : public PasswordHasher {
public:
    explicit UnlockedHasher(PasswordHasher& inner) noexcept : inner_(&inner) {}
    [[nodiscard]] std::string hash(std::string_view password) override;
    [[nodiscard]] bool verify(std::string_view stored, std::string_view password) override;

private:
    PasswordHasher* inner_;
};

}  // namespace es::srv::app
