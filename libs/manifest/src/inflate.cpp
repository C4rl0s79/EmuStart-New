#include "es/manifest/inflate.hpp"

#include <zlib.h>

#include <algorithm>
#include <limits>
#include <new>
#include <string>
#include <utility>

namespace es::manifest {

namespace {

// Strumień zlib zwalniany w destruktorze.
class Inflater {
public:
    Inflater() {
        if (inflateInit(&strm_) != Z_OK) {
            throw std::bad_alloc();
        }
    }
    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;
    ~Inflater() { inflateEnd(&strm_); }

    z_stream& operator*() noexcept { return strm_; }

private:
    z_stream strm_{};
};

constexpr std::size_t kMaxZlibInput = std::numeric_limits<uInt>::max();

std::unexpected<ManifestError> from_zlib(int rc) {
    if (rc == Z_NEED_DICT) {
        return fail(ManifestErrc::unsupported_format, "strumień zlib ze słownikiem predefiniowanym");
    }
    if (rc == Z_DATA_ERROR) {
        return fail(ManifestErrc::hash_mismatch, "uszkodzony strumień zlib");
    }
    if (rc == Z_MEM_ERROR) {
        throw std::bad_alloc();
    }
    return fail(ManifestErrc::size_mismatch, "strumień zlib ucięty");
}

}  // namespace

MResult<std::vector<std::uint8_t>> inflate_chunk(std::span<const std::uint8_t> compressed, std::uint64_t size,
                                                 std::uint64_t limit) {
    if (size > limit) {
        return fail(ManifestErrc::limit_exceeded, "rozmiar chunka ponad limit");
    }
    if (compressed.size() > kMaxZlibInput) {
        return fail(ManifestErrc::limit_exceeded, "za duże dane skompresowane");
    }
    std::vector<std::uint8_t> out(static_cast<std::size_t>(size));
    Inflater inf;
    z_stream& s = *inf;
    s.next_in = const_cast<Bytef*>(compressed.data());  // NOLINT: zlib nie zmienia wejścia
    s.avail_in = static_cast<uInt>(compressed.size());
    s.next_out = out.data();
    s.avail_out = static_cast<uInt>(out.size());
    int rc = Z_OK;
    while (s.avail_out > 0) {
        rc = inflate(&s, Z_NO_FLUSH);
        if (rc == Z_STREAM_END) {
            break;
        }
        if (rc != Z_OK) {
            return from_zlib(rc);
        }
    }
    if (rc != Z_STREAM_END) {
        // Bufor pełny: strumień musi się teraz skończyć bez ani jednego bajtu więcej.
        std::uint8_t extra = 0;
        s.next_out = &extra;
        s.avail_out = 1;
        rc = inflate(&s, Z_NO_FLUSH);
        if (s.avail_out == 0) {
            return fail(ManifestErrc::decompression_limit, "chunk po dekompresji większy niż size");
        }
        if (rc != Z_STREAM_END) {
            return from_zlib(rc == Z_OK ? Z_BUF_ERROR : rc);
        }
    }
    if (s.avail_out != 0) {
        return fail(ManifestErrc::size_mismatch, "chunk po dekompresji mniejszy niż size");
    }
    if (s.avail_in != 0) {
        return fail(ManifestErrc::size_mismatch, "dane za końcem strumienia zlib");
    }
    return out;
}

MResult<std::vector<std::uint8_t>> inflate_document(std::span<const std::uint8_t> compressed,
                                                    std::size_t limit) {
    if (compressed.size() > kMaxZlibInput) {
        return fail(ManifestErrc::limit_exceeded, "za duże dane skompresowane");
    }
    std::vector<std::uint8_t> out;
    Inflater inf;
    z_stream& s = *inf;
    s.next_in = const_cast<Bytef*>(compressed.data());  // NOLINT: zlib nie zmienia wejścia
    s.avail_in = static_cast<uInt>(compressed.size());
    constexpr std::size_t kStep = std::size_t{1} << 20U;
    for (;;) {
        const std::size_t used = out.size();
        // Jeden bajt ponad limit wystarczy, żeby wykryć przekroczenie.
        const std::size_t grow = std::min(kStep, limit + 1 - used);
        out.resize(used + grow);
        s.next_out = out.data() + used;
        s.avail_out = static_cast<uInt>(grow);
        const int rc = inflate(&s, Z_NO_FLUSH);
        out.resize(used + grow - s.avail_out);
        if (out.size() > limit) {
            return fail(ManifestErrc::decompression_limit, "dokument po dekompresji ponad limit");
        }
        if (rc == Z_STREAM_END) {
            break;
        }
        if (rc != Z_OK) {
            return from_zlib(rc);
        }
        if (s.avail_in == 0 && s.avail_out != 0) {
            return fail(ManifestErrc::size_mismatch, "strumień zlib ucięty");
        }
    }
    if (s.avail_in != 0) {
        return fail(ManifestErrc::size_mismatch, "dane za końcem strumienia zlib");
    }
    return out;
}

MResult<std::vector<std::uint8_t>> verify_chunk(const Chunk& chunk, std::span<const std::uint8_t> stored,
                                                std::uint64_t limit) {
    if (stored.size() != chunk.csize) {
        return fail(ManifestErrc::size_mismatch, "rozmiar przechowywanego chunka różny od csize");
    }
    std::vector<std::uint8_t> data;
    if (chunk.comp == api::ChunkCompression::none) {
        if (chunk.csize != chunk.size) {
            return fail(ManifestErrc::size_mismatch, "chunk bez kompresji z csize różnym od size");
        }
        data.assign(stored.begin(), stored.end());
    } else {
        auto inflated = inflate_chunk(stored, chunk.size, limit);
        if (!inflated) {
            return inflated;
        }
        data = std::move(*inflated);
    }
    if (crypto::sha256(std::span<const std::uint8_t>(data)) != chunk.sha256) {
        return fail(ManifestErrc::hash_mismatch, "SHA-256 chunka różne od manifestu");
    }
    return data;
}

std::vector<std::uint8_t> deflate_chunk(std::span<const std::uint8_t> data) {
    uLongf len = compressBound(static_cast<uLong>(data.size()));
    std::vector<std::uint8_t> out(len);
    if (compress2(out.data(), &len, data.data(), static_cast<uLong>(data.size()), 6) != Z_OK) {
        return {};
    }
    out.resize(len);
    return out;
}

}  // namespace es::manifest
