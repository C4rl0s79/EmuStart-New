// Własności P1-P8 diffu (es-manifest-v1 §7) na losowych manifestach ze stałymi ziarnami.
#include "support.hpp"

#include "es/manifest/plan.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <random>
#include <set>

using namespace es::manifest;
using namespace es::manifest::testing;

namespace {

constexpr int kRounds = 300;

std::set<Digest> unique_chunks(const EsManifest& m) {
    std::set<Digest> out;
    for (const File& f : m.files) {
        for (const Chunk& c : f.chunks) {
            out.insert(c.sha256);
        }
    }
    return out;
}

// Manifest z odwróconą kolejnością budowy (te same pliki): wynik make_manifest musi być identyczny.
EsManifest rebuilt_reversed(const EsManifest& m) {
    std::vector<File> files(m.files.rbegin(), m.files.rend());
    return manifest_of(std::move(files), m.unit.key);
}

}  // namespace

TEST_CASE("P1: diff(A, A) jest pusty", "[fast][properties]") {
    std::mt19937_64 rng(1);
    for (int i = 0; i < kRounds; ++i) {
        const EsManifest a = random_manifest(rng);
        const Plan p = diff(a, a);
        CHECK(p.add.empty());
        CHECK(p.replace.empty());
        CHECK(p.remove.empty());
        CHECK(p.rename_case.empty());
        CHECK(p.download_set.empty());
    }
}

TEST_CASE("P2 i P5: apply(A, diff(A, B)) = B poza keep; chunk lokalny nigdy z serwera",
          "[fast][properties]") {
    std::mt19937_64 rng(2);
    for (int i = 0; i < kRounds; ++i) {
        const EsManifest a = random_manifest(rng);
        const EsManifest b = random_manifest(rng);
        const LocalIndex local = local_index_of(a);
        const Plan p = diff(a, b);
        for (const Download& d : p.download_set) {
            CHECK_FALSE(local.contains(d.sha256));  // P5
        }
        State s = state_of(a);
        apply(s, p, local);
        CHECK(equal_except_keep(s, b));  // P2
    }
}

TEST_CASE("P3: diff(pusty, B) dodaje wszystko i pobiera unikalne chunki B", "[fast][properties]") {
    std::mt19937_64 rng(3);
    for (int i = 0; i < kRounds; ++i) {
        const EsManifest b = random_manifest(rng);
        const Plan p = diff(empty_manifest(), b);
        CHECK(p.add.size() == b.files.size());
        std::set<Digest> got;
        for (const Download& d : p.download_set) {
            got.insert(d.sha256);
        }
        CHECK(got == unique_chunks(b));
    }
}

TEST_CASE("P4: chunk w download_set raz, suma csize nie wieksza niz unikalnych chunkow B",
          "[fast][properties]") {
    std::mt19937_64 rng(4);
    for (int i = 0; i < kRounds; ++i) {
        const EsManifest a = random_manifest(rng);
        const EsManifest b = random_manifest(rng);
        const Plan p = diff(a, b);
        std::set<Digest> seen;
        std::uint64_t sum = 0;
        for (const Download& d : p.download_set) {
            CHECK(seen.insert(d.sha256).second);
            sum += d.csize;
        }
        CHECK(sum == p.download_bytes);
        std::uint64_t all_b = 0;
        std::set<Digest> counted;
        for (const File& f : b.files) {
            for (const Chunk& c : f.chunks) {
                if (counted.insert(c.sha256).second) {
                    all_b += c.csize;
                }
            }
        }
        CHECK(p.download_bytes <= all_b);
    }
}

TEST_CASE("P6: plan liczony ze stanu czesciowo zastosowanego konczy sie stanem B", "[fast][properties]") {
    std::mt19937_64 rng(6);
    for (int i = 0; i < kRounds; ++i) {
        const EsManifest a = random_manifest(rng);
        const EsManifest b = random_manifest(rng);
        const Plan full = diff(a, b);
        // Przerwanie: zastosowano tylko część dodań i zamian (z dziennika), usunięcia jeszcze nie.
        State partial = state_of(a);
        std::size_t k = 0;
        for (const auto* list : {&full.add, &full.replace}) {
            for (const FilePlan& fp : *list) {
                if (++k % 2 == 0) {
                    partial[*fold_path(fp.target.path)] = fp.target;
                }
            }
        }
        std::vector<File> files;
        for (const auto& [key, f] : partial) {
            files.push_back(f);
        }
        const EsManifest mid = manifest_of(std::move(files));
        // Lokalnie dostępne: chunki A (stare pliki) i to, co już zapisano.
        LocalIndex local = local_index_of(a);
        for (const auto& [sha, src] : local_index_of(mid)) {
            local.try_emplace(sha, src);
        }
        const Plan rest = diff(mid, b, &local);
        State s = state_of(mid);
        apply(s, rest, local);
        CHECK(equal_except_keep(s, b));
    }
}

TEST_CASE("P7: determinizm - ten sam plan bajt w bajt niezaleznie od kolejnosci budowy",
          "[fast][properties]") {
    std::mt19937_64 rng(7);
    for (int i = 0; i < kRounds; ++i) {
        const EsManifest a = random_manifest(rng);
        const EsManifest b = random_manifest(rng);
        const std::string one = serialize(diff(a, b));
        const std::string two = serialize(diff(rebuilt_reversed(a), rebuilt_reversed(b)));
        CHECK(one == two);
        CHECK(serialize(rebuilt_reversed(a)) == serialize(a));
    }
}

TEST_CASE("P8: zmiana tylko wielkosci liter to wylacznie rename_case", "[fast][properties]") {
    std::mt19937_64 rng(8);
    for (int i = 0; i < kRounds; ++i) {
        const EsManifest a = random_manifest(rng);
        std::vector<File> renamed = a.files;
        for (File& f : renamed) {
            std::ranges::transform(f.path, f.path.begin(), [](unsigned char c) {
                return static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A'
                                                              : (c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c));
            });
        }
        const EsManifest b = manifest_of(std::move(renamed));
        const Plan p = diff(a, b);
        CHECK(p.add.empty());
        CHECK(p.replace.empty());
        CHECK(p.remove.empty());
        CHECK(p.download_set.empty());
        std::size_t changed = 0;
        for (std::size_t k = 0; k < a.files.size(); ++k) {
            changed += a.files[k].path != b.files[k].path ? 1U : 0U;
        }
        CHECK(p.rename_case.size() == changed);
    }
}
