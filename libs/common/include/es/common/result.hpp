#pragma once

#include <expected>
#include <string>
#include <string_view>
#include <utility>

namespace es::common {

// Kody błędów bibliotek wspólnych. Kody na granicy serwer/klient (`ErrorCode`) są w es_api; es_common nie
// zależy od es_api, więc mapowanie robi warstwa wyżej.
enum class Errc {
    invalid_argument,
    invalid_utf8,
    invalid_path,
    duplicate_path,
    crypto_failure,
    random_failure,
};

[[nodiscard]] std::string_view to_string(Errc code) noexcept;

struct Error {
    Errc code;
    std::string message;
};

template <class T>
using Result = std::expected<T, Error>;

[[nodiscard]] inline std::unexpected<Error> fail(Errc code, std::string message) {
    return std::unexpected<Error>(Error{code, std::move(message)});
}

}  // namespace es::common
