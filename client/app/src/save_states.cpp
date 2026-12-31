#include "es/cli/app/save_states.hpp"

#include "es/cli/infra/package_files.hpp"
#include "es/common/file_ops.hpp"
#include "es/common/path.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>
#include <fstream>
#include <system_error>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;

constexpr std::size_t kTrashKept = 10;
constexpr int kTopRetroArch = 999;  // tyle miejsc ma RetroArch

std::unexpected<ClientError> fail(std::string message) {
    return std::unexpected(ClientError{ClientErrc::disk, std::move(message)});
}

struct Parts {
    std::string before;
    int number = 0;
    std::string after;
    int width = 1;
    int first = 0;
    int last = kTopRetroArch;
};

std::optional<Parts> parts_of(const std::string& name) {
    const auto digits_before = [&](std::size_t end) {
        std::size_t from = end;
        while (from > 0 && name[from - 1] >= '0' && name[from - 1] <= '9') {
            --from;
        }
        return from;
    };
    const auto value = [&](std::size_t from, std::size_t end) -> std::optional<int> {
        int n = 0;
        const auto [stop, bad] = std::from_chars(name.data() + from, name.data() + end, n);
        return from == end                                       ? std::optional(0)
               : bad == std::errc{} && stop == name.data() + end ? std::optional(n)
                                                                 : std::nullopt;
    };
    if (const std::size_t from = digits_before(name.size()); name.substr(0, from).ends_with(".state")) {
        const auto n = value(from, name.size());
        return n ? std::optional(Parts{name.substr(0, from), *n, {}, 1, 0, kTopRetroArch}) : std::nullopt;
    }
    // PCSX2 i DuckStation: 10 miejsc na grę.
    struct Format {
        std::string_view ext;
        char mark;
        int width;
    };
    for (const auto& [ext, mark, width] : {Format{".p2s", '.', 2}, Format{".sav", '_', 1}}) {
        if (!name.ends_with(ext)) {
            continue;
        }
        const std::size_t end = name.size() - ext.size();
        const std::size_t from = digits_before(end);
        const auto n = value(from, end);
        if (from != end && from != 0 && name[from - 1] == mark && n) {
            return Parts{name.substr(0, from), *n, std::string(ext), width, 1, 10};
        }
    }
    return std::nullopt;
}

std::string named(const Parts& p, int number) {
    // RetroArch: numer 0 to nazwa bez cyfr.
    return p.after.empty() && number == 0 ? p.before
                                          : p.before + std::format("{:0{}}", number, p.width) + p.after;
}

fs::path picture_of(fs::path state) {
    state += ".png";
    return state;
}

std::set<std::string> used_names(const fs::path& dir) {
    std::set<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        out.insert(folded_name(common::utf8_of(it->path().filename())));
    }
    return out;
}

bool has_state(const fs::path& dir, const std::string& name) {
    return std::ranges::contains(list_states(dir), name, &SavedState::name);
}

// Stan z miniaturą pod nową nazwą; cel nie istnieje. Miniatura jest dodatkiem, jej brak nie jest błędem.
ClientResult<void> put(const fs::path& from, const fs::path& to, bool move) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    if (!ec && fs::exists(to, ec)) {
        return fail("ten numer jest zajęty");
    }
    if (!ec) {
        // Kopia obok i zmiana nazwy: przerwanie nie zostawia połowy stanu.
        fs::path part = to;
        part += ".part";
        if (move) {
            fs::rename(from, to, ec);
        } else {
            fs::copy_file(from, part, fs::copy_options::overwrite_existing, ec);
            if (!ec) {
                fs::rename(part, to, ec);
            }
        }
    }
    if (ec) {
        return fail("zapis gry: " + ec.message());
    }
    std::error_code picture;
    if (move) {
        fs::rename(picture_of(from), picture_of(to), picture);
    } else {
        fs::copy_file(picture_of(from), picture_of(to), fs::copy_options::overwrite_existing, picture);
    }
    return {};
}

std::unexpected<ClientError> gone() {
    return fail("tego zapisu już nie ma");
}

}  // namespace

