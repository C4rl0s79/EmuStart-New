#include "es/srv/app/db_lock.hpp"

#include "es/common/diag.hpp"

#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace es::srv::app {

namespace {

bool& job_thread() noexcept {
    thread_local bool flag = false;
    return flag;
}

bool& background() noexcept {
    thread_local bool flag = false;
    return flag;
}

}  // namespace

DbLock::BackgroundJob::BackgroundJob() noexcept : previous_(job_thread()) {
    job_thread() = true;
}

DbLock::BackgroundJob::~BackgroundJob() {
    job_thread() = previous_;
}

bool DbLock::in_background() noexcept {
    return background();
}

DbLock::Background::Background() noexcept : active(job_thread() && !background()) {
    if (!active) {
        return;
    }
#ifdef _WIN32
    (void)SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
#endif
    background() = true;
}

DbLock::Background::~Background() {
    if (!active) {
        return;
    }
#ifdef _WIN32
    (void)SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
#endif
    background() = false;
}

DbLock::Foreground::Foreground() noexcept : active(background()) {
    if (!active) {
        return;
    }
#ifdef _WIN32
    (void)SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
#endif
    background() = false;
}

DbLock::Foreground::~Foreground() {
    if (!active) {
        return;
    }
#ifdef _WIN32
    (void)SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
#endif
    background() = true;
}

DbLock*& DbLock::current() noexcept {
    thread_local DbLock* held = nullptr;
    return held;
}

void DbLock::acquire() {
    lock_.lock();
    since_ = std::chrono::steady_clock::now();
}

void DbLock::release() {
    const auto held = std::chrono::steady_clock::now() - since_;
    lock_.unlock();
    if (held > std::chrono::seconds(1) && common::diag::on()) {
        common::diag::line(
            std::string("baza zajęta przez ") + (job_thread() ? "zadanie w tle" : "żądanie") + ": " +
            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(held).count()) + " ms");
    }
}

DbLock::DbLock(std::mutex& mu) : lock_(mu, std::defer_lock), previous_(current()) {
    acquire();
    current() = this;
}

DbLock::~DbLock() {
    release();
    current() = previous_;
}

}  // namespace es::srv::app
