#include "es/cli/app/device_folders.hpp"

#include "es/common/error_text.hpp"
#include "es/common/file_ops.hpp"
#include "es/common/path.hpp"
#include "es/storage/atomic_file.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace es::cli::app {

namespace fs = std::filesystem;

namespace {

std::string lower(std::string s) {
    std::ranges::transform(
        s, s.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return s;
}

std::string name_of(const fs::path& p) {
    return common::utf8_of(p.filename());
}

std::vector<fs::path> dirs_in(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::error_code type;
        if (it->is_directory(type) && !it->is_symlink(type) && !name_of(it->path()).starts_with('.')) {
            out.push_back(it->path());
        }
    }
    std::ranges::sort(out, {}, [](const fs::path& p) { return lower(name_of(p)); });
    return out;
}

bool named_ps2(const fs::path& p) {
    return std::ranges::any_of(
        p, [](const fs::path& part) { return lower(common::utf8_of(part)).contains("armsx2"); });
}

// Dowiązanie w środku wskazanego folderu wyprowadziłoby zapis poza niego.
bool linked_below(fs::path dir, const fs::path& root) {
    for (; dir != root && dir.has_relative_path(); dir = dir.parent_path()) {
        if (common::is_link(dir)) {
            return true;
        }
    }
    return false;
}

fs::path find_cards(const fs::path& dir, const fs::path& skip, int depth) {
    for (const fs::path& sub : dirs_in(dir)) {
        if ((depth == 0 && name_of(sub) == "Android") || sub == skip) {
            continue;
        }
        if (lower(name_of(sub)) == "memcards" && named_ps2(dir)) {
            return dir;
        }
        if (depth < 3) {
            if (fs::path found = find_cards(sub, skip, depth + 1); !found.empty()) {
                return found;
            }
        }
    }
    return {};
}

}  // namespace

FolderList list_folders(const std::vector<fs::path>& roots, const fs::path& path) {
    const fs::path dir = path.lexically_normal();
    FolderList out;
    for (const fs::path& root : roots) {
        const fs::path rel = dir.lexically_relative(root);
        if (rel.empty() || *rel.begin() == "..") {
            continue;
        }
        out.path = common::utf8_of(dir);
        out.parent = dir == root ? std::string() : common::utf8_of(dir.parent_path());
        for (const fs::path& sub : dirs_in(dir)) {
            if (dir != root || name_of(sub) != "Android") {
                out.folders.push_back(common::utf8_of(sub));
            }
        }
        return out;
    }
    for (const fs::path& root : roots) {
        out.folders.push_back(common::utf8_of(root));
    }
    return out;
}

fs::path find_ps2_dir(const fs::path& storage, const fs::path& skip) {
    return storage.empty() ? fs::path() : find_cards(storage, skip, 0);
}

ClientResult<std::size_t> add_missing_files(const fs::path& from, const fs::path& to,
                                            const std::function<bool()>& stop) {
    std::size_t added = 0;
    std::error_code ec;
    const auto failed = [&] {
        return std::unexpected(
            ClientError{ClientErrc::disk,
                        "Nie udało się dopisać plików BIOS do folderu RetroArch. Sprawdź ten folder w "
                        "Ustawieniach, w dziale „Miejsce na gry”: " +
                            common::error_text(ec)});
    };
    if (!fs::is_directory(from, ec)) {
        return added;
    }
    for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
        if (stop && stop()) {
            return std::unexpected(ClientError{ClientErrc::cancelled, "anulowano"});
        }
        std::error_code type;
        if (!it->is_regular_file(type) || name_of(it->path()).contains(".es-")) {
            continue;
        }
        const fs::path target = to / it->path().lexically_relative(from);
        if (fs::exists(fs::symlink_status(target, type))) {
            continue;  // plik gracza zostaje, nawet inny
        }
        fs::path part = target;
        part += ".es-part";
        fs::create_directories(target.parent_path(), ec);
        if (!ec && linked_below(target.parent_path(), to)) {
            ec = std::make_error_code(std::errc::too_many_symbolic_link_levels);  // dowiązanie poza folder
        }
        if (!ec) {
            fs::remove(part, type);  // reszta po przerwaniu albo dowiązanie: nigdy nie piszemy przez nie
            fs::copy_file(it->path(), part, ec);
        }
        if (!ec &&
            !storage::flush_file(part)) {  // inaczej zanik zasilania zostawia pusty plik pod dobrą nazwą
            ec = std::make_error_code(std::errc::io_error);
        }
        if (!ec) {
            if (fs::exists(fs::symlink_status(target, type))) {
                fs::remove(part, type);
                continue;
            }
            fs::rename(part, target, ec);
        }
        if (ec) {
            fs::remove(part, type);
            return failed();
        }
        ++added;
    }
    if (ec) {
        return failed();
    }
    return added;
}

}  // namespace es::cli::app
