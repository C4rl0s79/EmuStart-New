#pragma once

// Trasy panelu lokalnego `/api/v1/admin/...` (ADR 0019, admin-local.yaml) obsługiwane przez named pipe, nigdy
// przez TCP (`Dispatcher` zwraca 404 dla `/admin/*`). Wywołujący jest już sprawdzony przez `admin_ipc` (SID,
// sesja); `actor` = `local:<SID>`.

#include "es/srv/app/admin.hpp"
#include "es/srv/app/media.hpp"
#include "es/srv/emu/emulator_admin.hpp"
#include "es/srv/gog/gog_auth.hpp"
#include "es/srv/gog/gog_sync.hpp"
#include "es/srv/gog/gog_verify.hpp"

#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>

#include <expected>
#include <functional>
#include <string>
#include <string_view>

namespace es::srv::http {

class WebPortal;

class AdminDispatcher {
public:
    // `gog` = nullptr: trasy `/admin/gog/*` zwracają 404; `sync` = nullptr: 404 dla `/admin/gog/sync`,
    // odłączenie bez anulowania zadań.
    explicit AdminDispatcher(app::AdminService& admin, gog::GogAuth* gog = nullptr,
                             gog::GogSync* sync = nullptr, gog::GogVerify* verify = nullptr,
                             app::MediaService* media = nullptr) noexcept
        : admin_(&admin), gog_(gog), sync_(sync), verify_(verify), media_(media) {}

    // Bez wywołania: trasy `/admin/emulators` zwracają 404.
    void set_emulators(emu::EmulatorAdmin* emulators) noexcept { emulators_ = emulators; }

    // Bez wywołania: trasy `/admin/web*` zwracają 404.
    void set_portal(WebPortal* portal) noexcept { portal_ = portal; }

    void set_server_control(std::function<std::expected<std::string, std::string>()> on_reload,
                            std::function<void()> on_restart) noexcept {
        on_reload_ = std::move(on_reload);
        on_restart_ = std::move(on_restart);
    }

    // Bez wywołania: `/admin/server/listen` zwraca 404.
    void set_listen_control(
        std::function<api::ServerListen()> get,
        std::function<std::expected<void, std::string>(const api::ServerListenChange&)> set) noexcept {
        listen_ = std::move(get);
        set_listen_ = std::move(set);
    }

    // Bez wywołania: `/admin/server/update` zwraca 404.
    void set_update_control(std::function<api::ServerUpdate()> get,
                            std::function<std::expected<void, std::string>()> install) noexcept {
        update_ = std::move(get);
        install_update_ = std::move(install);
    }

    [[nodiscard]] boost::beast::http::response<boost::beast::http::string_body> handle(
        const boost::beast::http::request<boost::beast::http::string_body>& req, std::string_view actor);

private:
    app::AdminService* admin_;
    gog::GogAuth* gog_;
    gog::GogSync* sync_;
    gog::GogVerify* verify_;    // nullptr: 404 dla `/admin/gog/verify`
    app::MediaService* media_;  // nullptr: 404 dla `/admin/gog/games/{id}/logo`
    emu::EmulatorAdmin* emulators_ = nullptr;
    WebPortal* portal_ = nullptr;
    std::function<std::expected<std::string, std::string>()> on_reload_;
    std::function<void()> on_restart_;
    std::function<api::ServerListen()> listen_;
    std::function<std::expected<void, std::string>(const api::ServerListenChange&)> set_listen_;
    std::function<api::ServerUpdate()> update_;
    std::function<std::expected<void, std::string>()> install_update_;
};

}  // namespace es::srv::http
