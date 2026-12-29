#include "es/cli/app/save_owner.hpp"

#include "db_write.hpp"
#include "save_files.hpp"

#include "es/cli/app/media_sync.hpp"
#include "es/common/path.hpp"

#include <boost/json.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <optional>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace json = boost::json;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

// Przedrostek i `~`: login może być nazwą zastrzeżoną Windows albo kończyć się kropką.
std::string old_folder(std::string login) {
    std::ranges::replace(login, '.', '~');
    return "konto_" + login;
}

std::optional<std::string> read_text(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    return std::string(std::istreambuf_iterator<char>(in), {});
}

// Dziennik zapisów GOG i ostatnie ustawienia emulatora pamiętają właściciela po nazwie folderu.
bool rename_owner(const fs::path& file, const std::string& from, const std::string& to) {
    const auto text = read_text(file);
    boost::system::error_code bad;
    auto v = text ? json::parse(*text, bad) : json::value();
    auto* o = bad ? nullptr : v.if_object();
    auto* account = o != nullptr ? o->if_contains("account") : nullptr;
    if (account == nullptr || !account->is_string() || account->get_string() != from) {
        return true;
    }
    *account = to;
    return write_atomic(file, json::serialize(v));
}

// Wynik `false`: coś zostało przy poprzednim właścicielu.
bool rename_owners(const fs::path& root, const std::string& from, const std::string& to) {
    bool ok = true;
    std::error_code ec;
    for (fs::directory_iterator it(root / "data" / "zapisy-gog", ec), end; !ec && it != end;
         it.increment(ec)) {
        if (it->path().extension() == ".json") {
            ok = rename_owner(it->path(), from, to) && ok;
        }
    }
    ec.clear();
    for (fs::directory_iterator it(root / "data" / "ustawienia-emulatorow", ec), end; !ec && it != end;
         it.increment(ec)) {
        ok = rename_owner(it->path() / "ostatnia-gra.json", from, to) && ok;
    }
    return ok;
}

// Powód niepowodzenia; pusty = zapisane.
std::string remember(db::Database& db, const SaveOwner& owner, const std::string& folder,
                     const std::string& old) {
    auto tx = db.begin();
    if (!tx) {
        return "transakcja: " + tx.error().message;
    }
    if (!old.empty()) {
        const auto pair = [&](detail::Bind& s) { s.text(folder).text(old); };
        for (const db::Sql sql :
             {db::Sql("UPDATE OR REPLACE save_sync SET account = ?1 WHERE account = ?2"),
              db::Sql("UPDATE OR REPLACE save_slot SET account = ?1 WHERE account = ?2")}) {
            if (auto r = detail::write_row(db, sql, pair); !r) {
                return "zapis: " + r.error().message;
            }
        }
    }
    if (auto r = detail::write_row(
            db,
            "UPDATE accounts SET saves = ?1 WHERE id = COALESCE((SELECT CAST(value AS INTEGER) FROM settings "
            "WHERE key = 'accounts.active'), 1)",
            [&](detail::Bind& s) { s.text(folder); });
        !r) {
        return "zapis: " + r.error().message;
    }
    if (auto r =
            detail::write_row(db, "INSERT OR REPLACE INTO settings(key, value) VALUES ('save_account', ?1)",
                              [&](detail::Bind& s) { s.text(owner.login); });
        !r) {
        return "zapis: " + r.error().message;
    }
    const auto done = tx->commit();
    return done ? std::string() : "zapis: " + done.error().message;
}

// `saves/konto_<login>.przejety`: folder gracza, który przejął stary folder, i dopisek po całym przejęciu.
constexpr std::string_view kDone = "\ngotowe";

fs::path mark_of(const fs::path& root, const std::string& old) {
    fs::path mark = root / "saves" / common::path_of(old);
    mark += ".przejety";
    return mark;
}

// Program zniknął w połowie przejęcia: baza wskazuje stary folder, więc dzienniki też muszą.
void settle(const fs::path& root, const std::string& old) {
    if (const auto taken = read_text(mark_of(root, old)); taken && !taken->ends_with(kDone)) {
        rename_owners(root, *taken, old);
    }
}

struct Known {
    std::string folder;  // od 8-85
    std::string login;   // ostatnie potwierdzone konto
};