std::int64_t file_time(const fs::path& file) {
    const auto stamp = common::file_stamp(file);
    return stamp ? std::max<std::int64_t>(
                       0, (static_cast<std::int64_t>(stamp->ticks) - common::kTicksTo1970) / 10'000)
                 : 0;
}

std::string folded_name(std::string_view name) {
    std::wstring w = common::path_of(std::string(name)).wstring();
    return common::utf8_of(fs::path(common::lower_case(std::move(w))));
}

std::optional<int> state_number(const std::string& name) {
    const auto p = parts_of(name);
    return p ? std::optional(p->number) : std::nullopt;
}

std::optional<std::string> state_with_number(const std::string& name, int number) {
    const auto p = parts_of(name);
    return p && number >= p->first && number <= p->last ? std::optional(named(*p, number)) : std::nullopt;
}

std::optional<std::string> free_state_name(const std::string& name, const std::set<std::string>& used) {
    const auto p = parts_of(name);
    if (!p) {
        return std::nullopt;
    }
    int from = p->first;
    if (p->after.empty()) {
        const std::string before = folded_name(p->before);
        for (const std::string& other : used) {
            const auto o = parts_of(other);
            if (o && o->after.empty() && o->before == before) {
                from = std::max(from, o->number + 1);
            }
        }
        from = std::max(from, 1);
    }
    for (int n = from; n <= p->last; ++n) {
        std::string next = named(*p, n);
        if (!used.contains(folded_name(next))) {
            return next;
        }
    }
    return std::nullopt;
}

std::string picture_bytes(const fs::path& picture) {
    constexpr std::uintmax_t kMaxPicture = std::uintmax_t{16} << 20U;  // tyle przyjmuje es-imgdec
    constexpr std::uintmax_t kMaxState = std::uintmax_t{256} << 20U;
    constexpr std::uintmax_t kDuckStationHead = std::uintmax_t{4} << 20U;  // obraz jest przed danymi stanu
    const std::string name = folded_name(common::utf8_of(picture.filename()));
    const bool ps2 = name.ends_with(".p2s");
    // Rozmiar przez strumień: `fs::file_size` daje fałszywy alarm analizatora clang-tidy w MSVC.
    std::ifstream in(picture, std::ios::binary | std::ios::ate);
    const std::streamoff end = in ? static_cast<std::streamoff>(in.tellg()) : 0;
    std::uintmax_t size = end > 0 ? static_cast<std::uintmax_t>(end) : 0;
    if (name.ends_with(".sav")) {
        size = std::min(size, kDuckStationHead);
    }
    if (size == 0 || size > (ps2 ? kMaxState : kMaxPicture)) {
        return {};
    }
    in.seekg(0);
    std::string out(static_cast<std::size_t>(size), '\0');
    if (!in.read(out.data(), static_cast<std::streamsize>(size))) {
        return {};
    }
    if (ps2) {
        // Zrzut leży w ZIP-ie bez kompresji, więc wystarczy początek PNG; resztę sprawdza es-imgdec.
        const std::size_t at = out.find("\x89PNG\r\n\x1a\n");
        out = at == std::string::npos ? std::string() : out.substr(at, kMaxPicture);
    }
    return out;
}

std::vector<SavedState> list_states(const fs::path& dir) {
    std::vector<SavedState> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::string name = common::utf8_of(it->path().filename());
        const bool state = name.ends_with(".p2s") || name.ends_with(".sav") ||
                           name.ends_with(".state.auto") || (state_number(name) && !name.ends_with(".png"));
        if (!state || !it->is_regular_file(ec)) {
            continue;
        }
        fs::path picture = picture_of(it->path());
        std::error_code none;
        if (!fs::exists(picture, none)) {
            picture = name.ends_with(".p2s") || name.ends_with(".sav") ? it->path() : fs::path();
        }
        const auto number = state_number(name);
        out.push_back({std::move(name), number, file_time(it->path()), std::move(picture)});
    }
    std::ranges::sort(out, [](const SavedState& a, const SavedState& b) {
        return a.at != b.at ? a.at > b.at : a.name < b.name;
    });
    return out;
}

namespace {

bool dolphin_state(std::string_view name) {
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    return name.size() > 4 && name.substr(name.size() - 4, 2) == ".s" && digit(name[name.size() - 2]) &&
           digit(name.back());
}

fs::path resume_mark(const fs::path& saves) {
    return saves / "wznowienie.txt";
}

}  // namespace

std::optional<DolphinState> newest_dolphin_state(const fs::path& dir) {
    std::optional<DolphinState> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::string name = common::utf8_of(it->path().filename());
        if (!dolphin_state(name) || !it->is_regular_file(ec)) {
            continue;
        }
        const std::int64_t at = file_time(it->path());
        if (!out || at > out->at) {
            out = DolphinState{std::move(name), at, infra::size_of(it->path()).value_or(0)};
        }
    }
    return out;
}

std::optional<std::string> resume_state(const fs::path& saves) {
    std::ifstream in(resume_mark(saves), std::ios::binary);
    std::string name;
    if (!in || !std::getline(in, name) || !dolphin_state(name)) {
        return std::nullopt;
    }
    std::error_code ec;
    for (fs::directory_iterator it(saves / "states", ec), end; !ec && it != end; it.increment(ec)) {
        if (common::utf8_of(it->path().filename()) == name && it->is_regular_file(ec)) {
            return name;
        }
    }
    return std::nullopt;
}

ClientResult<void> set_resume_state(const fs::path& saves, const std::string& name) {
    std::error_code ec;
    if (name.empty()) {
        fs::remove(resume_mark(saves), ec);
        return ec ? fail("znak wznowienia gry: " + ec.message()) : ClientResult<void>{};
    }
    std::ofstream out(resume_mark(saves), std::ios::binary | std::ios::trunc);
    out << name;
    out.close();
    return out ? ClientResult<void>{} : fail("znak wznowienia gry");
}

