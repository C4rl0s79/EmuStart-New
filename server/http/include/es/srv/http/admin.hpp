#pragma once

// Trasy panelu lokalnego `/api/v1/admin/...` (ADR 0019, admin-local.yaml) obsługiwane przez named pipe, nigdy
// przez TCP (`Dispatcher` zwraca 404 dla `/admin/*`). Wywołujący jest już sprawdzony przez `admin_ipc` (SID,
// sesja); `actor` = `local:<SID>`.

#include "es/srv/app/admin.hpp"
#include "es/srv/app/media.hpp"
#include "es/srv/gog/gog_auth.hpp"
#include "es/srv/gog/gog_sync.hpp"
#include "es/srv/gog/gog_verify.hpp"
#include "es/srv/gog_adopt/gog_adopt.hpp"

#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>

#include <string_view>

namespace es::srv::http {

class AdminDispatcher {
public:
    // `gog` = nullptr: trasy `/admin/gog/*` zwracają 404; `sync` = nullptr: 404 dla `/admin/gog/sync`,
    // odłączenie bez anulowania zadań; `adopt` = nullptr: 404 dla `/admin/gog/adopt`.
    explicit AdminDispatcher(app::AdminService& admin, gog::GogAuth* gog = nullptr,
                             gog::GogSync* sync = nullptr, gog_adopt::GogAdopt* adopt = nullptr,
                             gog::GogVerify* verify = nullptr, app::MediaService* media = nullptr) noexcept
        : admin_(&admin), gog_(gog), sync_(sync), adopt_(adopt), verify_(verify), media_(media) {}

    [[nodiscard]] boost::beast::http::response<boost::beast::http::string_body> handle(
        const boost::beast::http::request<boost::beast::http::string_body>& req, std::string_view actor);

private:
    app::AdminService* admin_;
    gog::GogAuth* gog_;
    gog::GogSync* sync_;
    gog_adopt::GogAdopt* adopt_;
    gog::GogVerify* verify_;    // nullptr: 404 dla `/admin/gog/verify`
    app::MediaService* media_;  // nullptr: 404 dla `/admin/gog/games/{id}/logo`
};

}  // namespace es::srv::http
