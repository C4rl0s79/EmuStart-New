#pragma once
// Wrapper serwera uruchamiający izolowany proces `es-extract` (Etap 6b-2, ADR 0004 T-27).

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace es::srv::emu {

struct ArchiveEntry {
    std::string path;
    std::uint64_t size = 0;
    bool is_dir = false;
};

struct ExtractLimits {
    std::uint64_t max_bytes = 4ULL * 1024ULL * 1024ULL * 1024ULL;
    std::uint64_t max_files = 50'000ULL;
    std::uint64_t max_ratio = 200ULL;
    std::chrono::milliseconds timeout{120'000};
};

struct ExtractStats {
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
};

class ArchiveExtractor {
public:
    explicit ArchiveExtractor(std::filesystem::path exe_path) : exe_(std::move(exe_path)) {}

    [[nodiscard]] std::expected<std::vector<ArchiveEntry>, std::string> list(
        const std::filesystem::path& archive_path,
        std::chrono::milliseconds timeout = std::chrono::milliseconds{60'000}) const;

    [[nodiscard]] std::expected<ExtractStats, std::string> extract(const std::filesystem::path& archive_path,
                                                                   const std::filesystem::path& dest_dir,
                                                                   const ExtractLimits& limits = {}) const;

private:
    std::filesystem::path exe_;
};

}  // namespace es::srv::emu
