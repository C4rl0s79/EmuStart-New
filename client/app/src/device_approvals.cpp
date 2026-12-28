#include "es/cli/app/device_approvals.hpp"

#include <boost/beast/http/verb.hpp>

#include <utility>

namespace es::cli::app {

namespace {

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

}  // namespace

ClientResult<std::optional<std::vector<api::EnrollRequestInfo>>> DeviceApprovals::list() {
    auto res = session_->send(
        net::Request{boost::beast::http::verb::get, "/api/v1/devices/pending", {}, std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() == 403) {
        return std::optional<std::vector<api::EnrollRequestInfo>>{};
    }
    if (res->result_int() != 200) {
        return fail(ClientErrc::protocol,
                    "zgłoszenia urządzeń: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    auto list = api::parse_enroll_request_list(res->body());
    if (!list) {
        return fail(ClientErrc::protocol, "zgłoszenia urządzeń: odpowiedź spoza kontraktu");
    }
    return std::optional<std::vector<api::EnrollRequestInfo>>(std::move(list->items));
}

ClientResult<void> DeviceApprovals::decide(std::int64_t request_id, bool allow) {
    auto res = session_->send(net::Request{
        boost::beast::http::verb::post, "/api/v1/devices/pending/" + std::to_string(request_id) + "/decision",
        api::to_json(api::EnrollDecision{allow}), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 204) {
        return fail(res->result_int() == 404 ? ClientErrc::expired : ClientErrc::protocol,
                    "decyzja: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    return {};
}

ClientResult<api::DescriptionCandidates> DeviceApprovals::find_description(const std::string& game,
                                                                           const std::string& query) {
    auto res = session_->send(net::Request{boost::beast::http::verb::post,
                                           "/api/v1/games/" + game + "/description/search",
                                           api::to_json(api::DescriptionQuery{query}), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 200) {
        return fail(ClientErrc::protocol,
                    "wyszukiwanie opisu: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    auto found = api::parse_description_candidates(res->body());
    if (!found) {
        return fail(ClientErrc::protocol, "wyszukiwanie opisu: odpowiedź spoza kontraktu");
    }
    return std::move(*found);
}

ClientResult<void> DeviceApprovals::set_description(const std::string& game,
                                                    const api::DescriptionMatch& match) {
    auto res =
        session_->send(net::Request{boost::beast::http::verb::put, "/api/v1/games/" + game + "/description",
                                    api::to_json(match), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 204) {
        return fail(ClientErrc::protocol,
                    "poprawka opisu: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    return {};
}

ClientResult<void> DeviceApprovals::set_release(const std::string& game, const api::ReleaseFix& fix) {
    auto res =
        session_->send(net::Request{boost::beast::http::verb::put, "/api/v1/games/" + game + "/release",
                                    api::to_json(fix), std::nullopt});
    if (!res) {
        return std::unexpected(std::move(res.error()));
    }
    if (res->result_int() != 204) {
        return fail(ClientErrc::protocol,
                    "poprawka wydania: serwer odpowiedział " + std::to_string(res->result_int()));
    }
    return {};
}

}  // namespace es::cli::app
