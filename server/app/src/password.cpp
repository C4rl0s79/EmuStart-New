#include "es/srv/app/password.hpp"

#include "es/srv/app/db_lock.hpp"

#include <sodium.h>

#include <stdexcept>
#include <vector>

namespace es::srv::app {

namespace {

void ensure_sodium() {
    static const int ready = sodium_init();  // 0 = gotowe, 1 = już było; -1 = błąd
    if (ready < 0) {
        throw std::runtime_error("libsodium: sodium_init nie powiodło się");
    }
}

// Zwalnia slot semafora także przy wyjątku.
class SlotGuard {
public:
    explicit SlotGuard(std::counting_semaphore<>& s) : s_(&s) { s_->acquire(); }
    SlotGuard(const SlotGuard&) = delete;
    SlotGuard& operator=(const SlotGuard&) = delete;
    ~SlotGuard() { s_->release(); }

private:
    std::counting_semaphore<>* s_;
};

}  // namespace

Argon2Params Argon2Params::moderate() noexcept {
    return Argon2Params{crypto_pwhash_OPSLIMIT_MODERATE, crypto_pwhash_MEMLIMIT_MODERATE};
}

Argon2Params Argon2Params::minimum() noexcept {
    return Argon2Params{crypto_pwhash_OPSLIMIT_MIN, crypto_pwhash_MEMLIMIT_MIN};
}

Argon2Hasher::Argon2Hasher(Argon2Params params) : params_(params) {
    ensure_sodium();
}

std::string Argon2Hasher::hash(std::string_view password) {
    std::vector<char> out(crypto_pwhash_STRBYTES);
    if (crypto_pwhash_str(out.data(), password.data(), password.size(), params_.opslimit, params_.memlimit) !=
        0) {
        throw std::runtime_error("argon2id: brak pamięci na haszowanie");
    }
    return std::string(out.data());
}

bool Argon2Hasher::verify(std::string_view stored, std::string_view password) {
    const std::string s(stored);  // crypto_pwhash_str_verify wymaga napisu zakończonego NUL
    return crypto_pwhash_str_verify(s.c_str(), password.data(), password.size()) == 0;
}

LimitedHasher::LimitedHasher(PasswordHasher& inner, std::ptrdiff_t limit) : inner_(&inner), slots_(limit) {}

std::string LimitedHasher::hash(std::string_view password) {
    const SlotGuard guard(slots_);
    return inner_->hash(password);
}

bool LimitedHasher::verify(std::string_view stored, std::string_view password) {
    const SlotGuard guard(slots_);
    return inner_->verify(stored, password);
}

std::string UnlockedHasher::hash(std::string_view password) {
    return DbLock::unlocked([&] { return inner_->hash(password); });
}

bool UnlockedHasher::verify(std::string_view stored, std::string_view password) {
    return DbLock::unlocked([&] { return inner_->verify(stored, password); });
}

}  // namespace es::srv::app
