#include "es/api/errors.hpp"

namespace es::api {

int http_status(ErrorCode code) noexcept {
    switch (code) {
        case ErrorCode::bad_request:
            return 400;  // także 415 i 416 (wybiera warstwa HTTP)
        case ErrorCode::validation_failed:
        case ErrorCode::unsupported_format:
        case ErrorCode::non_canonical:
        case ErrorCode::invalid_path:
        case ErrorCode::hash_mismatch:
            return 422;
        case ErrorCode::unauthorized:
            return 401;
        case ErrorCode::forbidden:
            return 403;
        case ErrorCode::not_found:
        case ErrorCode::chunk_not_in_version:
            return 404;
        case ErrorCode::conflict:
        case ErrorCode::gog_auth_required:
            return 409;
        case ErrorCode::version_gone:
            return 410;
        case ErrorCode::limit_exceeded:  // także 431 dla nagłówków (wybiera warstwa HTTP)
        case ErrorCode::decompression_limit:
            return 413;
        case ErrorCode::rate_limited:
            return 429;
        case ErrorCode::internal:
            return 500;
        case ErrorCode::upstream_unavailable:
            return 502;
        case ErrorCode::insufficient_space:
            return 507;
    }
    return 500;
}

}  // namespace es::api
