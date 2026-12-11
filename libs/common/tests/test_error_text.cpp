// Tekst kodu błędu w UTF-8 (kategoria systemowa przez FormatMessageW, inne bez zmian).
#include "es/common/error_text.hpp"
#include "es/common/utf8.hpp"

#include <boost/asio/error.hpp>
#include <boost/system/error_code.hpp>
#include <catch2/catch_test_macros.hpp>

#include <system_error>

using es::common::error_text;
using es::common::is_valid_utf8;

TEST_CASE("error_text: kategoria systemowa daje poprawne UTF-8 bez kropki i nowej linii", "[fast][common]") {
    for (const int code : {2, 5, 109, 232}) {  // brak pliku, odmowa dostępu, potok zakończony, potok zamykany
        for (const std::string& t :
             {error_text(std::error_code(code, std::system_category())),
              error_text(boost::system::error_code(code, boost::system::system_category()))}) {
            INFO(code);
            CHECK_FALSE(t.empty());
            CHECK(is_valid_utf8(t));
            CHECK(t.back() != '.');
            CHECK(t.back() != '\n');
            CHECK(t.back() != '\r');
        }
    }
    CHECK(es::common::system_error_text(0x7FFF'FFF0) == "błąd systemu 2147483632");  // nieznany kod
}

TEST_CASE("error_text: inne kategorie bez zmian", "[fast][common]") {
    const std::error_code gen = std::make_error_code(std::errc::invalid_argument);
    CHECK(error_text(gen) == gen.message());
    const boost::system::error_code eof = boost::asio::error::eof;
    CHECK(error_text(eof) == eof.message());
}
