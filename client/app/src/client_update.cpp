#include "es/cli/app/client_update.hpp"

#include "es/archive/archive_extractor.hpp"
#include "es/cli/infra/package_files.hpp"
#include "es/cli/infra/self_update.hpp"
#include "es/common/version.hpp"
#include "es/crypto/ed25519.hpp"
#include "es/crypto/hex.hpp"

#include <boost/beast/http/field.hpp>
#include <boost/beast/http/verb.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <span>
#include <system_error>
#include <utility>

namespace es::cli::app {

namespace {

namespace fs = std::filesystem;
namespace http = boost::beast::http;
namespace json = boost::json;

constexpr std::uint64_t kMaxZip = 1ULL << 30U;
constexpr std::string_view kRoute = "/api/v1/client/windows/";

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

std::unexpected<ClientError> bad_release(const char* what) {
    return fail(ClientErrc::protocol, std::string("nowa wersja programu odrzucona: ") + what);
}

std::optional<json::object> object_of(std::string_view text) {
    boost::system::error_code ec;
    json::value v = json::parse(text, ec);
    return ec || !v.is_object() ? std::nullopt : std::optional(std::move(v.get_object()));
}

std::string text(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    return v != nullptr && v->is_string() ? std::string(v->get_string()) : std::string{};
}

std::int64_t number(const json::object& o, std::string_view key) {
    const json::value* v = o.if_contains(key);
    return v != nullptr && v->is_int64() ? v->get_int64() : -1;
}

}  // namespace

std::optional<ProgramVersion> parse_version(std::string_view text) {
    ProgramVersion out{};
    const char* p = text.data();
    const char* const end = p + text.size();
    for (std::size_t i = 0; i < out.size(); ++i) {
        if (i > 0) {
            if (p == end || *p != '.') {
                return std::nullopt;
            }
            ++p;
        }
        const auto r = std::from_chars(p, end, out.at(i));
        if (r.ec != std::errc{}) {
            return std::nullopt;
        }
        p = r.ptr;
    }
    return p == end ? std::optional(out) : std::nullopt;
}

ClientResult<ClientRelease> parse_client_release(std::string_view body, std::string_view key_hex) {
    const auto outer = object_of(body);
    if (!outer) {
        return bad_release("zły opis");
    }
    const std::string signed_text = text(*outer, "release");
    const auto signature = crypto::from_hex(text(*outer, "signature"));
    const auto key = crypto::from_hex(key_hex);
    if (!signature || !key ||
        !crypto::ed25519_verify(
            *key,
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bajty podpisanego tekstu
            std::span(reinterpret_cast<const std::uint8_t*>(signed_text.data()), signed_text.size()),
            *signature)) {
        return bad_release("zły podpis");
    }
    const auto release = object_of(signed_text);
    if (!release || number(*release, "api") != 1 || text(*release, "product") != "es-client" ||
        text(*release, "platform") != "windows") {
        return bad_release("to nie jest program dla tego komputera");
    }
    const std::int64_t size = number(*release, "size");
    ClientRelease out{text(*release, "version"), static_cast<std::uint64_t>(size), text(*release, "sha256")};
    if (!parse_version(out.version) || !crypto::sha256_from_hex(out.sha256) || size <= 0 ||
        out.size > kMaxZip) {
        return bad_release("zły opis");
    }
    return out;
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
    const fs::path dir = infra::update_dir(root_);
    const fs::path zip = dir / (release.sha256 + ".zip");
    std::error_code ec;
    fs::create_directories(dir, ec);
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".zip" && it->path() != zip) {  // niedokończone starsze wydanie
            std::error_code busy;
            fs::remove(it->path(), busy);
        }
    }
    std::uint64_t done = infra::size_of(zip).value_or(0);
    if (done > release.size) {
        fs::remove(zip, ec);
        done = 0;
    }
    // ZIP, rozpakowane pliki i kopia poprzednich, z zapasem.
    const auto space = fs::space(dir, ec);
    if (!ec && space.available < release.size * 6) {
        return fail(ClientErrc::no_space, "za mało wolnego miejsca na nową wersję programu");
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
}

}  // namespace es::cli::app
