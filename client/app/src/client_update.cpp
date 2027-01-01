#include "es/cli/app/client_update.hpp"

#include "es/archive/archive_extractor.hpp"
#include "es/cli/infra/package_files.hpp"
#include "es/common/version.hpp"
#include "es/crypto/hex.hpp"
#include "es/update/self_update.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <system_error>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace http = boost::beast::http;

// Każdy system ma własne wydanie; bez wydania dla tego systemu serwer odpowiada 404 i nic nie jest
// proponowane.
#ifdef __ANDROID__
constexpr std::string_view kRoute = "/api/v1/client/android/";
#else
constexpr std::string_view kRoute = "/api/v1/client/windows/";
#endif

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

std::unexpected<ClientError> bad_release(const std::string& what) {
    return fail(ClientErrc::protocol, "nowa wersja programu odrzucona: " + what);
}

}  // namespace

ClientResult<ClientRelease> parse_client_release(std::string_view body, std::string_view key_hex) {
    auto release = manifest::parse_client_release(body, key_hex);
    if (!release) {
        return bad_release(release.error());
    }
    return std::move(*release);
}

ClientUpdater::ClientUpdater(Session& session, fs::path root, Options options)
    : session_(&session), root_(std::move(root)), options_(std::move(options)) {
    if (options_.installed.empty()) {
        options_.installed = common::kVersion;
    }
}

ClientResult<std::optional<ClientRelease>> ClientUpdater::check() {
    const auto res = session_->send({http::verb::get, std::string(kRoute) + "release", {}, {}, {}});
    if (!res) {
        return std::unexpected(res.error());
    }
    if (res->result() == http::status::not_found) {
        return std::nullopt;
    }
    if (res->result() != http::status::ok) {
        return fail(ClientErrc::protocol, "nowa wersja programu: HTTP " + std::to_string(res->result_int()));
    }
    auto release = parse_client_release(res->body(), options_.key);
    if (!release) {
        return std::unexpected(release.error());
    }
    if (parse_version(release->version) <= parse_version(options_.installed)) {
        return std::nullopt;
    }
    return std::optional(std::move(*release));
}

ClientResult<void> ClientUpdater::download(const ClientRelease& release,
                                           const std::function<void(std::uint64_t, std::uint64_t)>& progress,
                                           const std::function<bool()>& cancelled,
                                           const std::function<void()>& unpacking) {
    const fs::path dir = update::client_at(root_).dir;
#ifdef __ANDROID__
    constexpr std::string_view kExt = ".apk";
#else
    constexpr std::string_view kExt = ".zip";
#endif
    const fs::path zip = dir / (release.sha256 + std::string(kExt));
    std::error_code ec;
    fs::create_directories(dir, ec);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == kExt && it->path() != zip) {  // niedokończone starsze wydanie
            std::error_code busy;
            fs::remove(it->path(), busy);
        }
    }
    std::uint64_t done = infra::size_of(zip).value_or(0);
    if (done > release.size) {
        fs::remove(zip, ec);
        done = 0;
    }
#ifdef __ANDROID__
    constexpr std::uint64_t kSpaceFactor = 2;
#else
    constexpr std::uint64_t kSpaceFactor = 6;
#endif
    // Paczka i kopia/rozpakowanie z zapasem.
    const auto space = fs::space(dir, ec);
    if (!ec && space.available < release.size * kSpaceFactor) {
        return fail(ClientErrc::no_space, "Za mało wolnego miejsca na nową wersję programu.");
    }
    {
        std::ofstream out(zip, std::ios::binary | std::ios::app);
        while (done < release.size) {
            if (cancelled && cancelled()) {
                return fail(ClientErrc::paused, "pobieranie nowej wersji przerwane");
            }
            const std::uint64_t last = std::min(done + options_.piece, release.size) - 1;
            net::Request req{http::verb::get, std::string(kRoute) + "file", {}, {}, {}};
            req.range = "bytes=" + std::to_string(done) + "-" + std::to_string(last);
            const auto res = session_->send(std::move(req));
            if (!res) {
                return std::unexpected(res.error());
            }
            if ((*res)[http::field::etag] != "\"" + release.sha256 + "\"") {
                return fail(ClientErrc::version_gone,
                            "na serwerze zmieniło się wydanie programu; sprawdź aktualizacje jeszcze raz");
            }
            if (res->result() != http::status::partial_content || res->body().size() != last - done + 1) {
                return fail(ClientErrc::protocol,
                            "nowa wersja programu: HTTP " + std::to_string(res->result_int()));
            }
            out.write(res->body().data(), static_cast<std::streamsize>(res->body().size()));
            if (!out.flush()) {
                return fail(ClientErrc::disk, "nie da się zapisać nowej wersji programu");
            }
            done = last + 1;
            if (progress) {
                progress(done, release.size);
            }
        }
    }
    if (unpacking) {
        unpacking();
    }
    const auto hash = infra::sha256_file(zip);
    if (!hash || crypto::to_hex(*hash) != release.sha256) {
        fs::remove(zip, ec);
        return bad_release("uszkodzony plik, spróbuj ponownie");
    }
#ifdef __ANDROID__
    return {};
#else
    const fs::path fresh = dir / "new";
    fs::remove_all(fresh, ec);
    fs::create_directories(fresh, ec);
    archive::ExtractLimits limits;
    limits.timeout = std::chrono::minutes(10);
    const auto unpacked = archive::ArchiveExtractor(root_ / "es-extract.exe").extract(zip, fresh, limits);
    fs::remove(zip, ec);
    if (!unpacked) {
        return fail(ClientErrc::disk, "rozpakowanie nowej wersji: " + unpacked.error());
    }
    if (!fs::exists(fresh / "es-client.exe", ec) || !fs::exists(fresh / "es-launcher.exe", ec)) {
        return bad_release("brak programu w paczce");
    }
    return {};
#endif
}

}  // namespace es::cli::app
