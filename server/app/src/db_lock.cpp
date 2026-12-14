#include "es/srv/app/db_lock.hpp"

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

DbLock::DbLock(std::mutex& mu) : lock_(mu), previous_(current()) {
    current() = this;
}

DbLock::~DbLock() {
    current() = previous_;
}

}  // namespace es::srv::app
