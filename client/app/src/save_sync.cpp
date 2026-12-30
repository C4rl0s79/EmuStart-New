#include "es/cli/app/save_sync.hpp"

#include "db_write.hpp"

#include "es/cli/app/emu_session.hpp"
#include "es/cli/app/save_swap.hpp"
#include "es/common/file_ops.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"
#include "es/storage/atomic_file.hpp"

#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <format>
#include <fstream>
#include <mutex>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace bhttp = boost::beast::http;
using Files = std::vector<api::SaveFile>;

constexpr const char* kBackups = ".kopie";
constexpr const char* kIncoming = ".pobierane";
constexpr std::size_t kBackupsKept = 5;

// Okno „Zapisy” i wysyłanie zaległości działają w różnych wątkach na tych samych folderach.
std::recursive_mutex exchange_mu;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

bool same(const api::SaveFile& a, const api::SaveFile& b) {
    return a.size == b.size && a.chunks == b.chunks;
}

const api::SaveFile* find(const Files& files, std::string_view name) {
    const auto it = std::ranges::find(files, name, &api::SaveFile::name);
    return it != files.end() ? &*it : nullptr;
}

bool same_set(const Files& a, const Files& b) {
    return a.size() == b.size() && std::ranges::all_of(a, [&](const api::SaveFile& f) {
               const auto* other = find(b, f.name);
               return other != nullptr && same(f, *other);
           });
}

// Pliki systemowe WHDLoad i kopie BIOS-ów: rdzeń zakłada je od nowa, zapisy gier są w `WHDSaves`.
bool whdload_system(std::string_view folded) {
    return folded.starts_with("whdload/");
}

// Czego paczka nie obejmuje, w obie strony: stany mają własną, a `.przed-gra` to straż numerów. Katalog
// podaje się z `/` na końcu.
bool outside(std::string_view name, api::SaveKind kind) {
    const std::string f = folded_name(name);
    return (kind == api::SaveKind::saves && (f == "states" || f.starts_with("states/"))) ||
           whdload_system(f) || (f.starts_with('.') && f.contains('/'));
}

// Katalog-znak w `states`: pomijany jak każdy ukryty, znika po wymianie z serwerem.
fs::path emptied_mark(const fs::path& states) {
    return states / ".oprozniony";
}

// Lista plików z serwera; paczki sprzed 6c-3b mają w sobie pliki systemowe WHDLoad.
api::ParseResult<api::SaveFiles> server_files(std::string_view body) {
    auto out = api::parse_save_files(body);
    if (out) {
        std::erase_if(out->files, [](const api::SaveFile& f) { return whdload_system(folded_name(f.name)); });
    }
    return out;
}

// Dowiązanie symboliczne albo junction: za nim są cudze pliki.
bool linked(const fs::path& path) {
    return common::is_link(path);
}

// Nazwy, które Windows zapisze jako osobne pliki tej paczki: bez urządzeń (`NUL`) i bez różnic samą
// wielkością liter.
bool writable_names(const Files& files, api::SaveKind kind) {
    std::set<std::string> seen;
    return std::ranges::all_of(files, [&](const api::SaveFile& f) {
        const auto rel = common::safe_rel(f.name);
        return rel && *rel == f.name && !outside(f.name, kind) && seen.insert(folded_name(f.name)).second;
    });
}

struct Stamp {
    std::int64_t size = 0;
    std::int64_t mtime = 0;  // UTC ms
};

