#pragma once

// Blokada jedynego połączenia SQLite (`db_mutex`) z zakresem, zapamiętana w wątku (audyt 2026-12-01 pkt 2).
// Kod wywołany pod blokadą może ją na chwilę zwolnić na wolną pracę bez bazy (Argon2, odczyt pliku):
// `DbLock::unlocked(f)`. Wywołujący po powrocie znowu ma blokadę, także gdy `f` rzuci wyjątek. Stan bazy
// przeczytany przed `unlocked` może się w tym czasie zmienić: kod po powrocie sprawdza to, co ważne,
// ponownie.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace es::srv::app {

class DbLock {
public:
    explicit DbLock(std::mutex& mu);
    DbLock(const DbLock&) = delete;
    DbLock& operator=(const DbLock&) = delete;
    DbLock(DbLock&&) = delete;
    DbLock& operator=(DbLock&&) = delete;
    ~DbLock();

    // Wykonuje `f` bez blokady bieżącego wątku; bez aktywnego `DbLock` po prostu wykonuje `f`. W wątku
    // zadania
    // (`BackgroundJob`) `f` działa z priorytetem tła.
    template <class F>
    static decltype(auto) unlocked(F&& f) {
        DbLock* held = current();
        if (held == nullptr || !held->lock_.owns_lock()) {  // bez blokady albo już wewnątrz `unlocked`
            return std::forward<F>(f)();
        }
        held->release();
        const Relock relock{*held};
        const Background background;  // kończy się przed ponownym wzięciem blokady
        return std::forward<F>(f)();
    }

    // Odwrotność `unlocked`, tylko z wątku, który jest w `unlocked`: bierze blokadę na czas `f` (krótki
    // zapis, np. postęp zadania co sekundę) bez priorytetu tła i oddaje ją po `f`. Bez `unlocked` po prostu
    // wykonuje `f`.
    template <class F>
    static decltype(auto) relocked(F&& f) {
        DbLock* held = current();
        if (held == nullptr || held->lock_.owns_lock()) {
            return std::forward<F>(f)();
        }
        const Foreground foreground;  // przed blokadą, kończy się po jej oddaniu
        held->acquire();
        const Unlock unlock{*held};
        return std::forward<F>(f)();
    }

    // `fn(i)` dla i z [0, n) w najwyżej `workers` wątkach (5d-1, jak GogGui): każdy wątek bierze własną
    // blokadę bazy, a `fn` zwalnia ją na sieć przez `unlocked`, więc zapytania idą równolegle, a zapisy po
    // kolei. Bez aktywnego `DbLock` (testy bez muteksu): po kolei w bieżącym wątku. `fn` nie rzuca.
    template <class F>
    static void parallel(std::size_t n, std::size_t workers, F&& fn) {
        DbLock* held = current();
        if (held == nullptr || !held->lock_.owns_lock() || workers <= 1 || n <= 1) {
            for (std::size_t i = 0; i < n; ++i) {
                fn(i);
            }
            return;
        }
        std::mutex& mu = *held->lock_.mutex();
        unlocked([&] {
            std::atomic<std::size_t> next{0};
            std::vector<std::jthread> pool;
            for (std::size_t w = 0; w < std::min(workers, n); ++w) {
                pool.emplace_back([&] {
                    const BackgroundJob job;  // wołane tylko z zadań w tle: sieć z priorytetem tła
                    const DbLock lock(mu);
                    for (std::size_t i = next++; i < n; i = next++) {
                        fn(i);
                    }
                });
            }
        });
    }

    // Zakres obsługi zadania w tle (ADR 0016): priorytet tła tylko bez blokady bazy (`unlocked`), pod blokadą
    // normalny. Z priorytetem tła na zajętym dysku zadanie trzymałoby bazę sekundami, a klienci by czekali.
    class BackgroundJob {
    public:
        BackgroundJob() noexcept;
        BackgroundJob(const BackgroundJob&) = delete;
        BackgroundJob& operator=(const BackgroundJob&) = delete;
        BackgroundJob(BackgroundJob&&) = delete;
        BackgroundJob& operator=(BackgroundJob&&) = delete;
        ~BackgroundJob();

    private:
        bool previous_;
    };

    // Czy bieżący wątek działa teraz z priorytetem tła (test).
    [[nodiscard]] static bool in_background() noexcept;

private:
    struct Background {
        Background() noexcept;
        Background(const Background&) = delete;
        Background& operator=(const Background&) = delete;
        Background(Background&&) = delete;
        Background& operator=(Background&&) = delete;
        ~Background();
        bool active = false;
    };

    struct Foreground {  // wyłącza priorytet tła wątku na czas zakresu (gdy był włączony)
        Foreground() noexcept;
        Foreground(const Foreground&) = delete;
        Foreground& operator=(const Foreground&) = delete;
        Foreground(Foreground&&) = delete;
        Foreground& operator=(Foreground&&) = delete;
        ~Foreground();
        bool active = false;
    };

    struct Unlock {
        explicit Unlock(DbLock& l) noexcept : lock(l) {}
        DbLock& lock;
        Unlock(const Unlock&) = delete;
        Unlock& operator=(const Unlock&) = delete;
        Unlock(Unlock&&) = delete;
        Unlock& operator=(Unlock&&) = delete;
        ~Unlock() { lock.release(); }
    };

    struct Relock {
        explicit Relock(DbLock& l) noexcept : lock(l) {}
        DbLock& lock;
        Relock(const Relock&) = delete;
        Relock& operator=(const Relock&) = delete;
        Relock(Relock&&) = delete;
        Relock& operator=(Relock&&) = delete;
        ~Relock() { lock.acquire(); }
    };

    [[nodiscard]] static DbLock*& current() noexcept;
    void acquire();
    void release();  // w trybie diagnostycznym zgłasza bazę trzymaną ponad sekundę

    std::unique_lock<std::mutex> lock_;
    DbLock* previous_;
    std::chrono::steady_clock::time_point since_;
};

}  // namespace es::srv::app
