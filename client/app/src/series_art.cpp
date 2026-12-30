#include "es/cli/app/series_art.hpp"

#include "es/cli/app/media_sync.hpp"
#include "es/crypto/hash.hpp"
#include "es/crypto/hex.hpp"

#include <boost/beast/http/verb.hpp>

#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <system_error>
#include <utility>

namespace es::cli::app {

namespace {

namespace http = boost::beast::http;

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, "ilustracje serii: " + std::move(message)});
}

}  // namespace

SeriesArt::SeriesArt(std::filesystem::path images, std::filesystem::path index)
    : images_(std::move(images)), index_(std::move(index)) {
    std::ifstream in(index_, std::ios::binary);
    const std::string body{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (auto list = api::parse_series_art_list(body)) {
        items_ = std::move(list->items);
    }
}

std::string SeriesArt::file(const api::SeriesArtItem& item) {
    return crypto::to_hex(crypto::sha256("series-art\n" + item.id));
}

bool SeriesArt::present(const api::SeriesArtItem& item) const {
    std::error_code ec;
    return std::filesystem::exists(images_ / file(item), ec);
}

ClientResult<void> SeriesArt::refresh(Session& session) {
    auto res = session.send(net::Request{http::verb::get, "/api/v1/series-art", {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return fail(ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int()));
    }
    auto list = api::parse_series_art_list(res->body());
    if (!list) {
        return fail(ClientErrc::protocol, "lista spoza kontraktu");
    }
    if (list->items == items_) {
        return {};
    }
    if (!write_atomic(index_, res->body())) {
        return fail(ClientErrc::storage, "zapis listy nie powiódł się");
    }
    std::set<std::string> kept;
    for (const auto& i : list->items) {
        kept.insert(i.id);
    }
    for (const auto& old : items_) {
        if (!kept.contains(old.id)) {
            std::error_code ec;
            std::filesystem::remove(images_ / file(old), ec);
        }
    }
    items_ = std::move(list->items);
    return {};
}

ClientResult<SeriesArt::Got> SeriesArt::fetch(Session& session, const api::SeriesArtItem& item,
                                              const Decode& decode) {
    auto res = session.send(net::Request{http::verb::get, "/api/v1/series-art/" + item.id, {}, std::nullopt},
                            Session::Busy::yield);
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result() == http::status::too_many_requests) {
        return Got::limited;
    }
    if (res->result() == http::status::not_found) {
        return Got::skipped;
    }
    if (res->result_int() != 200) {
        return fail(ClientErrc::protocol, "serwer odpowiedział " + std::to_string(res->result_int()));
    }
    imgdec::DecodeRequest request;
    request.orig_max = 1408;
    const std::string& body = res->body();
    const auto image = decode(std::span(reinterpret_cast<const std::uint8_t*>(body.data()), body.size()),
                              request);  // NOLINT: bajty
    if (!image && image.error().code != imgdec::MediaErrc::invalid) {
        return fail(ClientErrc::storage, image.error().message);  // dekoder nie działa: nie pobierać reszty
    }
    if (!image || image->variants.empty()) {
        return Got::skipped;
    }
    const auto& bytes = image->variants.front().bytes;
    std::error_code ec;
    std::filesystem::create_directories(images_, ec);
    if (!write_atomic(images_ / file(item),
                      {reinterpret_cast<const char*>(bytes.data()), bytes.size()})) {  // NOLINT: bajty
        return fail(ClientErrc::storage, "zapis pliku nie powiódł się");
    }
    return Got::saved;
}

}  // namespace es::cli::app
