#include "es/srv/emu/client_release_check.hpp"

#include "es/crypto/hex.hpp"
#include "es/srv/app/db_lock.hpp"
#include "es/srv/emu/release_source.hpp"

#include <fstream>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace es::srv::emu {

namespace fs = std::filesystem;

namespace {

// Stare ZIP-y i resztki przerwanych pobrań; plik właśnie pobierany przez klienta zostaje do następnego razu.
void remove_old(const fs::path& dir, const std::string& keep) {
    std::vector<fs::path> old;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path ext = it->path().extension();
        if ((ext == ".zip" || ext == ".part") && it->path().filename() != keep) {
            old.push_back(it->path());
        }
    }
    for (const fs::path& p : old) {
        fs::remove(p, ec);
    }
}

std::optional<manifest::ClientRelease> offered(const fs::path& dir, std::string_view key) {
    std::ifstream in(dir / "windows.json", std::ios::binary);
    std::string text(manifest::kMaxClientRelease, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    auto release = manifest::parse_client_release(text, key);
    return release ? std::optional(std::move(*release)) : std::nullopt;
}

}  // namespace

std::expected<std::string, std::string> check_client_release(const EmuNet& net, const fs::path& clients_dir,
                                                             std::string_view server, std::string_view key) {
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
    const auto description = parse_github_release(res->body(), R"(^windows\.json$)");
    if (!description) {
        return std::unexpected(description.error());
    }
    const auto document = fetch_text(net, description->url);
    if (!document) {
        return std::unexpected(document.error());
    }
    const auto release = manifest::parse_client_release(*document, key);
    if (!release) {
        return std::unexpected("wydanie odrzucone: " + release.error());
    }
    const auto digest = crypto::sha256_from_hex(release->sha256);
    // Wersja z opisu, także gdy brak ZIP-a: inaczej usunięty plik otwierałby drogę starszemu wydaniu.
    if (const auto have = offered(clients_dir, key)) {
        const auto mine = manifest::parse_version(have->version);
        const auto theirs = manifest::parse_version(release->version);
        if (mine > theirs) {
            return "bez zmian, wersja " + have->version;
        }
        if (mine == theirs) {
            const auto sha = app::DbLock::unlocked([&] { return sha256_file(clients_dir / have->file); });
            if (sha && digest && *sha == *digest) {
                return "bez zmian, wersja " + have->version;
            }  // brak albo uszkodzony ZIP, np. po zaniku prądu: pobranie od nowa
        }
    }
    const auto needs = manifest::parse_version(release->server_min);
    if (!needs) {
        return std::unexpected("wydanie odrzucone: brak wymaganej wersji serwera");
    }
    if (manifest::parse_version(server) < needs) {
        return "klient " + release->version + " wymaga serwera " + release->server_min + " (ten ma " +
               std::string(server) + "), zaktualizuj serwer";
    }
    const auto zip = parse_github_release(res->body(), R"(^EmuStart-[0-9.]+-windows\.zip$)");
    if (!zip || zip->asset != release->file) {
        return std::unexpected("wydanie bez pliku " + release->file);
    }
    if (auto got = download_file(net, zip->url, clients_dir / release->file, digest, release->size); !got) {
        return std::unexpected(got.error());
    }
    // Opis na końcu: od tej chwili serwer podaje nowe wydanie.
    const fs::path part = clients_dir / "windows.json.part";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out << *document;
        out.close();
        if (!out) {
            return std::unexpected("zapis opisu wydania");
        }
    }
    std::error_code ec;
    fs::rename(part, clients_dir / "windows.json", ec);
    if (ec) {
        return std::unexpected("zapis opisu wydania: " + ec.message());
    }
    remove_old(clients_dir, release->file);
    return "pobrana wersja " + release->version;
}

}  // namespace es::srv::emu
