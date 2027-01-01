#include "es/srv/emu/client_release_check.hpp"

#include "es/archive/archive_extractor.hpp"
#include "es/common/path.hpp"
#include "es/crypto/hex.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/release_source.hpp"

#include <chrono>
#include <fstream>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace es::srv::emu {

namespace fs = std::filesystem;

namespace {

// Stare paczki i resztki przerwanych pobrań; aktualnie podawane pliki zostają.
void remove_old(const fs::path& dir, const std::vector<std::string>& keep) {
    std::vector<fs::path> old;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path ext = it->path().extension();
        const std::string name = common::utf8_of(it->path().filename());
        if ((ext == ".zip" || ext == ".apk" || ext == ".part") && !std::ranges::contains(keep, name)) {
            old.push_back(it->path());
        }
    }
    for (const fs::path& p : old) {
        fs::remove(p, ec);
    }
}

struct Kind {
    std::string_view product;
    std::string_view platform;
    std::string document;  // plik z podpisanym opisem, tak samo nazwany w wydaniu i na dysku
    std::string zip;       // wzorzec nazwy paczki w wydaniu
};

const Kind& client_kind() {
    static const Kind k{manifest::kClientProduct, "windows", "windows.json",
                        R"(^EmuStart-[0-9.]+-windows\.zip$)"};
    return k;
}
const Kind& android_client_kind() {
    static const Kind k{manifest::kClientProduct, "android", "android.json",
                        R"(^EmuStart-[0-9.]+-android\.apk$)"};
    return k;
}
const Kind& server_kind() {
    static const Kind k{manifest::kServerProduct, "windows", "serwer.json",
                        R"(^EmuStart-serwer-[0-9.]+-windows\.zip$)"};
    return k;
}

std::optional<manifest::ClientRelease> offered(const fs::path& dir, const Kind& kind, std::string_view key) {
    std::ifstream in(dir / kind.document, std::ios::binary);
    std::string text(manifest::kMaxClientRelease, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    auto release = manifest::parse_client_release(text, key, kind.product, kind.platform);
    return release ? std::optional(std::move(*release)) : std::nullopt;
}

std::expected<std::string, std::string> check_release(const EmuNet& net, const fs::path& dir,
                                                      const Kind& kind, std::string_view server,
                                                      std::string_view key) {
    const bool own = kind.product == manifest::kServerProduct;
    net::PublicRequest latest;
    latest.url = "https://api.github.com/repos/" + std::string(kProgramRepo) + "/releases/latest";
    latest.headers.emplace_back("Accept", "application/vnd.github+json");
    const auto res = net.send(latest);
    if (!res) {
        return std::unexpected("sieć: " + res.error().message);
    }
    if (res->result_int() == 404) {
        return "nie ma jeszcze żadnego wydania";
    }
    if (res->result_int() != 200) {
        return std::unexpected("HTTP " + std::to_string(res->result_int()) + " z GitHuba");
    }
    const auto description = parse_github_release(res->body(), "^" + kind.document + "$");
    if (!description) {
        return std::unexpected(description.error());
    }
    const auto document = fetch_text(net, description->url);
    if (!document) {
        return std::unexpected(document.error());
    }
    const auto release = manifest::parse_client_release(*document, key, kind.product, kind.platform);
    if (!release) {
        return std::unexpected("wydanie odrzucone: " + release.error());
    }
    const auto digest = crypto::sha256_from_hex(release->sha256);
    if (own && manifest::parse_version(release->version) <= manifest::parse_version(server)) {
        // Paczki już zainstalowanych wersji. Nowsza, położona tu ręcznie, czeka na zgodę administratora.
        const auto have = offered(dir, kind, key);
        const bool newer = have && manifest::parse_version(have->version) > manifest::parse_version(server);
        remove_old(dir, newer ? std::vector<std::string>{have->file} : std::vector<std::string>{});
        return "aktualny, wersja " + std::string(server);
    }
    // Wersja z opisu, także gdy brak ZIP-a: inaczej usunięty plik otwierałby drogę starszemu wydaniu.
    if (const auto have = offered(dir, kind, key)) {
        const auto mine = manifest::parse_version(have->version);
        const auto theirs = manifest::parse_version(release->version);
        if (mine > theirs) {
            return "bez zmian, wersja " + have->version;
        }
        if (mine == theirs) {
            const auto sha = app::DbLock::unlocked([&] { return sha256_file(dir / have->file); });
            if (sha && digest && *sha == *digest) {
                return "bez zmian, wersja " + have->version;
            }  // brak albo uszkodzony ZIP, np. po zaniku prądu: pobranie od nowa
        }
    }
    if (!own) {
        const auto needs = manifest::parse_version(release->server_min);
        if (!needs) {
            return std::unexpected("wydanie odrzucone: brak wymaganej wersji serwera");
        }
        if (manifest::parse_version(server) < needs) {
            return "klient " + release->version + " wymaga serwera " + release->server_min + " (ten ma " +
                   std::string(server) + "), zaktualizuj serwer";
        }
    }
    const auto zip = parse_github_release(res->body(), kind.zip);
    if (!zip || zip->asset != release->file) {
        return std::unexpected("wydanie bez pliku " + release->file);
    }
    if (net.found) {
        net.found(release->version);
    }
    if (auto got = download_file(net, zip->url, dir / release->file, digest, release->size); !got) {
        return std::unexpected(got.error());
    }
    // Opis na końcu: od tej chwili serwer podaje nowe wydanie.
    const fs::path part = dir / (kind.document + ".part");
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out << *document;
        out.close();
        if (!out) {
            return std::unexpected("zapis opisu wydania");
        }
    }
    std::error_code ec;
    fs::rename(part, dir / kind.document, ec);
    if (ec) {
        return std::unexpected("zapis opisu wydania: " + ec.message());
    }
    std::vector<std::string> keep{release->file};
    if (kind.product == manifest::kClientProduct) {
        const Kind& other = kind.platform == "windows" ? android_client_kind() : client_kind();
        if (const auto other_have = offered(dir, other, key)) {
            keep.push_back(other_have->file);
        }
    }
    remove_old(dir, keep);
    return "pobrana wersja " + release->version;
}

}  // namespace

