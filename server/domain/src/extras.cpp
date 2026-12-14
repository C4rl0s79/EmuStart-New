#include "es/srv/domain/extras.hpp"

#include <algorithm>
#include <string>

namespace es::srv::domain {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; });
    return out;
}

bool alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool has(std::string_view s, std::string_view what) {
    return s.find(what) != std::string_view::npos;
}

// Słowo `w` otoczone znakami spoza [a-z0-9].
bool has_word(std::string_view s, std::string_view w) {
    for (auto at = s.find(w); at != std::string_view::npos; at = s.find(w, at + 1)) {
        const bool left = at == 0 || !alnum(s[at - 1]);
        const bool right = at + w.size() == s.size() || !alnum(s[at + w.size()]);
        if (left && right) {
            return true;
        }
    }
    return false;
}

// `part` + opcjonalne spacje + cyfra (paczki wieloczęściowe starych wersji gry).
bool part_n(std::string_view s) {
    for (auto at = s.find("part"); at != std::string_view::npos; at = s.find("part", at + 1)) {
        auto i = at + 4;
        while (i < s.size() && s[i] == ' ') {
            ++i;
        }
        if ((at == 0 || !alnum(s[at - 1])) && i < s.size() && s[i] >= '0' && s[i] <= '9') {
            return true;
        }
    }
    return false;
}

bool game_version(std::string_view n) {
    const auto original = n.find("original");
    return part_n(n) || has_word(n, "classic") || has(n, "dos version") || has(n, "floppy version") ||
           has(n, "definitive edition)") || has_word(n, "rom") ||
           (original != std::string_view::npos && has_word(n.substr(original), "game"));
}

// Numer wersji: `1.63`, `v2.1` — ciąg cyfr od granicy słowa (albo po samodzielnym `v`), kropka, cyfra.
bool version_number(std::string_view s) {
    for (std::size_t i = 0; i < s.size(); ++i) {
        const bool digit = s[i] >= '0' && s[i] <= '9';
        const bool start = i == 0 || !alnum(s[i - 1]) || (s[i - 1] == 'v' && (i < 2 || !alnum(s[i - 2])));
        if (!digit || !start) {
            continue;
        }
        auto j = i;
        while (j < s.size() && s[j] >= '0' && s[j] <= '9') {
            ++j;
        }
        if (j + 1 < s.size() && s[j] == '.' && s[j + 1] >= '0' && s[j + 1] <= '9') {
            return true;
        }
        i = j;
    }
    return false;
}

// `część N` / `czesc N`.
bool czesc_n(std::string_view s) {
    for (const std::string_view w : {std::string_view("część"), std::string_view("czesc")}) {
        for (auto at = s.find(w); at != std::string_view::npos; at = s.find(w, at + 1)) {
            auto i = at + w.size();
            while (i < s.size() && s[i] == ' ') {
                ++i;
            }
            if (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                return true;
            }
        }
    }
    return false;
}

bool old_version(std::string_view n) {
    // Numer wersji łatki („Patch 1.1”, „Update 1.04”) to łatka, nie stara wersja gry.
    const bool patch = has(n, "patch") || has(n, "hotfix") || has_word(n, "update");
    return game_version(n) || (version_number(n) && !patch) || czesc_n(n) || has_word(n, "legacy") ||
           has(n, "next-gen") || has(n, "next gen") || has_word(n, "nextgen") || has_word(n, "original") ||
           has_word(n, "dos") || has(n, "floppy");
}

}  // namespace

api::ExtrasClass classify_extra(std::string_view name, std::string_view type) {
    const std::string n = lower(name);
    const std::string t = lower(type);
    if (game_version(n)) {
        return api::ExtrasClass::game_version;
    }
    if (has(n, "language pack") || has(n, "language patch") || has(n, "lokalizac") ||
        has(n, "localization") || has(n, "translation")) {
        return api::ExtrasClass::language_patch;
    }
    if (has(n, "patch") || has(n, "hotfix") || has_word(n, "update")) {
        return api::ExtrasClass::patch;
    }
    if (has(n, "installer") || has(n, "offline backup")) {
        return api::ExtrasClass::installer;
    }
    if (has(t, "manual") || has(t, "guide")) {
        return api::ExtrasClass::manual;
    }
    if (has(t, "audio") || has(t, "soundtrack") || has(t, "music")) {
        return api::ExtrasClass::soundtrack;
    }
    if (has(t, "wallpaper")) {
        return api::ExtrasClass::wallpaper;
    }
    if (has(t, "artwork") || has(t, "avatar") || has(t, "image")) {
        return api::ExtrasClass::artwork;
    }
    if (has(t, "video")) {
        return api::ExtrasClass::video;
    }
    if (has(t, "add-on") || has(t, "goodies")) {
        return api::ExtrasClass::goodies;
    }
    return api::ExtrasClass::other;
}

api::ExtrasDecision default_decision(std::string_view name, std::uint64_t size, std::uint64_t game_size) {
    const bool big = game_size > 0 && size >= game_size / 4;
    return big || old_version(lower(name)) ? api::ExtrasDecision::pending : api::ExtrasDecision::include;
}

bool included(api::ExtrasDecision decision) noexcept {
    return decision == api::ExtrasDecision::include || decision == api::ExtrasDecision::include_admin;
}

}  // namespace es::srv::domain
