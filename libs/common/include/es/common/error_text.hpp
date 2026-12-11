#pragma once

// Tekst kodu błędu w UTF-8. Na Windows `error_code::message()` kategorii systemowej (std i Boost) zwraca
// tekst w stronie kodowej systemu, a cały projekt traktuje tekst jako UTF-8 — stąd „Potok zosta? zako?czony”.

#include <string>
#include <string_view>

namespace es::common {

// Komunikat systemu dla kodu błędu Win32 (na innych systemach: `errno`), UTF-8, bez końcowej kropki i nowej
// linii.
[[nodiscard]] std::string system_error_text(int code);

// Dla kategorii „system” (std::system_category, boost::system::system_category) tekst z `system_error_text`,
// dla pozostałych (asio, ssl, generic, własne) `message()` bez zmian.
template <class ErrorCode>
[[nodiscard]] std::string error_text(const ErrorCode& ec) {
    if (std::string_view(ec.category().name()) == "system") {
        return system_error_text(ec.value());
    }
    return ec.message();
}

}  // namespace es::common
