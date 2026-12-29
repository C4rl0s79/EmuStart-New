#pragma once

// Odczyt odpowiedzi HTTP z limitem bezczynności (5d-24): `timeout` liczony od ostatnich danych, nie od
// początku pobierania — duża treść na wolnym łączu nie jest błędem, cisza serwera jest.

#include <boost/asio/as_tuple.hpp>
#include <boost/asio/awaitable.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <boost/beast/core/stream_traits.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/system/error_code.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace es::net::detail {

template <class Stream, class Buffer, class Parser>
boost::asio::awaitable<boost::system::error_code> read_response(
    Stream& stream, Buffer& buffer, Parser& parser, std::chrono::milliseconds timeout,
    std::chrono::milliseconds total = {},
    const std::function<void(std::uint64_t, std::uint64_t)>& progress = {}) {
    buffer.reserve(std::size_t{64} * 1024);  // pusty bufor Beast czyta i zapisuje do pliku po 512 bajtów
    const auto end = std::chrono::steady_clock::now() + total;
    while (!parser.is_done()) {
        const auto quiet = std::chrono::steady_clock::now() + timeout;
        boost::beast::get_lowest_layer(stream).expires_at(total.count() > 0 && end < quiet ? end : quiet);
        auto [ec, n] = co_await boost::beast::http::async_read_some(
            stream, buffer, parser, boost::asio::as_tuple(boost::asio::use_awaitable));
        if (ec) {
            co_return ec;
        }
        if (const auto size = parser.content_length(); progress && size && parser.get().result_int() == 200) {
            progress(*size - parser.content_length_remaining().value_or(0), *size);
        }
    }
    co_return boost::system::error_code{};
}

}  // namespace es::net::detail
