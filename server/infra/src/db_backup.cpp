#include "es/srv/infra/db_backup.hpp"

#include "es/common/error_text.hpp"
#include "es/common/path.hpp"
#include "es/crypto/ct.hpp"
#include "es/srv/infra/db_recovery.hpp"
#include "es/srv/infra/sqlite.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <system_error>
#include <tuple>
#include <utility>

namespace es::srv::infra {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kPrefix = "emustart-";
constexpr std::string_view kSuffix = "Z.zip";
constexpr std::size_t kBuffer = std::size_t{1} << 20U;
constexpr std::string_view kStopped = "przerwane";
constexpr const wchar_t* kUnused = L".zbedny";  // znak przy pliku zapisu, którego baza już nie zna
constexpr std::chrono::days kUnusedKept{30};

struct FileInfo {
    std::int64_t size;
    fs::file_time_type changed;
};

// Bez `fs::file_size` i `fs::last_write_time`: w STL dają fałszywy alarm clang-tidy (EnumCastOutOfRange).
std::optional<FileInfo> info_of(const fs::path& file) {
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &d) == 0) {
        return std::nullopt;
    }
    const auto join = [](DWORD high, DWORD low) {
        return static_cast<std::int64_t>((std::uint64_t{high} << 32U) | low);
    };
    return FileInfo{join(d.nFileSizeHigh, d.nFileSizeLow),
                    fs::file_time_type(fs::file_time_type::duration(
                        join(d.ftLastWriteTime.dwHighDateTime, d.ftLastWriteTime.dwLowDateTime)))};
}

std::unexpected<std::string> fail(std::string message) {
    return std::unexpected(std::move(message));
}

struct TempFile {
    explicit TempFile(fs::path p) : path(std::move(p)) { drop(); }
    TempFile(const TempFile&) = delete;
    TempFile& operator=(const TempFile&) = delete;
    TempFile(TempFile&&) = delete;
    TempFile& operator=(TempFile&&) = delete;
    ~TempFile() { drop(); }
    void drop() const noexcept {
        std::error_code ec;
        fs::remove(path, ec);
    }
    fs::path path;
};

struct FreeWrite {
    void operator()(archive* a) const noexcept { archive_write_free(a); }
};
struct FreeRead {
    void operator()(archive* a) const noexcept { archive_read_free(a); }
};
struct FreeEntry {
    void operator()(archive_entry* e) const noexcept { archive_entry_free(e); }
};

std::string archive_text(archive* a) {
    const char* t = archive_error_string(a);
    return t != nullptr ? t : "nieznany błąd";
}

std::string file_name(std::int64_t now_ms) {
    const std::chrono::sys_seconds t{std::chrono::seconds(now_ms / 1000)};
    return std::format("{}{:%Y%m%d-%H%M%S}{}", kPrefix, t, kSuffix);
}

std::expected<void, std::string> add_file(archive* zip, const fs::path& file, const char* name,
                                          std::int64_t now_ms, const std::stop_token& stop) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) {
        return fail("nie można odczytać " + common::utf8_of(file));
    }
    std::streamoff left = in.tellg();
    in.seekg(0);
    const std::unique_ptr<archive_entry, FreeEntry> entry(archive_entry_new());
    archive_entry_set_pathname(entry.get(), name);
    archive_entry_set_size(entry.get(), left);
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_mtime(entry.get(), now_ms / 1000, 0);
    if (archive_write_header(zip, entry.get()) != ARCHIVE_OK) {
        return fail("zapis kopii: " + archive_text(zip));
    }
    std::vector<char> buf(kBuffer);
    while (left > 0) {
        if (stop.stop_requested()) {
            return fail(std::string(kStopped));
        }
        const auto n = std::min<std::streamoff>(left, static_cast<std::streamoff>(buf.size()));
        if (!in.read(buf.data(), n)) {
            return fail("nie można odczytać " + common::utf8_of(file));
        }
        if (archive_write_data(zip, buf.data(), static_cast<std::size_t>(n)) != n) {
            return fail("zapis kopii: " + archive_text(zip));
        }
        left -= n;
    }
    return {};
}

