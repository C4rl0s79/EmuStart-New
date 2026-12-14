// Blokada bazy z zakresem i zwalnianie jej na wolną pracę (audyt 2026-12-01 pkt 2).
#include "es/srv/app/db_lock.hpp"
#include "es/srv/app/password.hpp"

#include <catch2/catch_test_macros.hpp>

#include <future>
#include <mutex>
#include <stdexcept>
#include <string>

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
