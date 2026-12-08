#include "es/srv/infra/migrations.hpp"

#include <array>

namespace es::srv::infra {

namespace {

constexpr std::array<Migration, 4> kMigrations{{
    {1, "schema_serwera", &schema_0001_script},
    {2, "indeks_chunk_md5c_sha256", &schema_0002_script},
    {3, "kontener_sfc", &schema_0003_script},

    {4, "pliki_extras_gog", &schema_0004_script},
}};

}  // namespace

std::span<const Migration> server_migrations() noexcept {
    return kMigrations;
}

}  // namespace es::srv::infra