// Odczyt całego archiwum: libarchive sprawdza CRC każdego pliku. Wymagana jest cała baza.
std::expected<void, std::string> verify_zip(const fs::path& file, std::streamoff db_size,
                                            const std::stop_token& stop) {
    const std::unique_ptr<archive, FreeRead> zip(archive_read_new());
    archive_read_support_format_zip(zip.get());
    if (archive_read_open_filename_w(zip.get(), file.c_str(), kBuffer) != ARCHIVE_OK) {
        return fail("sprawdzenie kopii: " + archive_text(zip.get()));
    }
    std::vector<char> buf(kBuffer);
    bool whole = false;
    for (;;) {
        archive_entry* entry = nullptr;
        const int rc = archive_read_next_header(zip.get(), &entry);
        if (rc == ARCHIVE_EOF) {
            break;
        }
        if (rc != ARCHIVE_OK) {
            return fail("sprawdzenie kopii: " + archive_text(zip.get()));
        }
        const std::string_view name = archive_entry_pathname(entry);
        std::streamoff got = 0;
        for (;;) {
            if (stop.stop_requested()) {
                return fail(std::string(kStopped));
            }
            const auto n = archive_read_data(zip.get(), buf.data(), buf.size());
            if (n < 0) {
                return fail("sprawdzenie kopii: " + archive_text(zip.get()));
            }
            if (n == 0) {
                break;
            }
            got += n;
        }
        whole = whole || (name == "server.sqlite" && got == db_size);
    }
    return whole ? std::expected<void, std::string>{} : fail("sprawdzenie kopii: niepełna baza");
}

bool same_content(const fs::path& a, const fs::path& b, const std::stop_token& stop) {
    std::ifstream x(a, std::ios::binary);
    std::ifstream y(b, std::ios::binary);
    std::vector<char> p(kBuffer);
    std::vector<char> q(kBuffer);
    while (x && y && !stop.stop_requested()) {
        x.read(p.data(), static_cast<std::streamsize>(p.size()));
        y.read(q.data(), static_cast<std::streamsize>(q.size()));
        const auto n = x.gcount();
        if (n != y.gcount() || !crypto::ct_equal(std::string_view(p.data(), static_cast<std::size_t>(n)),
                                                 std::string_view(q.data(), static_cast<std::size_t>(n)))) {
            return false;
        }
        if (x.eof() && y.eof()) {
            return true;
        }
    }
    return false;
}

void prune(const fs::path& dir) {
    const auto names = list_backups(dir);
    for (std::size_t i = kBackupsKept; i < names.size(); ++i) {
        std::error_code ec;
        fs::remove(dir / names[i], ec);  // nieusunięta (np. otwarta) zniknie przy następnej kopii
    }
}

std::expected<void, std::string> copy_database(const fs::path& from, const fs::path& to,
                                               const std::stop_token& stop) {
    auto db = Database::open(from);
    if (!db) {
        return fail("baza: " + db.error().message);
    }
    // VACUUM czyta strony w kolejności kluczy: bez bazy w pamięci dysk talerzowy daje 0,4 MB/s (2026-12-25).
    std::atomic<std::uint64_t> read{0};
    read_through(from, read, stop);
    const std::stop_callback cancel(stop, [&db] { db->interrupt(); });
    auto s = db->prepare("VACUUM INTO ?1");
    if (!s || !s->bind_text(1, common::utf8_of(to))) {
        return fail("baza: kopia nie została przygotowana");
    }
    if (auto r = s->step(); !r) {
        return fail(stop.stop_requested() ? std::string(kStopped) : "baza: " + r.error().message);
    }
    auto copy = Database::open_read_only(to);
    if (!copy) {
        return fail("kopia bazy: " + copy.error().message);
    }
    const std::stop_callback cancel_check(stop, [&copy] { copy->interrupt(); });
    const auto check = copy->query_text("PRAGMA quick_check(1)");
    if (!check || check->value_or("") != "ok") {
        return fail(stop.stop_requested() ? std::string(kStopped) : "kopia bazy nie przeszła sprawdzenia");
    }
    return {};
}

}  // namespace

std::optional<std::int64_t> backup_time(std::string_view name) noexcept {
    // emustart-RRRRMMDD-GGMMSSZ.zip
    if (name.size() != kPrefix.size() + 15 + kSuffix.size() || !name.starts_with(kPrefix) ||
        !name.ends_with(kSuffix) || name[kPrefix.size() + 8] != '-') {
        return std::nullopt;
    }
    const auto number = [&](std::size_t at, std::size_t len) -> std::optional<int> {
        const std::string_view t = name.substr(kPrefix.size() + at, len);
        int v = 0;
        const auto [ptr, ec] = std::from_chars(t.data(), t.data() + t.size(), v);            // NOLINT
        return ec == std::errc{} && ptr == t.data() + t.size() && v >= 0 ? std::optional(v)  // NOLINT
                                                                         : std::nullopt;
    };
    const auto y = number(0, 4);
    const auto mo = number(4, 2);
    const auto d = number(6, 2);
    const auto h = number(9, 2);
    const auto mi = number(11, 2);
    const auto s = number(13, 2);
    if (!y || !mo || !d || !h || !mi || !s || *h > 23 || *mi > 59 || *s > 59) {
        return std::nullopt;
    }
    const std::chrono::year_month_day date{std::chrono::year(*y),
                                           std::chrono::month(static_cast<unsigned>(*mo)),
                                           std::chrono::day(static_cast<unsigned>(*d))};
    if (!date.ok()) {
        return std::nullopt;
    }
    const auto t = std::chrono::sys_days(date) + std::chrono::hours(*h) + std::chrono::minutes(*mi) +
                   std::chrono::seconds(*s);
    return std::chrono::duration_cast<std::chrono::milliseconds>(t.time_since_epoch()).count();
}