std::optional<Stamp> stamp_of(const fs::path& file) {
    const auto stamp = common::file_stamp(file);
    if (!stamp) {
        return std::nullopt;
    }
    const std::int64_t since_1970 = static_cast<std::int64_t>(stamp->ticks) - common::kTicksTo1970;
    return Stamp{static_cast<std::int64_t>(stamp->size), std::max<std::int64_t>(0, since_1970 / 10'000)};
}

bool set_mtime(const fs::path& file, std::int64_t ms) {
    return common::set_file_ticks(file, static_cast<std::uint64_t>(ms * 10'000 + common::kTicksTo1970));
}

ClientResult<std::vector<std::string>> chunks_of(const fs::path& file, std::int64_t size) {
    std::ifstream in(file, std::ios::binary);
    std::vector<std::string> out;
    std::string piece;
    for (std::int64_t at = 0; at < size; at += api::kSaveChunk) {
        piece.resize(static_cast<std::size_t>(std::min(api::kSaveChunk, size - at)));
        if (!in.read(piece.data(), static_cast<std::streamsize>(piece.size()))) {
            return fail(ClientErrc::disk, "odczyt zapisu gry: " + common::utf8_of(file.filename()));
        }
        out.push_back(crypto::to_hex(crypto::sha256(piece)));
    }
    return out;
}

constexpr const char* kSlots = ".sloty";
constexpr const char* kTrash = ".kosz";

std::string slot_name(int slot) {
    return "slot" + std::to_string(slot);
}

std::string utc_stamp() {
    return std::format("{:%Y%m%d-%H%M%S}",
                       std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now()));
}

std::string count_of(std::size_t done, std::size_t all) {
    return " (" + std::to_string(done) + " z " + std::to_string(all) + ")";
}

}  // namespace

fs::path SaveSync::account_dir(const fs::path& root, const std::string& account, int slot) {
    const fs::path home = root / "saves" / common::path_of(account);
    return slot == 1 ? home : home / kSlots / std::to_string(slot);
}

struct SaveSync::Bundle {
    fs::path account_dir;
    fs::path dir;
    SaveGame game;
    api::SaveBundleKey key;

    [[nodiscard]] fs::path backups() const {
        const fs::path all =
            account_dir / kBackups / game.family / common::path_of(game.core) / common::path_of(game.key);
        return game.slot == 1 ? all : all / slot_name(game.slot);
    }
};

std::vector<SavePick> merge_states(const Files& base, const Files& mine, const Files& server) {
    const auto picture_of_state = [](const Files& side, const std::string& name) {
        return name.ends_with(".png") && find(side, name.substr(0, name.size() - 4)) != nullptr;
    };
    std::set<std::string> names;
    std::set<std::string> used;
    for (const Files* side : {&mine, &server}) {
        for (const api::SaveFile& f : *side) {
            used.insert(folded_name(f.name));
            if (!picture_of_state(*side, f.name)) {
                names.insert(f.name);
            }
        }
    }
    std::vector<SavePick> out;
    const auto take = [&](const std::string& name, bool from_mine, const std::string& source) {
        out.push_back({name, from_mine, source});
        if (find(from_mine ? mine : server, source + ".png") != nullptr) {
            out.push_back({name + ".png", from_mine, source + ".png"});
        }
    };
    for (const std::string& name : names) {
        const auto* m = find(mine, name);
        const auto* s = find(server, name);
        const auto* b = find(base, name);
        // Miniatura po jednej stronie, a po drugiej zwykły plik o tej nazwie: bierze ją jej stan.
        if ((m != nullptr && picture_of_state(mine, name)) ||
            (s != nullptr && picture_of_state(server, name))) {
            continue;
        }
        if (m == nullptr || s == nullptr) {
            const auto* only = m != nullptr ? m : s;
            if (b == nullptr ||
                !same(*only, *b)) {  // niezmieniony od wspólnej wersji = usunięty po drugiej stronie
                take(name, m != nullptr, name);
            }
            continue;
        }
        if (same(*m, *s) || (b != nullptr && same(*s, *b))) {
            take(name, true, name);
            continue;
        }
        if (b != nullptr && same(*m, *b)) {
            take(name, false, name);
            continue;
        }
        const bool mine_newer = m->mtime >= s->mtime;
        take(name, mine_newer, name);
        if (const auto next = free_state_name(name, used)) {
            used.insert(folded_name(*next));
            take(*next, !mine_newer, name);
        }  // inaczej starszy zostaje w kopii na dysku albo w historii serwera
    }
    return out;
}

bool flush_file(const fs::path& file) {
    return storage::flush_file(file);
}

bool copy_mtime(const fs::path& from, const fs::path& to) {
    const auto stamp = stamp_of(from);
    return stamp && set_mtime(to, stamp->mtime);
}

bool SaveSync::synced(const std::string& family) {
    return supported(family) || has_shared_saves(family) || family == "gog" || family == "mgba" ||
           family == "melonds" || family == "ares" || family == "snes9x";
}

fs::path SaveSync::dir_of(const fs::path& root, const SaveGame& game) {
    return account_dir(root, game.account, game.slot) / game.family / common::path_of(game.core) /
           common::path_of(game.key);
}

ClientResult<std::optional<SaveSync::Base>> SaveSync::base_of(const Bundle& b) {
    auto s = db_->prepare(
        "SELECT version, files_json FROM save_sync "
        "WHERE account=?1 AND game=?2 AND family=?3 AND core=?4 AND slot=?5 AND kind=?6");
    if (!s || !s->bind_text(1, b.game.account) || !s->bind_text(2, b.game.key) ||
        !s->bind_text(3, b.key.family) || !s->bind_text(4, b.key.core) || !s->bind_int(5, b.key.slot) ||
        !s->bind_text(6, api::to_string(b.key.kind))) {
        return fail(ClientErrc::storage, "spis zapisów gry");
    }
    const auto row = s->step();
    if (!row) {
        return fail(ClientErrc::storage, "spis zapisów gry: " + row.error().message);
    }
    if (!*row) {
        return std::nullopt;
    }
    auto files = api::parse_save_files(s->column_text(1));
    if (!files) {
        return std::nullopt;  // nieczytelny wpis = pierwsza wymiana, nic nie ginie
    }
    return Base{s->column_int(0), std::move(files->files)};
}

ClientResult<void> SaveSync::remember(const Bundle& b, std::int64_t version, const Files& files) {
    const auto r = detail::write_row(
        *db_,
        "INSERT INTO save_sync(account, game, family, core, slot, kind, version, files_json) "
        "VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8) ON CONFLICT(account, game, family, core, slot, kind) "
        "DO UPDATE SET version=excluded.version, files_json=excluded.files_json",
        [&](detail::Bind& s) {
            s.text(b.game.account).text(b.game.key).text(b.key.family).text(b.key.core).num(b.key.slot);
            s.text(api::to_string(b.key.kind)).num(version).text(api::to_json(api::SaveFiles{files}));
        });
    return r ? ClientResult<void>{} : fail(ClientErrc::storage, "spis zapisów gry: " + r.error().message);
}

// Plik o tym samym rozmiarze i czasie co w `known` nie jest czytany ponownie.
ClientResult<Files> SaveSync::scan(const Bundle& b, const Files& known) {
    Files out;
    std::error_code ec;
    if (!fs::exists(b.dir, ec)) {
        // Błąd dysku to nie pusty folder: pusty wolno zapełnić bez kopii.
        return ec ? fail(ClientErrc::disk, "folder zapisów gry: " + ec.message()) : ClientResult<Files>(out);
    }
    for (fs::recursive_directory_iterator it(b.dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::string name = common::utf8_of(it->path().lexically_relative(b.dir));
        std::ranges::replace(name, '\\', '/');
        const bool link = linked(it->path());
        if (link || it->is_directory(ec)) {
            if (link || outside(name + "/", b.key.kind)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        const auto stamp = stamp_of(it->path());
        if (!stamp) {
            return fail(ClientErrc::disk, "odczyt zapisu gry: " + name);
        }
        api::SaveFile f{std::move(name), stamp->size, stamp->mtime, {}};
        if (const auto* old = find(known, f.name); old && old->size == f.size && old->mtime == f.mtime) {
            f.chunks = old->chunks;
        } else {
            auto chunks = f.size <= api::kMaxSaveBundle
                              ? chunks_of(it->path(), f.size)
                              : fail(ClientErrc::protocol, "zapis gry jest za duży, żeby go wysłać");
            if (!chunks) {
                return std::unexpected(std::move(chunks.error()));
            }
            f.chunks = std::move(*chunks);
        }
        out.push_back(std::move(f));
    }
    if (ec) {
        return fail(ClientErrc::disk, "folder zapisów gry: " + ec.message());
    }
    std::ranges::sort(out, {}, &api::SaveFile::name);
    return out;
}

ClientResult<std::string> SaveSync::get(const std::string& target) {
    auto res = session_->send(net::Request{bhttp::verb::get, target, {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return fail(ClientErrc::protocol,
                    "zapisy gry: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    return std::move(res->body());
}

ClientResult<std::optional<std::int64_t>> SaveSync::push(const Bundle& b, std::int64_t base,
                                                         const Files& files, const Stage& stage) {
    const std::string body = api::to_json(api::SaveCommit{b.key, base, files});
    if (!api::parse_save_commit(body)) {  // ten sam sprawdzian co na serwerze: nazwy, liczba plików, rozmiar
        return fail(ClientErrc::protocol, "tych zapisów nie da się wysłać: nazwa pliku, liczba albo rozmiar");
    }
    // Drugi obieg po wysłaniu brakujących; trzeci, gdy serwer w tym czasie coś usunął.
    for (int round = 0; round < 3; ++round) {
        auto res = session_->send(
            net::Request{bhttp::verb::post, "/api/v1/me/saves/" + b.game.key, body, std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() == 409) {
            return std::nullopt;
        }
        const auto done = res->result_int() == 200 ? api::parse_save_commit_result(res->body())
                                                   : api::ParseResult<api::SaveCommitResult>{};
        if (res->result_int() != 200 || !done) {
            return fail(ClientErrc::protocol,
                        res->result_int() == 413
                            ? "na koncie nie ma miejsca na zapisy"
                            : "zapisy gry: serwer odpowiedział " + std::to_string(res->result_int()));
        }
        if (done->missing.empty()) {
            return done->version;
        }
        std::size_t sent = 0;
        for (const std::string& sha : done->missing) {
            stage("Wysyłanie zapisów gry" + count_of(++sent, done->missing.size()));
            const api::SaveFile* file = nullptr;
            std::size_t index = 0;
            for (const api::SaveFile& f : files) {
                const auto at = std::ranges::find(f.chunks, sha);
                if (at != f.chunks.end()) {
                    file = &f;
                    index = static_cast<std::size_t>(at - f.chunks.begin());
                    break;
                }
            }
            if (file == nullptr) {
                return fail(ClientErrc::protocol, "zapisy gry: odpowiedź spoza kontraktu");
            }
            const std::int64_t from = static_cast<std::int64_t>(index) * api::kSaveChunk;
            std::string piece(static_cast<std::size_t>(std::min(api::kSaveChunk, file->size - from)), '\0');
            std::ifstream in(b.dir / common::path_of(file->name), std::ios::binary);
            in.seekg(from);
            if (!in.read(piece.data(), static_cast<std::streamsize>(piece.size()))) {
                return fail(ClientErrc::disk, "odczyt zapisu gry: " + file->name);
            }
            net::Request put{bhttp::verb::put, "/api/v1/me/save-chunks/" + sha, std::move(piece),
                             std::nullopt};
            put.content_type = "application/octet-stream";
            auto stored = session_->send(std::move(put));
            if (!stored) {
                return std::unexpected(std::move(stored.error()));
            }
            if (stored->result_int() != 204) {
                return fail(ClientErrc::protocol,
                            "zapisy gry: serwer odpowiedział " + std::to_string(stored->result_int()));
            }
        }
    }
    return fail(ClientErrc::protocol, "zapisy gry: serwer nie przyjął plików");
}

// Pliki wyniku zamiast obecnych. Wszystko nowe powstaje i jest sprawdzane obok, zanim zmieni się cokolwiek
// w folderze gry.
ClientResult<void> SaveSync::apply(const Bundle& b, const std::vector<SavePick>& picks, const Files& known,
                                   const Files& mine, const Files& server, const Stage& stage) {
    Files result;
    for (const SavePick& p : picks) {
        const auto* f = find(p.mine ? mine : server, p.source);
        if (f == nullptr) {
            return fail(ClientErrc::protocol, "zapisy gry: brak pliku " + p.source);
        }
        result.push_back(*f);
        result.back().name = p.name;
    }
    if (!writable_names(result, b.key.kind)) {
        return fail(ClientErrc::protocol, "zapisy z serwera mają nazwy plików, których Windows nie zapisze");
    }
    const fs::path incoming = b.account_dir / kIncoming;
    std::error_code ec;
    const auto disk = [&](const std::string& what) {
        std::error_code ignored;
        fs::remove_all(incoming, ignored);
        return fail(ClientErrc::disk, what + (ec ? ": " + ec.message() : std::string()));
    };
    fs::remove_all(incoming, ec);
    fs::create_directories(incoming, ec);
    if (ec) {
        return disk("folder pobierania zapisów");
    }
    std::vector<std::pair<fs::path, std::string>> ready;  // plik obok → nazwa w folderze gry
    for (std::size_t i = 0; i < picks.size(); ++i) {
        const api::SaveFile& f = result[i];
        const auto* here = find(mine, f.name);
        if (here != nullptr && same(*here, f)) {
            continue;
        }
        const fs::path part = incoming / std::to_string(i);
        if (picks[i].mine) {
            fs::copy_file(b.dir / common::path_of(picks[i].source), part, ec);
            if (ec) {
                return disk("kopia zapisu gry");
            }
        } else {
            stage("Pobieranie zapisów gry" + count_of(i + 1, picks.size()));
            std::ofstream out(part, std::ios::binary);
            std::int64_t left = f.size;
            for (const std::string& sha : f.chunks) {
                auto piece = get("/api/v1/me/save-chunks/" + sha);
                if (!piece) {
                    fs::remove_all(incoming, ec);
                    return std::unexpected(std::move(piece.error()));
                }
                if (static_cast<std::int64_t>(piece->size()) != std::min(api::kSaveChunk, left) ||
                    crypto::to_hex(crypto::sha256(*piece)) != sha) {
                    fs::remove_all(incoming, ec);
                    return fail(ClientErrc::protocol, "zapis z serwera jest uszkodzony");
                }
                out.write(piece->data(), static_cast<std::streamsize>(piece->size()));
                left -= static_cast<std::int64_t>(piece->size());
            }
            out.close();
            if (!out) {
                return disk("zapis pobranego pliku");
            }
        }
        if (!storage::flush_file(part) || !set_mtime(part, f.mtime)) {
            return disk("zapis pobranego pliku");
        }
        ready.emplace_back(part, f.name);
    }

    if (!mine.empty()) {
        // Plik, którego nie ma ani w wyniku, ani w żadnej wspólnej wersji, istnieje już tylko w tej kopii:
        // takie kopie mają własny limit, żeby zwykłe podmiany ich nie wypierały.
        const bool only_here = std::ranges::any_of(mine, [&](const api::SaveFile& f) {
            const auto same_content = [&](const api::SaveFile& other) { return same(f, other); };
            return std::ranges::none_of(result, same_content) && std::ranges::none_of(known, same_content) &&
                   std::ranges::none_of(server, same_content);
        });
        const std::string group =
            "-" + std::string(api::to_string(b.key.kind)) + (only_here ? "-jedyne" : "");
        const fs::path all = b.backups();
        const fs::path copy = all / (utc_stamp() + group);
        for (const api::SaveFile& f : mine) {
            const fs::path to = copy / common::path_of(f.name);
            fs::create_directories(to.parent_path(), ec);
            if (!ec) {
                fs::copy_file(b.dir / common::path_of(f.name), to, fs::copy_options::overwrite_existing, ec);
            }
            if (ec || !storage::flush_file(to)) {
                return disk("kopia zapisów gry");
            }
        }
        std::vector<fs::path> old;
        for (fs::directory_iterator it(all, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->path() != copy && common::utf8_of(it->path().filename()).ends_with(group)) {
                old.push_back(it->path());
            }
        }
        std::ranges::sort(old);
        for (std::size_t i = 0; i + kBackupsKept <= old.size(); ++i) {
            fs::remove_all(old[i], ec);
        }
        ec.clear();
    }

    std::set<std::string> kept;
    for (const api::SaveFile& f : result) {
        kept.insert(folded_name(f.name));
    }
    for (const api::SaveFile& f : mine) {
        if (!kept.contains(folded_name(f.name))) {
            fs::remove(b.dir / common::path_of(f.name), ec);
            if (ec) {
                return disk("usunięcie starego zapisu");
            }
        }
    }
    for (const auto& [part, name] : ready) {
        const fs::path to = b.dir / common::path_of(name);
        fs::create_directories(to.parent_path(), ec);
        if (!ec) {
            fs::rename(part, to, ec);
        }
        if (ec) {
            return disk("podmiana zapisu gry");
        }
    }
    fs::remove_all(incoming, ec);
    return {};
}

std::unique_lock<std::recursive_mutex> SaveSync::exclusive() {
    return std::unique_lock(exchange_mu);
}

void SaveSync::refresh(const fs::path& root, SaveGame game) {
    for (game.slot = 1; game.slot <= api::kSaveSlots; ++game.slot) {
        if (const auto r = sync(root, game, SaveChoice::ask, {});
            !r && r.error().code == ClientErrc::network) {
            return;  // bez połączenia lista pokazuje to, co jest na dysku
        }
    }
}

ClientResult<int> SaveSync::pull(const fs::path& root, const std::string& account,
                                 const std::function<bool()>& idle, const std::string& held) {
    int exchanged = 0;
    Pulled& at = pulled_[account];
    const auto now = std::chrono::steady_clock::now();
    if (at.failed && now >= at.retry) {
        at.since = std::min(at.since, *at.failed);
        at.failed.reset();
    }
    std::int64_t& since = at.since;
    for (;;) {
        auto res = session_->send(net::Request{
            bhttp::verb::get, "/api/v1/me/saves?since=" + std::to_string(since), {}, std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() == 404) {
            return 0;  // starszy serwer: zapisy wymienia uruchomienie gry
        }
        const auto page = res->result_int() == 200 ? api::parse_save_changes(res->body())
                                                   : api::ParseResult<api::SaveChanges>{};
        if (res->result_int() != 200 || !page) {
            return fail(ClientErrc::protocol,
                        "zapisy gier: serwer odpowiedział " + std::to_string(res->result_int()));
        }
        for (const api::SaveChange& c : page->items) {
            if (c.version <= since) {
                return fail(ClientErrc::protocol, "zapisy gier: serwer powtarza zmiany");
            }
            const SaveGame game{account, c.key.family, c.key.core, c.game, c.key.slot};
            // GOG: zapisy leżą u gry i wygrywają z folderem programu, więc wymienia je tylko uruchomienie.
            if (c.game != kSettings && synced(game.family) && game.family != "gog" && c.game != held) {
                const std::lock_guard lock(exchange_mu);  // przed pytaniem: gra czeka na koniec wymiany
                if (!idle()) {
                    return exchanged;
                }
                const fs::path dir = dir_of(root, game);
                const Bundle b{account_dir(root, account, 1),
                               c.key.kind == api::SaveKind::states ? dir / "states" : dir, game, c.key};
                const auto base = base_of(b);
                if (!base) {
                    return std::unexpected(base.error());
                }
                if ((!*base || (*base)->version < c.version) && here(dir, c.game)) {
                    const auto r = sync(root, game, SaveChoice::ask, {});
                    if (!r && r.error().code == ClientErrc::network) {
                        return std::unexpected(r.error());
                    }
                    exchanged += r && !*r ? 1 : 0;  // konflikt pokaże uruchomienie gry
                    if (!r && !at.failed) {         // pełny dysk albo zajęty plik: nie co 15 sekund od nowa
                        at.failed = since;
                        at.retry = now + std::chrono::minutes(5);
                    }
                }
            }
            since = c.version;
        }
        if (page->items.size() < api::kMaxSaveChanges) {
            return exchanged;
        }
    }
}

// Gra jest na tym urządzeniu: ma już folder zapisów albo jest zainstalowana. Na Androidzie bez folderu nie:
// najpierw trzeba przejąć zapisy, które gracz ma w RetroArch.
bool SaveSync::here(const fs::path& dir, const std::string& key) {
    std::error_code ec;
    if (fs::exists(dir, ec)) {
        return true;
    }
#ifdef _WIN32
    auto s = db_->prepare(
        "SELECT 1 FROM local_bindings b JOIN packages_installed p ON p.package_id = b.rom_pkg AND "
        "p.state = 'installed' WHERE instr(b.launch_profile_json, ?1) > 0 LIMIT 1");
    return s && s->bind_text(1, "\"save_key\":\"" + key + "\"") && s->step().value_or(false);
#else
    static_cast<void>(key);
    return false;
#endif
}

void SaveSync::mark_emptied(const fs::path& states) {
    std::error_code ec;
    fs::create_directories(emptied_mark(states), ec);
}

ClientResult<api::SaveVersion> SaveSync::current_of(const Bundle& b) {
    const auto body = get("/api/v1/me/saves/" + b.game.key);
    if (!body) {
        return std::unexpected(body.error());
    }
    const auto list = api::parse_save_list(*body);
    if (!list) {
        return fail(ClientErrc::protocol, "zapisy gry: odpowiedź spoza kontraktu");
    }
    const auto found = std::ranges::find(list->bundles, b.key, &api::SaveBundle::key);
    return found != list->bundles.end() && !found->versions.empty() ? found->versions.front()
                                                                    : api::SaveVersion{};
}

ClientResult<std::optional<SaveConflict>> SaveSync::sync_bundle(const Bundle& b, SaveChoice choice,
                                                                const Stage& stage) {
    // Powtórka, gdy inne urządzenie zapisało coś między odczytem a wysłaniem.
    for (int round = 0; round < 3; ++round) {
        const auto known_there = current_of(b);
        if (!known_there) {
            return std::unexpected(known_there.error());
        }
        const api::SaveVersion& current = *known_there;
        auto base = base_of(b);
        if (!base) {
            return std::unexpected(std::move(base.error()));
        }
        if (*base && current.id != 0 && current.id < (*base)->version) {
            base->reset();  // serwer z przywróconej kopii: jego starsza wersja nie może cicho cofnąć postępu
        }
        const Files known = *base ? (*base)->files : Files{};
        auto local = scan(b, known);
        if (!local) {
            return std::unexpected(std::move(local.error()));
        }

        std::error_code ec;
        const bool emptied = b.key.kind == api::SaveKind::states && current.id != 0 && local->empty() &&
                             fs::exists(emptied_mark(b.dir), ec);

        Files server;
        std::vector<SavePick> picks;
        bool replace = false;
        if (current.id != 0 && (!*base || (*base)->version != current.id || (local->empty() && !emptied))) {
            auto body = get("/api/v1/me/saves/" + b.game.key + "/" + std::to_string(current.id));
            if (!body) {
                return std::unexpected(std::move(body.error()));
            }
            auto files = server_files(*body);
            if (!files) {
                return fail(ClientErrc::protocol, "zapisy gry: odpowiedź spoza kontraktu");
            }
            server = std::move(files->files);
            if (same_set(*local, server)) {
                if (auto r = remember(b, current.id, *local); !r) {
                    return std::unexpected(std::move(r.error()));
                }
                return std::nullopt;
            }
            // Każdy plik gracza jest we wspólnej wersji albo na serwerze: tutaj nic nowego nie powstało.
            const bool nothing_new = std::ranges::all_of(*local, [&](const api::SaveFile& f) {
                const auto* before = find(known, f.name);
                const auto* there = find(server, f.name);
                return (before != nullptr && same(f, *before)) || (there != nullptr && same(f, *there));
            });
            if (b.key.kind == api::SaveKind::saves && server.empty()) {
                // Stara paczka z samymi plikami WHDLoad: nie ma czego wybierać, zapisy gracza idą jako
                // następne.
            } else if (b.key.kind == api::SaveKind::states && (!local->empty() || emptied)) {
                picks = merge_states(known, *local, server);
                replace = true;
            } else if (nothing_new || choice == SaveChoice::remote) {
                for (const api::SaveFile& f : server) {
                    picks.push_back({f.name, false, f.name});
                }
                replace = true;
            } else if (choice == SaveChoice::ask) {
                SaveConflict c{0, current.saved_at, current.device};
                for (const api::SaveFile& f : *local) {
                    c.local_at = std::max(c.local_at, f.mtime);
                }
                return c;
            }
        } else if (local->empty() && !emptied) {
            return std::nullopt;
        } else if (*base && current.id != 0 && same_set(*local, known)) {
            if (*local != known) {  // ten sam plik z nowym czasem: następnym razem bez czytania treści
                if (auto r = remember(b, current.id, *local); !r) {
                    return std::unexpected(std::move(r.error()));
                }
            }
            return std::nullopt;
        }

        if (replace) {
            if (auto r = apply(b, picks, known, *local, server, stage); !r) {
                return std::unexpected(std::move(r.error()));
            }
            local = scan(b, *local);
            if (!local) {
                return std::unexpected(std::move(local.error()));
            }
            // Wspólna jest wersja serwera; to, co doszło z tego urządzenia, poniżej idzie jako następna.
            const bool level = same_set(*local, server);
            if (auto r = remember(b, current.id, level ? *local : server); !r) {
                return std::unexpected(std::move(r.error()));
            }
            if (level) {
                return std::nullopt;
            }
        }
        const auto version = push(b, current.id, *local, stage);
        if (!version) {
            return std::unexpected(version.error());
        }
        if (*version) {
            if (auto r = remember(b, **version, *local); !r) {
                return std::unexpected(std::move(r.error()));
            }
            return std::nullopt;
        }
    }
    return fail(ClientErrc::network, "zapisy gry zmienia teraz inne urządzenie");
}

ClientResult<std::optional<SaveConflict>> SaveSync::sync(const fs::path& root, const SaveGame& game,
                                                         SaveChoice choice, const Stage& stage) {
    const std::lock_guard lock(exchange_mu);
    if ((!synced(game.family) && game.key != kSettings) || !api::valid_save_game(game.key)) {
        return std::nullopt;
    }
    const fs::path dir = dir_of(root, game);
    for (const auto step : {&end_chosen_state, &release_states}) {  // po awarii w trakcie gry
        if (auto r = step(dir / "states"); !r) {
            return fail(ClientErrc::disk, r.error());
        }
    }
    if (session_->offline()) {
        return fail(ClientErrc::network, "serwer nie odpowiada");
    }
    const Stage told = stage ? stage : [](const std::string&) {};
    const fs::path account = root / "saves" / common::path_of(game.account);
    // Zapisy pierwsze: przy konflikcie stany też czekają na decyzję.
    for (const api::SaveKind kind : {api::SaveKind::saves, api::SaveKind::states}) {
        const Bundle b{account,
                       kind == api::SaveKind::states ? dir / "states" : dir,
                       game,
                       {game.family, game.core, game.slot, kind}};
        auto r = sync_bundle(b, choice, told);
        if (r && *r && game.key == kSettings) {
            // Ustawienia bez pytania: nowsze, starsze są w historii. Przy pierwszej wymianie z tego komputera
            // wygrywa serwer: lokalne to kopia innego gracza albo wartości fabryczne.
            const auto base = base_of(b);
            const bool mine = base && *base && (*r)->local_at >= (*r)->server_at;
            r = sync_bundle(b, mine ? SaveChoice::local : SaveChoice::remote, told);
        }
        if (!r || *r) {
            return r;
        }
        std::error_code ec;
        fs::remove(emptied_mark(b.dir), ec);
    }
    return std::nullopt;
}

ClientResult<SaveCatchUp> SaveSync::catch_up(const fs::path& root, const std::string& account,
                                             const Stage& stage) {
    const std::lock_guard lock(exchange_mu);
    std::vector<SaveGame> games;
    std::error_code ec;
    const auto folders = [&ec](const fs::path& dir) {
        std::vector<std::string> out;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_directory(ec) && !linked(it->path())) {
                out.push_back(common::utf8_of(it->path().filename()));
            }
        }
        return out;
    };
    const fs::path home = account_dir(root, account, 1);
    for (int slot = 1; slot <= api::kSaveSlots; ++slot) {
        const fs::path all = account_dir(root, account, slot);
        for (const std::string& family : folders(all)) {
            for (const std::string& core : folders(all / family)) {
                for (const std::string& key : folders(all / family / common::path_of(core))) {
                    if (synced(family) || key == kSettings) {
                        games.push_back({account, family, core, key, slot});
                    }
                }
            }
        }
    }
    if (auto sent = send_slots(account); !sent) {
        return std::unexpected(std::move(sent.error()));
    }
    // Raz na uruchomienie także zapisy bez zmian: serwer po awarii dysku mógł je zgubić, a na ponowione
    // zgłoszenie znanej wersji odpowiada listą brakujących plików.
    const bool verify = !verified_.contains(account);
    bool complete = true;
    const Stage told = stage ? stage : [](const std::string&) {};
    SaveCatchUp out;
    for (const SaveGame& game : games) {
        bool changed = false;
        for (const api::SaveKind kind : {api::SaveKind::saves, api::SaveKind::states}) {
            const fs::path dir = dir_of(root, game);
            const Bundle b{home,
                           kind == api::SaveKind::states ? dir / "states" : dir,
                           game,
                           {game.family, game.core, game.slot, kind}};
            auto base = base_of(b);
            if (!base) {
                return std::unexpected(std::move(base.error()));
            }
            const auto local = scan(b, *base ? (*base)->files : Files{});
            const bool there = local && (!local->empty() || fs::exists(emptied_mark(b.dir), ec));
            const bool differs = !local || (there && (!*base || !same_set(*local, (*base)->files)));
            changed = changed || differs;
            if (!verify || differs || !*base || local->empty()) {
                continue;
            }
            const auto sent = push(b, (*base)->version, *local, told);
            if (!sent && sent.error().code == ClientErrc::network) {
                return std::unexpected(sent.error());
            }
            if (!sent) {
                complete = false;  // np. pełny dysk serwera: sprawdzi następna wymiana
            } else if (!*sent) {   // inna wersja na serwerze: starsza = baza z kopii, tej jeszcze nie zna
                const auto current = current_of(b);
                changed = changed || (current && current->id < (*base)->version);
            } else if (**sent != (*base)->version) {
                if (auto r = remember(b, **sent, *local); !r) {
                    return std::unexpected(std::move(r.error()));
                }
            }
        }
        if (!changed) {
            continue;
        }
        const auto r = sync(root, game, SaveChoice::ask, stage);
        if (!r && r.error().code == ClientErrc::network) {
            return std::unexpected(r.error());
        }
        ++(r && !*r ? out.done : out.left);  // błąd jednej gry nie zatrzymuje reszty
    }
    if (complete) {
        verified_.insert(account);
    }
    return out;
}

ClientResult<api::SaveSlot> SaveSync::known_slot(const std::string& account, const std::string& key,
                                                 bool* pending) {
    auto s = db_->prepare("SELECT slot, at, pending FROM save_slot WHERE account=?1 AND game=?2");
    if (!s || !s->bind_text(1, account) || !s->bind_text(2, key)) {
        return fail(ClientErrc::storage, "wybrane miejsce na zapisy");
    }
    const auto row = s->step();
    if (!row) {
        return fail(ClientErrc::storage, "wybrane miejsce na zapisy: " + row.error().message);
    }
    if (!*row) {
        return api::SaveSlot{};
    }
    if (pending != nullptr) {
        *pending = s->column_int(2) != 0;
    }
    return api::SaveSlot{static_cast<int>(s->column_int(0)), s->column_int(1)};
}

ClientResult<void> SaveSync::store_slot(const std::string& account, const std::string& key,
                                        const api::SaveSlot& slot, bool pending, std::int64_t replaces) {
    const auto r = detail::write_row(
        *db_,
        // Odpowiedź serwera zastępuje wybór, na który odpowiada (`replaces`), nie nowszy, jeszcze niewysłany.
        // Czas z odpowiedzi się do tego nie nadaje: serwer obcina zegar, który się spieszy.
        "INSERT INTO save_slot(account, game, slot, at, pending) VALUES(?1, ?2, ?3, ?4, ?5) "
        "ON CONFLICT(account, game) DO UPDATE SET slot = excluded.slot, at = excluded.at, "
        "pending = excluded.pending WHERE save_slot.pending = 0 OR save_slot.at <= ?6",
        [&](detail::Bind& s) {
            s.text(account).text(key).num(slot.slot).num(slot.at).num(pending).num(replaces);
        });
    return r ? ClientResult<void>{}
             : fail(ClientErrc::storage, "wybrane miejsce na zapisy: " + r.error().message);
}

ClientResult<void> SaveSync::send_slot(const std::string& account, const std::string& key,
                                       const api::SaveSlot& slot) {
    auto res = session_->send(net::Request{bhttp::verb::put, "/api/v1/me/saves/" + key + "/slot",
                                           api::to_json(slot), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    const auto active = api::parse_save_slot(res->body());
    if (res->result_int() != 200 || !active) {
        return fail(ClientErrc::protocol,
                    "zapisy gry: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    return store_slot(account, key, *active, false, slot.at);
}

ClientResult<void> SaveSync::send_slots(const std::string& account) {
    std::vector<std::pair<std::string, api::SaveSlot>> waiting;
    {
        auto s = db_->prepare("SELECT game, slot, at FROM save_slot WHERE account=?1 AND pending=1");
        if (!s || !s->bind_text(1, account)) {
            return fail(ClientErrc::storage, "wybrane miejsce na zapisy");
        }
        for (;;) {
            const auto row = s->step();
            if (!row) {
                return fail(ClientErrc::storage, "wybrane miejsce na zapisy: " + row.error().message);
            }
            if (!*row) {
                break;
            }
            waiting.emplace_back(s->column_text(0),
                                 api::SaveSlot{static_cast<int>(s->column_int(1)), s->column_int(2)});
        }
    }
    for (const auto& [key, slot] : waiting) {
        if (auto r = send_slot(account, key, slot); !r && r.error().code != ClientErrc::protocol) {
            return r;  // odmowa dla jednej gry nie zatrzymuje reszty
        }
    }
    return {};
}

ClientResult<int> SaveSync::active_slot(const std::string& account, const std::string& key) {
    bool pending = false;
    auto known = known_slot(account, key, &pending);
    if (!known) {
        return std::unexpected(std::move(known.error()));
    }
    if (session_->offline() || !api::valid_save_game(key)) {
        return known->slot;
    }
    if (pending) {
        [[maybe_unused]] const auto sent = send_slot(account, key, *known);
    } else if (const auto body = get("/api/v1/me/saves/" + key)) {
        if (const auto list = api::parse_save_list(*body); list && list->active != *known) {
            if (auto r = store_slot(account, key, list->active, false, known->at); !r) {
                return std::unexpected(std::move(r.error()));
            }
        }
    }
    known = known_slot(account, key);
    return known ? ClientResult<int>(known->slot) : std::unexpected(std::move(known.error()));
}

ClientResult<void> SaveSync::choose_slot(const std::string& account, const std::string& key, int slot) {
    if (slot < 1 || slot > api::kSaveSlots || !api::valid_save_game(key)) {
        return fail(ClientErrc::protocol, "nie ma takiego miejsca na zapisy");
    }
    const auto before = known_slot(account, key);
    if (!before) {
        return std::unexpected(before.error());
    }
    // Zegar tego komputera może być za zegarem urządzenia, które wybierało poprzednio.
    const std::int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count();
    const api::SaveSlot wanted{slot, std::max(now, before->at + 1)};
    if (auto r = store_slot(account, key, wanted, true, wanted.at); !r) {
        return r;
    }
    if (!session_->offline()) {
        [[maybe_unused]] const auto sent = send_slot(account, key, wanted);  // inaczej wyśle `send_slots`
    }
    return {};
}

fs::path SaveSync::trash_of(const fs::path& root, const SaveGame& game) {
    return account_dir(root, game.account, 1) / kTrash / game.family / common::path_of(game.core) /
           common::path_of(game.key) / slot_name(game.slot);
}

ClientResult<std::vector<SaveSync::Version>> SaveSync::versions(const SaveGame& game) {
    if (session_->offline()) {
        return fail(ClientErrc::network, "serwer nie odpowiada");
    }
    auto body = get("/api/v1/me/saves/" + game.key);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    const auto list = api::parse_save_list(*body);
    if (!list) {
        return fail(ClientErrc::protocol, "zapisy gry: odpowiedź spoza kontraktu");
    }
    std::vector<Version> out;
    for (const api::SaveBundle& b : list->bundles) {
        if (b.key != api::SaveBundleKey{game.family, game.core, game.slot, b.key.kind}) {
            continue;
        }
        for (std::size_t i = 1; i < b.versions.size(); ++i) {  // pierwsza jest bieżąca
            out.push_back({b.key.kind, b.versions[i]});
        }
    }
    std::ranges::sort(out, std::ranges::greater{}, [](const Version& v) { return v.version.id; });
    return out;
}

ClientResult<void> SaveSync::restore_version(const fs::path& root, const SaveGame& game, api::SaveKind kind,
                                             std::int64_t id, const Stage& stage) {
    const std::lock_guard lock(exchange_mu);
    if (session_->offline()) {
        return fail(ClientErrc::network, "serwer nie odpowiada");
    }
    const Stage told = stage ? stage : [](const std::string&) {};
    // Najpierw zwykła wymiana: to, czego serwer jeszcze nie ma, trafia do historii przed podmianą.
    if (auto r = sync(root, game, SaveChoice::ask, told); !r) {
        return std::unexpected(std::move(r.error()));
    } else if (*r) {
        return fail(ClientErrc::protocol, "zapisy zmieniło inne urządzenie; uruchom grę i wybierz wersję");
    }
    const fs::path dir = dir_of(root, game);
    const Bundle b{account_dir(root, game.account, 1),
                   kind == api::SaveKind::states ? dir / "states" : dir,
                   game,
                   {game.family, game.core, game.slot, kind}};
    auto body = get("/api/v1/me/saves/" + game.key + "/" + std::to_string(id));
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    auto wanted = server_files(*body);
    if (!wanted) {
        return fail(ClientErrc::protocol, "zapisy gry: odpowiedź spoza kontraktu");
    }
    if (kind == api::SaveKind::saves && wanted->files.empty()) {
        return fail(ClientErrc::protocol, "ta wersja nie zawiera zapisów gry");
    }
    auto base = base_of(b);
    if (!base) {
        return std::unexpected(std::move(base.error()));
    }
    const Files known = *base ? (*base)->files : Files{};
    auto local = scan(b, known);
    if (!local) {
        return std::unexpected(std::move(local.error()));
    }
    std::vector<SavePick> picks;
    if (kind == api::SaveKind::states) {
        picks = merge_states({}, *local, wanted->files);  // brakujące stany wracają, obecne zostają
    } else {
        for (const api::SaveFile& f : wanted->files) {
            picks.push_back({f.name, false, f.name});
        }
    }
    if (auto r = apply(b, picks, known, *local, wanted->files, told); !r) {
        return r;
    }
    // Różni się od wspólnej wersji, więc ta wymiana (albo następna) zapisze ją jako nową bieżącą.
    [[maybe_unused]] const auto sent = sync(root, game, SaveChoice::ask, told);
    return {};
}

}  // namespace es::cli::app
