// Hasła: argon2id (libsodium) i R3-08 (najwyżej N równoczesnych haszowań).
#include "es/srv/app/password.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using namespace es::srv::app;

// Hasła testowe, nie dane logowania.
const std::string kHasloTestowe = "bardzo-dlugie-haslo";  // skipcq: SCT-A000
const std::string kInneHaslo = "bardzo-dlugie-hasl0";     // skipcq: SCT-A000

TEST_CASE("Haslo: argon2id zapisuje parametry w hashu i weryfikuje tylko wlasciwe haslo",
          "[fast][password]") {
    Argon2Hasher hasher(Argon2Params::minimum());
    const std::string h = hasher.hash(kHasloTestowe);
    CHECK(h.starts_with("$argon2id$"));
    CHECK(hasher.verify(h, kHasloTestowe));
    CHECK_FALSE(hasher.verify(h, kInneHaslo));
    CHECK_FALSE(hasher.verify("nie-hash", kHasloTestowe));
    CHECK(hasher.hash(kHasloTestowe) != h);  // losowa sól
    CHECK(Argon2Params::moderate().memlimit >= std::size_t{256} * 1024U * 1024U);
}

namespace {

// Atrapa liczy, ile haszowań trwa naraz.
class SlowHasher final : public PasswordHasher {
public:
    std::atomic<int> now{0};
    std::atomic<int> peak{0};
    std::string hash(std::string_view p) override {
        enter();
        return "h:" + std::string(p);
    }
    bool verify(std::string_view stored, std::string_view p) override {
        enter();
        return stored == "h:" + std::string(p);
    }

private:
    void enter() {
        const int n = ++now;
        int p = peak.load();
        while (n > p && !peak.compare_exchange_weak(p, n)) {
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        --now;
    }
};

}  // namespace

TEST_CASE("Haslo R3-08: wiecej niz 2 rownoczesne haszowania czekaja w kolejce", "[fast][password]") {
    SlowHasher slow;
    LimitedHasher limited(slow, 2);
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i) {
        threads.emplace_back([&limited, i] { (void)limited.verify("h:x", i % 2 == 0 ? "x" : "y"); });
    }
    for (std::thread& t : threads) {
        t.join();
    }
    CHECK(slow.peak.load() == 2);
}
