#include "es/srv/app/db_lock.hpp"

namespace es::srv::app {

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