std::vector<std::string> list_backups(const fs::path& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::string name = common::utf8_of(it->path().filename());
        std::error_code type;
        if (backup_time(name) && it->is_regular_file(type)) {
            out.push_back(std::move(name));
        }
    }
    std::ranges::sort(out, std::greater{});  // nazwa zaczyna się od daty
    return out;
}

void read_through(const fs::path& file, std::atomic<std::uint64_t>& done, const std::stop_token& stop) {
    std::vector<char> buf(std::size_t{4} << 20U);
    for (const auto& f : {file, fs::path(file.native() + L"-wal")}) {
        std::ifstream in(f, std::ios::binary);
        while (!stop.stop_requested() &&
               (in.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in.gcount() > 0)) {
            done += static_cast<std::uint64_t>(in.gcount());
        }
    }
}

std::expected<fs::path, std::string> make_backup(const BackupSource& source, std::int64_t now_ms,
                                                 const std::stop_token& stop) {
    std::error_code ec;
    fs::create_directories(source.local_dir, ec);
    if (ec) {
        return fail("nie można utworzyć " + common::utf8_of(source.local_dir) + ": " +
                    common::error_text(ec));
    }
    const TempFile db(source.local_dir / "server.sqlite.tmp");
    const TempFile zip_file(source.local_dir / "kopia.zip.tmp");
    if (auto r = copy_database(source.db_file, db.path, stop); !r) {
        return fail(std::move(r.error()));
    }
    const std::streamoff db_size = std::ifstream(db.path, std::ios::binary | std::ios::ate).tellg();
    {
        const std::unique_ptr<archive, FreeWrite> zip(archive_write_new());
        if (archive_write_set_format_zip(zip.get()) != ARCHIVE_OK ||
            archive_write_open_filename_w(zip.get(), zip_file.path.c_str()) != ARCHIVE_OK) {
            return fail("zapis kopii: " + archive_text(zip.get()));
        }
        if (auto r = add_file(zip.get(), db.path, "server.sqlite", now_ms, stop); !r) {
            return fail(std::move(r.error()));
        }
        if (!source.config_file.empty() && fs::exists(source.config_file, ec)) {
            if (auto r = add_file(zip.get(), source.config_file, "es-server.json", now_ms, stop); !r) {
                return fail(std::move(r.error()));
            }
        }
        if (archive_write_close(zip.get()) != ARCHIVE_OK) {
            return fail("zapis kopii: " + archive_text(zip.get()));
        }
    }
    if (auto r = verify_zip(zip_file.path, db_size, stop); !r) {
        return fail(std::move(r.error()));
    }
    fs::path out = source.local_dir / file_name(now_ms);
    fs::rename(zip_file.path, out, ec);
    if (ec) {
        return fail("zapis kopii: " + common::error_text(ec));
    }
    return out;
}

std::expected<void, std::string> extract_database(const fs::path& zip_file, const fs::path& out) {
    const std::unique_ptr<archive, FreeRead> zip(archive_read_new());
    archive_read_support_format_zip(zip.get());
    if (archive_read_open_filename_w(zip.get(), zip_file.c_str(), kBuffer) != ARCHIVE_OK) {
        return fail(archive_text(zip.get()));
    }
    archive_entry* entry = nullptr;
    int rc = ARCHIVE_OK;
    while ((rc = archive_read_next_header(zip.get(), &entry)) == ARCHIVE_OK) {
        const char* name = archive_entry_pathname(entry);
        if (name == nullptr || std::string_view(name) != "server.sqlite") {
            continue;
        }
        std::ofstream file(out, std::ios::binary | std::ios::trunc);
        std::vector<char> buf(kBuffer);
        for (;;) {
            const auto n = archive_read_data(zip.get(), buf.data(), buf.size());
            if (n < 0) {
                return fail(archive_text(zip.get()));
            }
            if (n == 0) {
                break;
            }
            file.write(buf.data(), n);
        }
        file.close();
        return file ? std::expected<void, std::string>{} : fail("nie można zapisać " + common::utf8_of(out));
    }
    return fail(rc == ARCHIVE_EOF ? "brak bazy w archiwum" : archive_text(zip.get()));
}

