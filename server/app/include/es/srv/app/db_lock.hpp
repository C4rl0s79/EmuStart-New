#pragma once

// Blokada jedynego połączenia SQLite (`db_mutex`) z zakresem, zapamiętana w wątku (audyt 2026-12-01 pkt 2).
// Kod wywołany pod blokadą może ją na chwilę zwolnić na wolną pracę bez bazy (Argon2, odczyt pliku):
// `DbLock::unlocked(f)`. Wywołujący po powrocie znowu ma blokadę, także gdy `f` rzuci wyjątek. Stan bazy
// przeczytany przed `unlocked` może się w tym czasie zmienić: kod po powrocie sprawdza to, co ważne,
// ponownie.

#include <mutex>
#include <utility>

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
        if (held == nullptr) {
            return std::forward<F>(f)();
        }
        held->lock_.unlock();
        const Relock relock{held->lock_};
        const Background background;  // kończy się przed ponownym wzięciem blokady
        return std::forward<F>(f)();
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

    struct Relock {
        explicit Relock(std::unique_lock<std::mutex>& l) noexcept : lock(l) {}
        std::unique_lock<std::mutex>& lock;
        Relock(const Relock&) = delete;
        Relock& operator=(const Relock&) = delete;
        Relock(Relock&&) = delete;
        Relock& operator=(Relock&&) = delete;
        ~Relock() { lock.lock(); }
    };

    [[nodiscard]] static DbLock*& current() noexcept;

    std::unique_lock<std::mutex> lock_;
    DbLock* previous_;
};

}  // namespace es::srv::app
