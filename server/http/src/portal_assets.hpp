#pragma once

// Pliki strony z `server/http/portal`, wkompilowane przez CMake (`portal_assets.cpp`).

#include <span>
#include <string_view>

namespace es::srv::http {

struct PortalAsset {
    std::string_view path;
    std::string_view type;
    std::string_view data;
};

[[nodiscard]] std::span<const PortalAsset> portal_assets() noexcept;

}  // namespace es::srv::http
