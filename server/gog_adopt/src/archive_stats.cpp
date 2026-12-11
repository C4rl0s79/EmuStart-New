#include "es/srv/gog_adopt/archive_stats.hpp"

#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace es::srv::gog_adopt {

namespace {

namespace fs = std::filesystem;

struct DigestHash {
    std::size_t operator()(const crypto::Md5Digest& d) const noexcept {
        std::size_t h = 0;
        std::memcpy(&h, d.data(), sizeof(h));
        return h;
    }
};

enum : std::uint8_t { kLive = 1, kOld = 2, kSeen = 4 };

// Numery buildów GOG rosną; dłuższy numer jest większy.
bool newer(const std::string& a, const std::string& b) {
    return a.size() != b.size() ? a.size() > b.size() : a > b;
}

// Wpisy katalogu bez `.` i `..`; FindFirstFileExW z dużym pobieraniem (szybko także przez udział sieciowy).
template <class Fn>
void each(const fs::path& dir, Fn&& fn) {
    WIN32_FIND_DATAW d{};
    HANDLE h = FindFirstFileExW((dir / L"*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        std::string name;
        for (const wchar_t* c = d.cFileName; *c != L'\0'; ++c) {  // NOLINT(*-pointer-arithmetic)
            name.push_back(*c < 0x80 ? static_cast<char>(*c) : '?');
        }
        if (name != "." && name != "..") {
            fn(name, (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0,
               (static_cast<std::uint64_t>(d.nFileSizeHigh) << 32U) | d.nFileSizeLow);
        }
    } while (FindNextFileW(h, &d) != 0);
    FindClose(h);
}

std::string manifest_key(const ManifestRef& m) {
    return (m.dependency ? "dep/" : "depot/") + m.id;
}

}  // namespace

ArchiveResult<ArchiveStats> archive_stats(const GogGuiArchive& archive, const StatsProgress& progress) {
    const auto report = [&](std::string_view phase, std::uint64_t done, std::uint64_t total) {
        if (progress) {
            progress(phase, done, total);
        }
    };
    report("rekordy", 0, 0);
    auto scan = archive.scan();
    if (!scan) {
        return std::unexpected(scan.error());
    }
    ArchiveStats out;
    out.rejected = scan->rejected;

    // Bieżący build produktu = najnowszy kompletny.
    std::map<std::string, const BuildRecord*> current;
    for (const BuildRecord& r : scan->records) {
        (r.complete ? out.builds_complete : out.builds_incomplete) += 1;
        if (!r.complete) {
            continue;
        }
        auto [it, added] = current.try_emplace(r.product_id, &r);
        if (!added && newer(r.build_id, it->second->build_id)) {
            it->second = &r;
        }
    }
    out.products = current.size();

    // Manifest → flaga (żywy, gdy w bieżącym buildzie; inaczej stary). Ten sam manifest bywa w wielu
    // buildach.
    std::map<std::string, std::pair<const ManifestRef*, std::uint8_t>> manifests;
    for (const BuildRecord& r : scan->records) {
        const auto cur = current.find(r.product_id);
        const bool live = cur != current.end() && cur->second == &r;
        out.older_builds += live ? 0 : 1;
        for (const ManifestRef& m : r.manifests) {
            auto& slot = manifests.try_emplace(manifest_key(m), &m, std::uint8_t{0}).first->second;
            slot.second |= live ? kLive : kOld;
        }
    }

    std::unordered_map<crypto::Md5Digest, std::uint8_t, DigestHash> chunks;
    std::uint64_t done = 0;
    for (const auto& [key, entry] : manifests) {
        report("manifesty", done++, manifests.size());
        auto list = archive.manifest_chunks(*entry.first);
        if (!list) {
            ++out.manifests_bad;
            continue;
        }
        if (!*list) {
            ++out.manifests_missing;
            continue;
        }
        ++out.manifests;
        for (const gog::CdnChunk& c : **list) {
            chunks[c.md5c] |= entry.second;
        }
    }
    report("manifesty", done, manifests.size());

    // Układ stały `chunks/<ab>/<cd>/<md5c>`; postęp po katalogach pierwszego poziomu.
    const fs::path root = archive.root() / "chunks";
    std::vector<fs::path> top;
    each(root, [&](const std::string& name, bool dir, std::uint64_t) {
        if (dir) {
            top.push_back(root / name);
        }
    });
    std::ranges::sort(top);
    for (std::size_t i = 0; i < top.size(); ++i) {
        report("chunki", i, top.size());
        std::vector<fs::path> subs;
        each(top[i], [&](const std::string& name, bool dir, std::uint64_t) {
            if (dir) {
                subs.push_back(top[i] / name);
            }
        });
        for (const fs::path& sub : subs) {
            each(sub, [&](const std::string& name, bool dir, std::uint64_t size) {
                if (dir) {
                    return;
                }
                ++out.total.files;
                out.total.bytes += size;
                const auto raw = crypto::from_hex(name);
                FileCount* bucket = &out.unreferenced;
                if (raw && raw->size() == crypto::Md5Digest{}.size()) {
                    crypto::Md5Digest d{};
                    std::ranges::copy(*raw, d.begin());
                    if (auto hit = chunks.find(d); hit != chunks.end()) {
                        hit->second |= kSeen;
                        bucket = (hit->second & kLive) != 0 ? &out.live : &out.old_only;
                    }
                }
                ++bucket->files;
                bucket->bytes += size;
            });
        }
    }
    report("chunki", top.size(), top.size());
    out.live_missing = static_cast<std::uint64_t>(std::ranges::count_if(
        chunks, [](const auto& kv) { return (kv.second & kLive) != 0 && (kv.second & kSeen) == 0; }));
    return out;
}

}  // namespace es::srv::gog_adopt
