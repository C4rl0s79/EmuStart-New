#include "es/common/result.hpp"

namespace es::common {

std::string_view to_string(Errc code) noexcept {
    switch (code) {
        case Errc::invalid_argument:
            return "invalid_argument";
        case Errc::invalid_utf8:
            return "invalid_utf8";
        case Errc::invalid_path:
            return "invalid_path";
        case Errc::duplicate_path:
            return "duplicate_path";
        case Errc::crypto_failure:
            return "crypto_failure";
        case Errc::random_failure:
            return "random_failure";
    }
    return "unknown";
}

}  // namespace es::common
