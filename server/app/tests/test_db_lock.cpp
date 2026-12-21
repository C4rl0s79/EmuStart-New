// Blokada bazy z zakresem i zwalnianie jej na wolną pracę (audyt 2026-12-01 pkt 2).
#include "es/srv/app/db_lock.hpp"
#include "es/srv/app/password.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace es::srv::app;

namespace {

// Czy inny wątek może teraz wziąć muteks (i od razu go oddaje).
bool free_elsewhere(std::mutex& mu) {
    return std::async(std::launch::async,
                      [&mu] {
                          if (!mu.try_lock()) {
                              return false;
                          }
                          mu.unlock();
                          return true;
                      })
        .get();
}

class ProbeHasher final : public PasswordHasher {
public:
    explicit ProbeHasher(std::mutex& mu) : mu_(&mu) {}
    bool free_during_verify = false;
    std::string hash(std::string_view p) override { return std::string(p); }
    bool verify(std::string_view stored, std::string_view p) override {
        free_during_verify = free_elsewhere(*mu_);
        return stored == p;
    }

private:
    std::mutex* mu_;
};

}  // namespace

TEST_CASE("DbLock: unlocked zwalnia muteks na czas pracy i odzyskuje go, takze po wyjatku",
          "[fast][dblock]") {
    std::mutex mu;
    {
        const DbLock lock(mu);
        CHECK_FALSE(free_elsewhere(mu));
        CHECK(DbLock::unlocked([&] { return free_elsewhere(mu); }));
        CHECK_FALSE(free_elsewhere(mu));
        CHECK_THROWS_AS(DbLock::unlocked([]() -> int { throw std::runtime_error("x"); }), std::runtime_error);
        CHECK_FALSE(free_elsewhere(mu));  // odzyskany po wyjątku
    }
    CHECK(free_elsewhere(mu));
    // Bez aktywnego DbLock w wątku: zwykłe wykonanie.
    CHECK(DbLock::unlocked([] { return 7; }) == 7);
}

TEST_CASE("UnlockedHasher: weryfikacja hasla bez blokady bazy", "[fast][dblock]") {
    std::mutex mu;
    ProbeHasher probe(mu);
    UnlockedHasher hasher(probe);
    {
        const DbLock lock(mu);
        CHECK(hasher.verify("x", "x"));
        CHECK(probe.free_during_verify);
        CHECK_FALSE(free_elsewhere(mu));
    }
}

TEST_CASE("DbLock: watek zadania ma priorytet tla tylko bez blokady bazy", "[fast][dblock]") {
    std::mutex mu;
    {
        const DbLock lock(mu);
        DbLock::unlocked([] { CHECK_FALSE(DbLock::in_background()); });  // zwykły wątek: bez zmian
        const DbLock::BackgroundJob job;
        CHECK_FALSE(DbLock::in_background());  // pod blokadą normalny priorytet
        DbLock::unlocked([&mu] {
            CHECK(DbLock::in_background());
            CHECK(free_elsewhere(mu));
        });
        CHECK_FALSE(DbLock::in_background());
        CHECK_THROWS_AS(DbLock::unlocked([]() -> int { throw std::runtime_error("x"); }), std::runtime_error);
        CHECK_FALSE(DbLock::in_background());  // także po wyjątku
    }
    CHECK_FALSE(DbLock::in_background());
}

TEST_CASE("DbLock: relocked w unlocked bierze blokade bez priorytetu tla i oddaje ja", "[fast][dblock]") {
    std::mutex mu;
    {
        const DbLock lock(mu);
        const DbLock::BackgroundJob job;
        DbLock::unlocked([&mu] {
            CHECK(free_elsewhere(mu));
            DbLock::relocked([&mu] {
                CHECK_FALSE(free_elsewhere(mu));
                CHECK_FALSE(DbLock::in_background());
            });
            CHECK(free_elsewhere(mu));
            CHECK(DbLock::in_background());
            CHECK_THROWS_AS(DbLock::relocked([]() -> int { throw std::runtime_error("x"); }),
                            std::runtime_error);
            CHECK(free_elsewhere(mu));  // oddana także po wyjątku
        });
        CHECK_FALSE(free_elsewhere(mu));
        CHECK(DbLock::relocked([] { return 3; }) == 3);  // blokada już jest: zwykłe wykonanie
    }
    CHECK(DbLock::relocked([] { return 5; }) == 5);  // bez DbLock
}

TEST_CASE("DbLock 5d-1: parallel - kazdy element raz, praca pod blokada po kolei, siec w unlocked razem",
          "[fast][dblock]") {
    std::mutex mu;
    constexpr std::size_t kItems = 40;
    std::vector<int> seen(kItems, 0);
    std::atomic<int> locked_inside{0};
    std::atomic<int> locked_max{0};
    std::atomic<int> unlocked_inside{0};
    std::atomic<int> unlocked_max{0};
    const auto bump = [](std::atomic<int>& now, std::atomic<int>& max) {
        const int v = ++now;
        for (int m = max.load(); v > m && !max.compare_exchange_weak(m, v);) {
        }
    };
    {
        const DbLock lock(mu);
        DbLock::parallel(kItems, 4, [&](std::size_t i) {
            bump(locked_inside, locked_max);  // pod blokadą wątku roboczego
            ++seen[i];
            --locked_inside;
            DbLock::unlocked([&] {  // „sieć”: bez blokady, równolegle
                bump(unlocked_inside, unlocked_max);
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                --unlocked_inside;
            });
        });
        CHECK_FALSE(free_elsewhere(mu));  // wołający znowu ma blokadę
    }
    CHECK(std::ranges::all_of(seen, [](int n) { return n == 1; }));
    CHECK(locked_max.load() == 1);
    CHECK(unlocked_max.load() > 1);

    std::vector<int> order;
    DbLock::parallel(3, 4,
                     [&](std::size_t i) { order.push_back(static_cast<int>(i)); });  // bez blokady: po kolei
    CHECK(order == std::vector<int>{0, 1, 2});
}
