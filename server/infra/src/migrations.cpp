#include "es/srv/infra/migrations.hpp"

#include <array>

namespace es::srv::infra {

namespace {

constexpr std::array<Migration, 1> kMigrations{{
    {1, "schema_serwera", &schema_0001_script},
}};

}  // namespace

std::span<const Migration> server_migrations() noexcept {
    return kMigrations;
}

}  // namespace es::srv::infra