std::expected<std::string, std::string> check_client_release(const EmuNet& net, const fs::path& clients_dir,
                                                             std::string_view server, std::string_view key) {
    auto win = check_release(net, clients_dir, client_kind(), server, key);
    if (!win) {
        return win;
    }
    // Wydanie może mieć dodatkowo paczkę Androida (android.json + APK); jej brak w starszym wydaniu nie
    // blokuje Windows.
    [[maybe_unused]] const auto android_res =
        check_release(net, clients_dir, android_client_kind(), server, key);
    return win;
}

std::expected<std::string, std::string> check_server_release(const EmuNet& net, const fs::path& releases_dir,
                                                             std::string_view server, std::string_view key) {
    return check_release(net, releases_dir, server_kind(), server, key);
}

std::optional<manifest::ClientRelease> waiting_server_release(const fs::path& releases_dir,
                                                              std::string_view server, std::string_view key) {
    auto release = offered(releases_dir, server_kind(), key);
    std::error_code ec;
    if (!release || manifest::parse_version(release->version) <= manifest::parse_version(server) ||
        !fs::exists(releases_dir / release->file, ec)) {
        return std::nullopt;
    }
    return release;
}

std::expected<std::string, std::string> unpack_server_release(const fs::path& releases_dir,
                                                              const fs::path& fresh,
                                                              const fs::path& extractor,
                                                              std::string_view server, std::string_view key) {
    const auto release = waiting_server_release(releases_dir, server, key);
    if (!release) {
        return std::unexpected("nie ma nowszej wersji serwera");
    }
    std::error_code ec;
    fs::remove_all(fresh, ec);  // resztki weszłyby do programu razem z nową wersją
    if (!ec) {
        fs::create_directories(fresh.parent_path(), ec);
    }
    // Sprawdzana i rozpakowywana jest ta sama kopia: folder danych bywa dostępny dla innych.
    const fs::path zip = fresh.parent_path() / "paczka.zip";
    if (!ec) {
        fs::copy_file(releases_dir / release->file, zip, fs::copy_options::overwrite_existing, ec);
    }
    if (ec) {
        return std::unexpected("serwer nie może pisać w swoim folderze programu: " + ec.message());
    }
    const struct Cleanup {
        const fs::path& file;
        ~Cleanup() {
            std::error_code ignored;
            fs::remove(file, ignored);
        }
    } cleanup{zip};
    const auto sha = sha256_file(zip);
    if (!sha || crypto::to_hex(*sha) != release->sha256) {
        fs::remove(releases_dir / release->file, ec);  // następne sprawdzenie pobierze ją od nowa
        return std::unexpected("pobrana wersja jest uszkodzona; sprawdź nową wersję jeszcze raz");
    }
    fs::create_directories(fresh, ec);
    if (ec) {
        return std::unexpected("serwer nie może pisać w swoim folderze programu: " + ec.message());
    }
    // Rozpakowane pliki i kopia poprzednich, z zapasem.
    if (const auto space = fs::space(fresh, ec); !ec && space.available < release->size * 6) {
        return std::unexpected("za mało wolnego miejsca na nową wersję serwera");
    }
    archive::ExtractLimits limits;
    limits.timeout = std::chrono::minutes(10);
    if (const auto unpacked = archive::ArchiveExtractor(extractor).extract(zip, fresh, limits); !unpacked) {
        return std::unexpected("rozpakowanie nowej wersji: " + unpacked.error());
    }
    if (!fs::exists(fresh / "es-server.exe", ec) || !fs::exists(fresh / "es-launcher.exe", ec)) {
        return std::unexpected("w paczce nie ma programu serwera");
    }
    return release->version;
}

}  // namespace es::srv::emu
