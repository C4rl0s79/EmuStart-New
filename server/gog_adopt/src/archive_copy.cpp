#include "es/srv/gog_adopt/archive_copy.hpp"

#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <system_error>
#include <utility>

namespace es::srv::gog_adopt {

namespace {

namespace fs = std::filesystem;

std::unexpected<ArchiveError> fail(std::string message) {
    return std::unexpected(ArchiveError{ArchiveErrc::io_error, std::move(message)});
}

bool inside(const fs::path& child, const fs::path& parent) {
    std::error_code ec;
    const fs::path c = fs::absolute(child, ec).lexically_normal();
    const fs::path p = fs::absolute(parent, ec).lexically_normal();
    const fs::path rel = c.lexically_relative(p);
    return !rel.empty() && *rel.begin() != "..";
}

// Kopia jednego pliku z utworzeniem katalogów; istniejący cel (wspólny chunk) pomijany.
bool copy_one(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    if (ec) {
        return false;
    }
    (void)fs::copy_file(from, to, fs::copy_options::skip_existing, ec);  // false = już był (wspólny)
    return !ec;
}

struct Product {
    std::vector<const ManifestRef*> manifests;
    std::map<crypto::Md5Digest, std::uint64_t> chunks;  // md5c → csize
    std::uint64_t bytes = 0;
};

}  // namespace

ArchiveResult<CopyResult> archive_copy(const GogGuiArchive& source, const fs::path& target,
                                       const CopySelection& selection, const StatsProgress& progress) {
    const auto report = [&](std::string_view phase, std::uint64_t done, std::uint64_t total) {
        if (progress) {
            progress(phase, done, total);
        }
    };
    std::error_code ec;
    if (fs::exists(target, ec) || ec) {
        return fail("cel już istnieje: " + common::utf8_of(target));
    }
    if (inside(target, source.root())) {
        return fail("cel leży w archiwum źródłowym");
    }
    report("rekordy", 0, 0);
    auto scan = source.scan();
    if (!scan) {
        return std::unexpected(scan.error());
    }
    std::map<std::string, Product> products;
    for (const BuildRecord& r : scan->records) {
        auto& p = products[r.product_id];
        for (const ManifestRef& m : r.manifests) {
            p.manifests.push_back(&m);
        }
    }
    std::vector<std::string> picked = selection.products;
    for (const std::string& pid : picked) {
        if (!products.contains(pid)) {
            return fail("brak produktu w archiwum: " + pid);
        }
    }
    // Chunki z manifestów: wszystkich produktów przy `smallest`, inaczej tylko wybranych.
    std::uint64_t total = 0;
    for (const auto& [pid, p] : products) {
        total += (picked.empty() || std::ranges::contains(picked, pid)) ? p.manifests.size() : 0;
    }
    std::uint64_t done = 0;
    for (auto& [pid, p] : products) {
        if (!picked.empty() && !std::ranges::contains(picked, pid)) {
            continue;
        }
        for (const ManifestRef* m : p.manifests) {
            report("manifesty", done++, total);
            auto list = source.manifest_chunks(*m);
            if (!list) {
                return fail("manifest " + m->id + ": " + list.error().message);
            }
            if (!*list) {
                continue;  // brak pliku manifestu: przejęcie oznaczy build jako niekompletny
            }
            for (const gog::CdnChunk& c : **list) {
                if (p.chunks.try_emplace(c.md5c, c.csize).second) {
                    p.bytes += c.csize;
                }
            }
        }
    }
    report("manifesty", done, total);
    if (picked.empty()) {
        std::vector<std::pair<std::uint64_t, std::string>> by_size;
        for (const auto& [pid, p] : products) {
            if (p.bytes > 0) {
                by_size.emplace_back(p.bytes, pid);
            }
        }
        std::ranges::sort(by_size);
        std::uint64_t sum = 0;
        for (const auto& [bytes, pid] : by_size) {
            if (picked.size() >= selection.smallest ||
                (selection.max_bytes != 0 && sum + bytes > selection.max_bytes)) {
                break;
            }
            sum += bytes;
            picked.push_back(pid);
        }
    }
    std::ranges::sort(picked);

    CopyResult out;
    out.products = picked;
    if (!copy_one(source.root() / "archive.json", target / "archive.json")) {
        return fail("kopiowanie archive.json");
    }
    std::set<fs::path> manifests;                       // wspólne dla kilku produktów lub buildów: raz
    std::map<crypto::Md5Digest, std::uint64_t> chunks;  // md5c → csize (= rozmiar pliku)
    for (const std::string& pid : picked) {
        const Product& p = products.at(pid);
        for (fs::directory_iterator f(source.root() / "products" / pid, ec), end; !ec && f != end;
             f.increment(ec)) {
            if (!copy_one(f->path(), target / "products" / pid / f->path().filename())) {
                return fail("kopiowanie rekordu " + pid);
            }
        }
        if (const fs::path j = source.root() / "migrations" / (pid + ".json"); fs::exists(j, ec)) {
            if (!copy_one(j, target / "migrations" / j.filename())) {
                return fail("kopiowanie dziennika " + pid);
            }
        }
        for (const ManifestRef* m : p.manifests) {
            const fs::path from = source.manifest_path(*m);
            if (fs::exists(from, ec) && manifests.insert(from).second) {
                if (!copy_one(from, target / from.lexically_relative(source.root()))) {
                    return fail("kopiowanie manifestu " + m->id);
                }
                ++out.manifests;
            }
        }
        for (const auto& [md5c, csize] : p.chunks) {
            chunks.try_emplace(md5c, csize);
        }
    }
    std::uint64_t n = 0;
    for (const auto& [md5c, csize] : chunks) {
        report("kopiowanie", n++, chunks.size());
        const fs::path from = source.chunk_path(md5c);
        if (!fs::exists(from, ec)) {
            ++out.chunks_missing;
            continue;
        }
        if (!copy_one(from, target / from.lexically_relative(source.root()))) {
            return fail("kopiowanie chunka " + common::utf8_of(from.filename()));
        }
        ++out.chunks.files;
        out.chunks.bytes += csize;
    }
    report("kopiowanie", n, chunks.size());
    return out;
}

}  // namespace es::srv::gog_adopt
