#include "es/manifest/plan.hpp"

#include "es/manifest/canonical.hpp"

#include <boost/json/array.hpp>
#include <boost/json/object.hpp>

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace es::manifest {

namespace json = boost::json;

namespace {

std::string ascii_lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool contains_ci(const std::vector<std::string>& haystack, std::string_view needle) {
    const std::string n = ascii_lower(needle);
    return std::ranges::any_of(haystack, [&](const std::string& h) { return ascii_lower(h) == n; });
}

bool same_content(const File& a, const File& b) noexcept {
    return a.sha256 == b.sha256 && a.size == b.size && a.flags == b.flags;
}

// Klucz porządku product_id DLC: najpierw długość, potem cyfry (liczby bez wiodących zer).
std::pair<std::size_t, std::string> numeric_key(const std::string& id) {
    return {id.size(), id};
}

std::string hex_of(const Digest& d) {
    static constexpr std::string_view kHex = "0123456789abcdef";
    std::string out;
    out.reserve(d.size() * 2);
    for (const std::uint8_t b : d) {
        out.push_back(kHex[b >> 4U]);
        out.push_back(kHex[b & 0x0FU]);
    }
    return out;
}

std::string fold_checked(std::string_view path) {
    auto folded = fold_path(path);
    if (!folded) {  // niemożliwe dla zwalidowanego manifestu
        throw std::logic_error("es_manifest: ścieżka bez fold w zwalidowanym manifeście");
    }
    return std::move(*folded);
}

}  // namespace

std::string base_product(const EsIndex& index) {
    if (index.package_kind == api::PackageKind::gog_game && index.package_id.starts_with("gog:")) {
        return index.package_id.substr(4);
    }
    return {};
}

std::vector<IndexUnit> select_units(const EsIndex& index, const Selection& selection) {
    const std::string base = base_product(index);
    std::vector<IndexUnit> out;
    for (const IndexUnit& u : index.units) {
        if (u.os && *u.os != "windows") {
            continue;
        }
        if (!u.languages.empty() && std::ranges::none_of(u.languages, [&](const std::string& l) {
                return contains_ci(selection.languages, l);
            })) {
            continue;
        }
        const bool dlc = u.product_id && !base.empty() && *u.product_id != base;
        if (dlc && std::ranges::find(selection.dlcs, *u.product_id) == selection.dlcs.end()) {
            continue;
        }
        out.push_back(u);
    }
    return out;  // index.units są posortowane po key
}

MResult<EsManifest> merge_units(const EsIndex& index, const Selection& selection,
                                const std::vector<std::pair<IndexUnit, EsManifest>>& units) {
    const std::string base = base_product(index);
    // Ranga DLC: rosnąco po product_id liczbowo.
    std::vector<std::string> dlc_ids;
    for (const auto& [u, m] : units) {
        if (u.product_id && !base.empty() && *u.product_id != base) {
            dlc_ids.push_back(*u.product_id);
        }
    }
    std::ranges::sort(dlc_ids, {}, numeric_key);
    dlc_ids.erase(std::ranges::unique(dlc_ids).begin(), dlc_ids.end());

    // Język w obrębie produktu (gry albo jednego DLC): bez języka 0 < języki dodatkowe w kolejności wyboru
    // (wcześniejszy wyżej) < język główny. GOG ma osobny depot DLC na każdy język, z innym
    // `goggame-<id>.info`.
    const std::size_t n = selection.languages.size();
    const auto language_rank = [&](const IndexUnit& u) -> std::size_t {
        if (u.languages.empty()) {
            return 0;
        }
        if (contains_ci(u.languages, selection.primary_language)) {
            return n + 1;
        }
        std::size_t best = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (contains_ci(u.languages, selection.languages[i])) {
                best = std::max(best, n - i);
            }
        }
        return best;
    };
    const auto priority = [&](const IndexUnit& u) -> std::size_t {
        const std::size_t lang = language_rank(u);
        if (u.product_id && !base.empty() && *u.product_id != base) {
            const auto rank =
                static_cast<std::size_t>(std::ranges::find(dlc_ids, *u.product_id) - dlc_ids.begin());
            return ((1 + rank) * (n + 2)) + lang;
        }
        return lang;
    };

    // Deterministycznie: jednostki w kolejności klucza.
    std::vector<const std::pair<IndexUnit, EsManifest>*> ordered;
    ordered.reserve(units.size());
    for (const auto& entry : units) {
        ordered.push_back(&entry);
    }
    std::ranges::sort(ordered, {}, [](const auto* e) { return e->first.key; });

    struct Winner {
        std::size_t priority;
        const File* file;
    };
    std::map<std::string, Winner> chosen;
    for (const auto* entry : ordered) {
        const std::size_t p = priority(entry->first);
        for (const File& f : entry->second.files) {
            const std::string key = fold_checked(f.path);
            auto [it, inserted] = chosen.try_emplace(key, Winner{p, &f});
            if (inserted) {
                continue;
            }
            Winner& w = it->second;
            if (p > w.priority) {
                w = Winner{p, &f};
            } else if (p == w.priority && !same_content(*w.file, f)) {
                return fail(ManifestErrc::ambiguous_path,
                            "ta sama ścieżka z różną treścią przy równym priorytecie: " + f.path);
            }
        }
    }
    std::vector<File> files;
    files.reserve(chosen.size());
    for (const auto& [key, w] : chosen) {
        files.push_back(*w.file);
    }
    return make_manifest(Unit{api::UnitKind::files, "install"}, std::move(files));
}