ClientResult<Known> known(db::Database& db) {
    const auto folder = db.query_text(
        "SELECT saves FROM accounts WHERE id = COALESCE((SELECT CAST(value AS INTEGER) FROM settings WHERE "
        "key = 'accounts.active'), 1)");
    const auto login = db.query_text("SELECT value FROM settings WHERE key = 'save_account'");
    if (!folder || !login) {
        return fail(ClientErrc::storage, "baza klienta: konto zapisów");
    }
    return Known{folder->value_or(""), login->value_or("")};
}

}  // namespace

std::string save_folder(const SaveOwner& owner) {
    return "gracz_" + owner.server_id.substr(0, 16) + "_" + std::to_string(owner.user_id);
}

ClientResult<std::string> known_save_folder(db::Database& db, const fs::path& root) {
    auto now = known(db);
    if (!now) {
        return std::unexpected(std::move(now.error()));
    }
    if (!now->folder.empty() || now->login.empty()) {
        return std::move(now->folder);
    }
    std::string old = old_folder(std::move(now->login));
    settle(root, old);
    return old;
}

ClientResult<std::string> own_save_folder(db::Database& db, const fs::path& root, const SaveOwner& owner,
                                          bool may_move,
                                          const std::function<void(const std::string&)>& stage) {
    const auto now = known(db);
    if (!now) {
        return std::unexpected(now.error());
    }
    std::string folder = save_folder(owner);
    if (now->folder == folder && now->login == owner.login) {
        return folder;
    }
    std::string old;
    fs::path copied;
    fs::path aside;
    const auto undo = [&](ClientErrc code, std::string why) {
        std::error_code ec;
        if (!copied.empty()) {
            fs::remove_all(copied, ec);  // kopia sprzed chwili; oryginał jest w starym folderze
        }
        if (!aside.empty()) {
            fs::rename(aside, copied, ec);
        }
        if (!old.empty()) {
            rename_owners(root, folder, old);
        }
        return fail(code, std::move(why));
    };
    // Tylko konto, które ten gracz miał tu przed 8-85; po zmianie serwera `save_account` jest pusty.
    if (now->folder.empty() && now->login == owner.login) {
        old = old_folder(owner.login);
        const fs::path from = root / "saves" / common::path_of(old);
        const auto taken = read_text(mark_of(root, old));
        std::error_code ec;
        const bool there = fs::exists(from, ec);
        if (ec) {
            return fail(ClientErrc::disk, "folder zapisów gier: " + ec.message());
        }
        if (taken && *taken != folder && *taken != folder + std::string(kDone)) {
            old.clear();  // gracz innego serwera
        } else if (!may_move) {
            settle(root, old);
            return old;
        } else if (there && (!taken || *taken == folder)) {  // gotowe = kopia jest i ma już nowszy postęp
            settle(root, old);
            if (stage) {
                stage("Kopiowanie zapisów gier do folderu gracza");
            }
            const fs::path to = root / "saves" / folder;
            if (fs::exists(to, ec)) {  // baza z kopii albo przerwane przejęcie: niczego nie kasować
                fs::path other = to;
                other += "." + std::to_string(std::chrono::system_clock::now().time_since_epoch().count());
                fs::rename(to, other, ec);
                if (!ec) {
                    aside = std::move(other);
                }
            }
            if (ec) {
                return fail(ClientErrc::disk, "nie mogę przygotować folderu zapisów gracza: " + ec.message());
            }
            copied = to;
            if (!write_atomic(mark_of(root, old), folder)) {
                return undo(ClientErrc::disk, "nie mogę przygotować folderu zapisów gracza");
            }
            if (const auto r = detail::copy_unit(from, copied); !r) {
                return undo(ClientErrc::disk, r.error());
            }
        }
    }
    if (!old.empty() && !rename_owners(root, old, folder)) {
        return undo(ClientErrc::disk, "nie mogę zmienić właściciela zapisów gier");
    }
    if (const std::string why = remember(db, owner, folder, old); !why.empty()) {
        return undo(ClientErrc::storage, "baza klienta: konto zapisów: " + why);
    }
    if (!old.empty()) {
        [[maybe_unused]] const bool marked = write_atomic(mark_of(root, old), folder + std::string(kDone));
    }
    return folder;
}

}  // namespace es::cli::app
