#pragma once

// Narzędzia testów es_manifest: pliki z prawdziwej treści, losowe manifesty (stałe ziarna), symulacja
// zastosowania planu (P2, P6).

#include "es/manifest/manifest.hpp"
#include "es/manifest/plan.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace es::manifest::testing {

inline Digest sha(std::string_view s) {
    return crypto::sha256(s);
}

// Plik z treści podzielonej na kawałki (każdy kawałek = chunk bez kompresji).
inline File file_of(std::string path, const std::vector<std::string>& pieces,
                    std::vector<api::FileFlag> flags = {}) {
    File f;
    f.path = std::move(path);
    f.flags = std::move(flags);
    std::string whole;
    for (const std::string& p : pieces) {
        f.chunks.push_back(Chunk{sha(p), whole.size(), p.size(), p.size(), api::ChunkCompression::none});
        whole += p;
    }
    f.size = whole.size();
    f.sha256 = sha(whole);
    return f;
}

inline EsManifest manifest_of(std::vector<File> files, std::string key = "u") {
    auto m = make_manifest(Unit{api::UnitKind::depot, std::move(key)}, std::move(files));
    REQUIRE(m.has_value());
    return *m;
}

inline EsManifest empty_manifest() {
    return manifest_of({});
}

// Losowy poprawny manifest: ścieżki z małego słownika (kolizje wielkości liter i wspólne katalogi), treść
// z małej puli kawałków (chunki współdzielone między plikami i wersjami), czasem flaga `keep`.
inline EsManifest random_manifest(std::mt19937_64& rng, std::size_t max_files = 12) {
    static const std::vector<std::string> dirs = {"", "bin/", "Bin/", "data/", "data/sub/", "DATA/Sub/"};
    static const std::vector<std::string> names = {"a.txt",    "A.TXT",    "b.dat", "c.pak",
                                                   "Game.exe", "game.EXE", "x.bin", "y.cfg"};
    static const std::vector<std::string> pool = {"alpha", "beta", "gamma",           "delta",
                                                  "e",     "zz",   "omega-long-piece"};
    std::uniform_int_distribution<std::size_t> nfiles(0, max_files);
    std::uniform_int_distribution<std::size_t> pick_dir(0, dirs.size() - 1);
    std::uniform_int_distribution<std::size_t> pick_name(0, names.size() - 1);
    std::uniform_int_distribution<std::size_t> pick_piece(0, pool.size() - 1);
    std::uniform_int_distribution<std::size_t> npieces(0, 3);
    std::uniform_int_distribution<int> coin(0, 9);
    std::map<std::string, File> by_fold;
    const std::size_t n = nfiles(rng);
    for (std::size_t i = 0; i < n; ++i) {
        std::string path = dirs[pick_dir(rng)] + names[pick_name(rng)];
        std::vector<std::string> pieces;
        for (std::size_t k = npieces(rng); k > 0; --k) {
            pieces.push_back(pool[pick_piece(rng)]);
        }
        std::vector<api::FileFlag> flags;
        if (coin(rng) == 0) {
            flags.push_back(api::FileFlag::keep);
        }
        auto key = fold_path(path);
        REQUIRE(key.has_value());
        by_fold.try_emplace(*key, file_of(path, pieces, flags));
    }
    std::vector<File> files;
    for (auto& [k, f] : by_fold) {
        files.push_back(std::move(f));
    }
    return manifest_of(std::move(files));
}

// Stan instalacji: fold(path) → plik. Zastosowanie planu sprawdza, że każdy chunk ma źródło.
using State = std::map<std::string, File>;

inline State state_of(const EsManifest& m) {
    State s;
    for (const File& f : m.files) {
        s.emplace(*fold_path(f.path), f);
    }
    return s;
}

inline void apply(State& state, const Plan& plan, const LocalIndex& local) {
    for (const std::string& p : plan.remove) {
        REQUIRE(state.erase(*fold_path(p)) == 1);
    }
    for (const RenameCase& r : plan.rename_case) {
        auto it = state.find(*fold_path(r.from));
        REQUIRE(it != state.end());
        it->second.path = r.to;
    }
    for (const auto* list : {&plan.add, &plan.replace}) {
        for (const FilePlan& fp : *list) {
            for (const ChunkPlan& cp : fp.chunks) {
                if (cp.local) {
                    REQUIRE(local.contains(cp.chunk.sha256));
                } else {
                    const bool listed = std::ranges::any_of(
                        plan.download_set, [&](const Download& d) { return d.sha256 == cp.chunk.sha256; });
                    REQUIRE(listed);
                }
            }
            state[*fold_path(fp.target.path)] = fp.target;
        }
    }
}

// Stan po zastosowaniu porównany z celem, z wyjątkiem plików `keep` (§7 P2).
inline bool equal_except_keep(const State& got, const EsManifest& want) {
    State expected = state_of(want);
    State actual = got;
    for (auto it = actual.begin(); it != actual.end();) {
        const auto e = expected.find(it->first);
        const bool keep_here = it->second.has_flag(api::FileFlag::keep) ||
                               (e != expected.end() && e->second.has_flag(api::FileFlag::keep));
        if (keep_here) {
            if (e != expected.end()) {
                expected.erase(e);
            }
            it = actual.erase(it);
        } else {
            ++it;
        }
    }
    std::erase_if(expected, [](const auto& kv) { return kv.second.has_flag(api::FileFlag::keep); });
    return actual == expected;
}

}  // namespace es::manifest::testing