bool languages_exclusive(const std::vector<std::pair<IndexUnit, EsManifest>>& units) {
    struct Seen {
        std::string language;
        const File* file;
    };
    std::map<std::string, Seen> seen;
    for (const auto& [u, m] : units) {
        if (u.languages.size() != 1) {
            continue;
        }
        const std::string language = ascii_lower(u.languages.front());
        for (const File& f : m.files) {
            const std::string key = fold_checked(f.path);
            if (key.starts_with("goggame-")) {
                continue;
            }
            auto [it, inserted] = seen.try_emplace(key, Seen{language, &f});
            if (!inserted && it->second.language != language && !same_content(*it->second.file, f)) {
                return true;
            }
        }
    }
    return false;
}

LocalIndex local_index_of(const EsManifest& m) {
    LocalIndex out;
    for (const File& f : m.files) {
        for (const Chunk& c : f.chunks) {
            out.try_emplace(c.sha256, LocalSource{f.path, c.offset});
        }
    }
    return out;
}

Plan diff(const EsManifest& old_manifest, const EsManifest& new_manifest, const LocalIndex* local) {
    const LocalIndex from_old = local == nullptr ? local_index_of(old_manifest) : LocalIndex{};
    const LocalIndex& have = local == nullptr ? from_old : *local;

    std::map<std::string, const File*> old_files;
    for (const File& f : old_manifest.files) {
        old_files.emplace(fold_checked(f.path), &f);
    }
    std::map<std::string, const File*> new_files;
    for (const File& f : new_manifest.files) {
        new_files.emplace(fold_checked(f.path), &f);
    }

    Plan plan;
    std::map<Digest, std::uint64_t> downloads;
    const auto plan_file = [&](const File& target) {
        FilePlan fp;
        fp.target = target;
        for (const Chunk& c : target.chunks) {
            ChunkPlan cp{c, std::nullopt};
            if (const auto it = have.find(c.sha256); it != have.end()) {
                cp.local = it->second;
                plan.reuse_bytes += c.size;
            } else {
                downloads.try_emplace(c.sha256, c.csize);
            }
            fp.chunks.push_back(std::move(cp));
        }
        return fp;
    };

    for (const auto& [key, nf] : new_files) {
        const auto it = old_files.find(key);
        if (it == old_files.end()) {
            plan.add.push_back(plan_file(*nf));
            continue;
        }
        const File& of = *it->second;
        if (same_content(of, *nf)) {
            if (of.path != nf->path) {
                plan.rename_case.push_back(RenameCase{of.path, nf->path});
            }
            continue;
        }
        if (nf->has_flag(api::FileFlag::keep)) {
            continue;  // plik użytkownika istnieje lokalnie: nie nadpisujemy
        }
        plan.replace.push_back(plan_file(*nf));
    }
    for (const auto& [key, of] : old_files) {
        if (!new_files.contains(key) && !of->has_flag(api::FileFlag::keep)) {
            plan.remove.push_back(of->path);
        }
    }
    for (const auto& [sha, csize] : downloads) {
        plan.download_set.push_back(Download{sha, csize});
        plan.download_bytes += csize;
    }
    return plan;
}

std::string serialize(const Plan& plan) {
    const auto file_plans = [](const std::vector<FilePlan>& list) {
        json::array out;
        for (const FilePlan& fp : list) {
            json::array chunks;
            for (const ChunkPlan& cp : fp.chunks) {
                json::object c{{"comp", api::to_string(cp.chunk.comp)},
                               {"csize", cp.chunk.csize},
                               {"offset", cp.chunk.offset},
                               {"sha256", hex_of(cp.chunk.sha256)},
                               {"size", cp.chunk.size}};
                if (cp.local) {
                    c["local"] = json::object{{"offset", cp.local->offset}, {"path", cp.local->path}};
                }
                chunks.push_back(std::move(c));
            }
            json::object f{{"chunks", std::move(chunks)},
                           {"path", fp.target.path},
                           {"sha256", hex_of(fp.target.sha256)},
                           {"size", fp.target.size}};
            if (!fp.target.flags.empty()) {
                json::array flags;
                for (const api::FileFlag flag : fp.target.flags) {
                    flags.push_back(json::value(api::to_string(flag)));
                }
                f["flags"] = std::move(flags);
            }
            out.push_back(std::move(f));
        }
        return out;
    };
    json::array renames;
    for (const RenameCase& r : plan.rename_case) {
        // sql-lint-allow: klucze JSON planu (from, to), nie SQL
        renames.push_back(json::object{{"from", r.from}, {"to", r.to}});
    }
    json::array removes;
    for (const std::string& p : plan.remove) {
        removes.push_back(json::value(p));
    }
    json::array downloads;
    for (const Download& d : plan.download_set) {
        downloads.push_back(json::object{{"csize", d.csize}, {"sha256", hex_of(d.sha256)}});
    }
    const json::object doc{{"add", file_plans(plan.add)},          {"download_bytes", plan.download_bytes},
                           {"download_set", std::move(downloads)}, {"remove", std::move(removes)},
                           {"rename_case", std::move(renames)},    {"replace", file_plans(plan.replace)},
                           {"reuse_bytes", plan.reuse_bytes}};
    auto bytes = to_canonical(doc);
    if (!bytes) {
        throw std::logic_error("es_manifest: plan spoza postaci kanonicznej: " + bytes.error().detail);
    }
    return std::move(*bytes);
}

}  // namespace es::manifest