std::vector<int> free_state_numbers(const fs::path& dir, const std::string& name) {
    const auto p = parts_of(name);
    std::vector<int> out;
    if (!p) {
        return out;
    }
    const auto used = used_names(dir);
    for (int n = p->first; n <= p->last && out.size() < 10; ++n) {
        if (!used.contains(folded_name(named(*p, n)))) {
            out.push_back(n);
        }
    }
    return out;
}

ClientResult<void> renumber_state(const fs::path& dir, const std::string& name, int number) {
    const auto next = state_with_number(name, number);
    if (!has_state(dir, name)) {
        return gone();
    }
    if (!next) {
        return fail("ten emulator nie ma takiego numeru");
    }
    return put(dir / common::path_of(name), dir / common::path_of(*next), true);
}

ClientResult<void> copy_state(const fs::path& dir, const std::string& name, const fs::path& to, bool move) {
    if (!has_state(dir, name)) {
        return gone();
    }
    const auto used = used_names(to);
    // W innym slocie numer zostaje, jeśli jest wolny.
    const auto next = used.contains(folded_name(name)) ? free_state_name(name, used) : std::optional(name);
    if (!next) {
        return fail("nie ma wolnego numeru");
    }
    return put(dir / common::path_of(name), to / common::path_of(*next), move);
}

ClientResult<void> trash_state(const fs::path& dir, const std::string& name, const fs::path& trash) {
    if (!has_state(dir, name)) {
        return gone();
    }
    const std::string at = std::format(
        "{:%Y%m%d-%H%M%S}", std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()));
    const fs::path here = trash / at;
    if (auto r = put(dir / common::path_of(name), here / common::path_of(name), true); !r) {
        return r;
    }
    std::vector<fs::path> old;
    std::error_code ec;
    for (fs::directory_iterator it(trash, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path() != here) {
            old.push_back(it->path());
        }
    }
    std::ranges::sort(old);
    for (std::size_t i = 0; i + kTrashKept <= old.size(); ++i) {
        fs::remove_all(old[i], ec);
    }
    return {};
}

std::vector<SavedState> list_trash(const fs::path& trash) {
    std::vector<fs::path> days;
    std::error_code ec;
    for (fs::directory_iterator it(trash, ec), end; !ec && it != end; it.increment(ec)) {
        days.push_back(it->path());
    }
    std::ranges::sort(days, std::greater{});
    std::vector<SavedState> out;
    for (const fs::path& day : days) {
        for (SavedState& s : list_states(day)) {
            s.name = common::utf8_of(day.filename()) + "/" + s.name;
            out.push_back(std::move(s));
        }
    }
    return out;
}

ClientResult<void> restore_state(const fs::path& trash, const std::string& name, const fs::path& dir) {
    if (!std::ranges::contains(list_trash(trash), name, &SavedState::name)) {
        return gone();
    }
    const auto slash = name.find('/');
    const fs::path day = trash / common::path_of(name.substr(0, slash));
    const fs::path file = common::path_of(name.substr(slash + 1));
    std::error_code ec;
    if (!state_number(name.substr(slash + 1)) && fs::exists(dir / file, ec)) {
        // Autozapis jest jeden: obecny zamienia się miejscem z tym z kosza.
        const fs::path aside = day / "obecny" / file;
        if (auto r = put(dir / file, aside, true); !r) {
            return r;
        }
        if (auto r = put(day / file, dir / file, true); !r) {
            [[maybe_unused]] const auto back = put(aside, dir / file, true);
            return r;
        }
        return put(aside, day / file, true);
    }
    if (auto r = copy_state(day, name.substr(slash + 1), dir, true); !r) {
        return r;
    }
    fs::remove_all(day, ec);
    return {};
}

void promote_zero_p2s_states(const fs::path& dir) {
    std::error_code ec;
    std::vector<fs::path> zeros;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) {
            continue;
        }
        const std::string name = common::utf8_of(it->path().filename());
        if (folded_name(name).ends_with(".00.p2s")) {
            zeros.push_back(it->path());
        }
    }
    if (zeros.empty()) {
        return;
    }
    std::ranges::sort(zeros);
    auto used = used_names(dir);
    for (const fs::path& from : zeros) {
        const std::string name = common::utf8_of(from.filename());
        const std::string prefix = name.substr(0, name.size() - 7);
        for (int n = 1; n <= 10; ++n) {
            const std::string cand = std::format("{}.{:02d}.p2s", prefix, n);
            if (!used.contains(folded_name(cand))) {
                if (put(from, dir / common::path_of(cand), true)) {
                    used.insert(folded_name(cand));
                }
                break;
            }
        }
    }
}

}  // namespace es::cli::app