std::expected<void, std::string> deliver_backups(const fs::path& local_dir,
                                                 const std::optional<fs::path>& folder,
                                                 const std::stop_token& stop) {
    std::error_code ec;
    if (folder && !fs::equivalent(*folder, local_dir, ec)) {
        if (!fs::is_directory(*folder, ec)) {
            return fail("folder kopii jest niedostępny, kopia czeka na serwerze");
        }
        const auto there = list_backups(*folder);
        for (const std::string& name : list_backups(local_dir)) {
            // Starsza niż komplet w folderze: zostałaby od razu usunięta.
            if (std::ranges::contains(there, name) ||
                (there.size() >= kBackupsKept && name < there[kBackupsKept - 1])) {
                continue;
            }
            const TempFile tmp(*folder / (name + ".tmp"));
            fs::copy_file(local_dir / name, tmp.path, ec);
            if (ec || !same_content(local_dir / name, tmp.path, stop)) {
                return fail(stop.stop_requested() ? std::string(kStopped)
                                                  : "kopiowanie do folderu nie powiodło się" +
                                                        (ec ? ": " + common::error_text(ec) : std::string()));
            }
            fs::rename(tmp.path, *folder / name, ec);
            if (ec) {
                return fail("kopiowanie do folderu: " + common::error_text(ec));
            }
        }
        prune(*folder);
    }
    prune(local_dir);
    return {};
}

std::expected<void, std::string> mirror_saves(const BackupSource& source, const fs::path& to,
                                              const std::stop_token& stop) {
    std::map<fs::path, std::int64_t> known;  // plik → rozmiar
    {
        auto db = Database::open(source.db_file);
        if (!db) {
            return fail("baza: " + db.error().message);
        }
        auto s = db->prepare("SELECT user_id, sha256, size FROM save_chunks");
        if (!s) {
            return fail("baza: " + s.error().message);
        }
        for (;;) {
            const auto row = s->step();
            if (!row) {
                return fail("baza: " + row.error().message);
            }
            if (!*row) {
                break;
            }
            const std::string sha = s->column_text(1);
            known.emplace(fs::path(std::to_string(s->column_int(0))) / sha.substr(0, 2) / sha,
                          s->column_int(2));
        }
    }
    std::expected<void, std::string> result;  // pierwszy błąd; pozostałe pliki i tak idą do kopii
    const auto failed = [&result](const fs::path& rel, const std::error_code& why) {
        if (result) {
            result = fail("kopiowanie zapisu gry " + common::utf8_of(rel) + " nie powiodło się" +
                          (why ? ": " + common::error_text(why) : std::string()));
        }
    };
    std::error_code ec;
    for (const auto& [rel, expected] : known) {
        if (stop.stop_requested()) {
            return fail(std::string(kStopped));
        }
        const fs::path from = source.saves_dir / rel;
        const fs::path kept = to / rel;
        fs::remove(kept.native() + kUnused, ec);  // starsza baza wróciła do nowszej
        const auto here = info_of(from);
        if (!here || here->size != expected) {
            continue;  // zgubiony, obcięty albo właśnie usunięty: dobra kopia zostaje, a plik dośle klient
        }
        if (const auto there = info_of(kept); there && there->size == expected) {
            continue;  // nazwa to suma treści
        }
        fs::create_directories(kept.parent_path(), ec);
        const TempFile tmp(kept.native() + L".tmp");
        fs::copy_file(from, tmp.path, ec);
        if (ec && !info_of(from)) {
            continue;
        }
        if (ec || !same_content(from, tmp.path, stop) || !flush_file(tmp.path)) {
            failed(rel, ec);
            continue;
        }
        fs::rename(tmp.path, kept, ec);
        if (ec) {
            failed(rel, ec);
        }
    }
    // Zbędny plik czeka 30 dni od oznaczenia: baza przywrócona ze starszej kopii nie zna nowszych zapisów, a
    // starsze kopie bazy nadal wskazują te już usunięte.
    std::vector<fs::path> unused;
    for (fs::recursive_directory_iterator it(to, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().filename().native().size() == 64 &&
            !known.contains(it->path().lexically_relative(to))) {
            unused.push_back(it->path());
        }
    }
    for (const fs::path& file : unused) {
        const fs::path mark(file.native() + kUnused);
        const auto marked = info_of(mark);
        if (!marked) {
            std::ofstream{mark};  // nieudany zapis znaku: odliczanie zacznie następna kopia
        } else if (fs::file_time_type::clock::now() - marked->changed > kUnusedKept) {
            fs::remove(file, ec);
            fs::remove(mark, ec);
        }
    }
    return result;
}

