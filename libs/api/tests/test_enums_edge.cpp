// R2-04, uzupełnienie: nazwy z granicy, które wyglądają jak poprawne, ale nimi nie są (bajty NUL, białe
// znaki, cudzysłowy, doklejone fragmenty), nigdy nie dają wartości domyślnej; to_string(parse(x)) jest
// identycznością.

#include "es/api/enums.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

using namespace es::api;

namespace {

template <class E>
void check_edge(std::string_view type_name) {
    INFO("enum: " << std::string(type_name));
    for (std::size_t i = 0; i < enum_count<E>; ++i) {
        const std::string name(to_string(static_cast<E>(i)));
        INFO("nazwa: " << name);
        const auto parsed = parse<E>(name);
        REQUIRE(parsed.has_value());
        CHECK(to_string(*parsed) == name);
        CHECK(static_cast<std::size_t>(*parsed) == i);
        CHECK_FALSE(parse<E>(name + std::string(1, '\0')).has_value());
        CHECK_FALSE(parse<E>(std::string(1, '\0') + name).has_value());
        CHECK_FALSE(parse<E>(name + "\n").has_value());
        CHECK_FALSE(parse<E>(name + "\r\n").has_value());
        CHECK_FALSE(parse<E>("\t" + name).has_value());
        CHECK_FALSE(parse<E>(name + "x").has_value());
        CHECK_FALSE(parse<E>(name + name).has_value());
        CHECK_FALSE(parse<E>("\"" + name + "\"").has_value());
    }
    CHECK_FALSE(parse<E>(std::string_view("a\0b", 3)).has_value());
    CHECK_FALSE(parse<E>("\xC3\x28").has_value());
    CHECK_FALSE(parse<E>("\xFF").has_value());
    CHECK_FALSE(parse<E>("null").has_value());
    CHECK_FALSE(parse<E>("none-such").has_value());
}

#define ES_TEST_EDGE_ENUM(Type, LIST) check_edge<Type>(#Type);

}  // namespace

TEST_CASE("Kazdy enum z granicy: znieksztalcone nazwy i identycznosc to_string(parse)",
          "[fast][enums][edge]") {
    ES_API_ENUMS(ES_TEST_EDGE_ENUM, ES_TEST_EDGE_ENUM)
}