DbBackup::DbBackup(BackupSource source, std::optional<fs::path> folder, std::function<std::int64_t()> now,
                   Options options)
    : source_(std::move(source)),
      now_(std::move(now)),
      options_(options),
      folder_(std::move(folder)),
      thread_([this](const std::stop_token& stop) { run(stop); }) {}

void DbBackup::request() {
    const std::lock_guard lock(mu_);
    requested_ = true;
    status_.running = true;  // panel pokazuje pracę od razu po naciśnięciu
    wake_.notify_all();
}

void DbBackup::set_folder(std::optional<fs::path> folder) {
    const std::lock_guard lock(mu_);
    folder_ = std::move(folder);
    deliver_ = true;
    wake_.notify_all();
}

DbBackup::Status DbBackup::status() const {
    const std::lock_guard lock(mu_);
    return status_;
}

void DbBackup::run(const std::stop_token& stop) {
    refresh(std::nullopt);
    auto wait = options_.first;
    for (;;) {
        bool forced = false;
        bool deliver_only = false;
        {
            std::unique_lock lock(mu_);
            std::ignore = wake_.wait_for(lock, stop, wait, [this] { return requested_ || deliver_; });
            forced = std::exchange(requested_, false);
            deliver_only = std::exchange(deliver_, false) && !forced;
        }
        if (stop.stop_requested()) {
            return;
        }
        const bool made = pass(stop, forced, deliver_only);
        wait = made ? options_.every : options_.retry;
    }
}

// Wynik: false = kopia nie powstała (następna próba później niż samo dostarczenie).
bool DbBackup::pass(const std::stop_token& stop, bool forced, bool deliver_only) {
    const std::int64_t now = now_();
    const auto local = list_backups(source_.local_dir);
    const bool due =
        local.empty() || now - backup_time(local.front()).value_or(0) >= options_.max_age.count();
    std::optional<std::string> error;
    bool made = true;
    if (forced || (due && !deliver_only)) {
        {
            const std::lock_guard lock(mu_);
            status_.running = true;
        }
        const auto file = make_backup(source_, now, stop);
        if (file) {
            saves_due_ = true;
            std::cerr << "es-server: kopia zapasowa: " << common::utf8_of(file->filename()) << '\n';
        } else {
            made = false;
            error = file.error();
        }
    }
    std::optional<fs::path> folder;
    {
        const std::lock_guard lock(mu_);
        folder = folder_;
    }
    if (auto r = deliver_backups(source_.local_dir, folder, stop); !r && !error) {
        error = std::move(r.error());
    }
    saves_due_ = saves_due_ || deliver_only;  // nowy folder
    std::error_code ec;
    if (folder && saves_due_ && !source_.saves_dir.empty() && fs::is_directory(*folder, ec)) {
        const auto r = mirror_saves(source_, *folder / source_.saves_name, stop);
        saves_due_ = !r;
        if (!r && !error) {
            error = r.error();
        }
    }
    if (!stop.stop_requested()) {
        refresh(std::move(error));
    }
    return made;
}

void DbBackup::refresh(std::optional<std::string> error) {
    std::optional<fs::path> folder;
    {
        const std::lock_guard lock(mu_);
        folder = folder_;
    }
    const auto local = list_backups(source_.local_dir);
    const auto there = folder ? list_backups(*folder) : std::vector<std::string>{};
    std::vector<std::string> names = local;
    names.insert(names.end(), there.begin(), there.end());
    std::ranges::sort(names, std::greater{});
    names.erase(std::ranges::unique(names).begin(), names.end());
    std::vector<Copy> copies;
    for (const std::string& name : names) {
        const bool delivered = std::ranges::contains(there, name);
        std::ifstream in((delivered ? *folder : source_.local_dir) / name, std::ios::binary | std::ios::ate);
        copies.push_back(
            {name, backup_time(name).value_or(0), in ? static_cast<std::int64_t>(in.tellg()) : 0, delivered});
    }
    const std::lock_guard lock(mu_);
    if (error && status_.error != error) {
        std::cerr << "es-server: kopia zapasowa: " << *error << '\n';  // ten sam błąd raz, nie co próbę
    }
    status_.running = requested_;
    status_.error = std::move(error);
    status_.copies = std::move(copies);
}

}  // namespace es::srv::infra
