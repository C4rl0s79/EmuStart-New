#include "es/cli/app/library_sync.hpp"

#include "es/api/errors.hpp"

#include <boost/beast/http/verb.hpp>

#include <algorithm>
#include <iterator>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace es::cli::app {

namespace {

std::unexpected<ClientError> fail(ClientErrc code, std::string message) {
    return std::unexpected(ClientError{code, std::move(message)});
}

std::unexpected<ClientError> from_db(const db::DbError& e) {
    return fail(ClientErrc::storage, "baza klienta: " + e.message);
}

// Wiele delt jednej synchronizacji to kilka stron; więcej niż tyle oznacza zapętlony serwer.
constexpr int kMaxPages = 100'000;

}  // namespace

ClientResult<std::int64_t> LibrarySync::run(std::optional<std::int64_t> since) {
    const std::string base = "/api/v1/library?limit=5000";
    std::string target = since ? base + "&since=" + std::to_string(*since)  // sql-lint-allow: adres HTTP
                               : base;
    bool first = true;
    int resets = 0;
    for (int i = 0; i < kMaxPages; ++i) {
        auto res = session_->send(net::Request{boost::beast::http::verb::get, target, {}, std::nullopt});
        if (!res) {
            return std::unexpected(std::move(res.error()));
        }
        if (res->result_int() != 200) {
            return fail(ClientErrc::protocol,
                        "biblioteka: serwer odpowiedział " + std::to_string(res->result_int()));
        }
        auto page = api::parse_library_page(res->body());
        if (!page) {
            return fail(ClientErrc::protocol, "biblioteka: odpowiedź spoza kontraktu");
        }
        // `reset` (dziennik przycięty, baza serwera inna) nie niesie danych: migawka od początku.
        if (page->reset) {
            if (++resets > 3) {
                return fail(ClientErrc::protocol, "biblioteka: serwer ciągle każe zacząć od nowa");
            }
            since.reset();
            first = true;
            target = base;
            continue;
        }
        // Pierwsza strona migawki zastępuje lokalną kopię (i kasuje `rev`, więc przerwana migawka rusza od
        // nowa).
        const bool full = first && !since;
        if (full && before_full_) {
            if (auto ready = before_full_(); !ready) {
                return std::unexpected(std::move(ready.error()));
            }
        }
        if (auto saved = cache_->apply(*page, full); !saved) {
            return from_db(saved.error());
        }
        if (!page->next_cursor) {
            refresh_releases(page->rev);
            return page->rev;
        }
        first = false;
        target = base + "&cursor=" + *page->next_cursor;  // sql-lint-allow: adres HTTP, nie SQL
    }
    return fail(ClientErrc::protocol, "biblioteka: zbyt wiele stron");
}

void LibrarySync::refresh_releases(std::int64_t rev) {
    if (const auto current = cache_->releases_current(rev); !current || *current) {
        return;
    }
    std::vector<api::GameRelease> all;
    std::int64_t since = 0;
    for (int i = 0; i < kMaxPages; ++i) {
        const auto res =
            session_->send(net::Request{boost::beast::http::verb::get,
                                        "/api/v1/library/releases?since=" + std::to_string(since),
                                        {},
                                        std::nullopt});
        if (!res || res->result_int() != 200) {
            return;  // starszy serwer nie łączy wydań
        }
        auto page = api::parse_release_page(res->body());
        if (!page || (page->more && page->rev <= since) || all.size() > 1'000'000) {
            return;
        }
        since = page->rev;
        std::ranges::move(page->items, std::back_inserter(all));
        if (!page->more) {
            std::ignore = cache_->set_releases(all, rev);
            return;
        }
    }
}

ClientResult<std::int64_t> LibrarySync::sync() {
    auto rev = cache_->rev();
    if (!rev) {
        return from_db(rev.error());
    }
    return run(*rev);
}

ClientResult<std::int64_t> LibrarySync::on_hello(const api::HelloEvent& hello) {
    auto rev = cache_->rev();
    if (!rev) {
        return from_db(rev.error());
    }
    if (hello.server_id != session_->identity().server_id || (*rev && hello.server_rev < **rev)) {
        return run(std::nullopt);
    }
    if (*rev && hello.server_rev == **rev) {
        refresh_releases(**rev);  // program zaktualizowany później niż serwer
        return **rev;
    }
    return run(*rev);
}

ClientResult<std::int64_t> LibrarySync::on_delta(const api::LibraryDeltaEvent& delta) {
    auto rev = cache_->rev();
    if (!rev) {
        return from_db(rev.error());
    }
    if (*rev && delta.rev <= **rev) {
        return **rev;  // już mamy
    }
    if (!*rev || delta.from_rev != **rev) {
        return sync();  // luka albo brak migawki
    }
    const api::LibraryPage page{delta.rev, delta.rev, false, delta.upserts, delta.deletes, std::nullopt};
    if (auto saved = cache_->apply(page, false); !saved) {
        return from_db(saved.error());
    }
    // Dołączone wydanie znika z listy (`deletes`), odłączone na nią wraca.
    const auto known = cache_->has_release(delta.upserts);
    if (!delta.deletes.empty() || !known || *known) {
        refresh_releases(delta.rev);
    }
    return delta.rev;
}

ClientResult<EventsState> pump_event(net::EventsClient& events, LibrarySync& sync,
                                     std::chrono::milliseconds timeout) {
    auto frame_text = events.read(timeout);
    if (!frame_text) {
        const auto code = events.close_code();
        const ClientErrc errc = code == api::ws_close::device_revoked ? ClientErrc::rejected
                                : code == api::ws_close::unauthorized ? ClientErrc::token_expired
                                                                      : ClientErrc::network;
        return fail(errc, frame_text.error().message);
    }
    if (!*frame_text) {
        return EventsState::running;
    }
    auto frame = api::parse_event_frame(**frame_text, api::kMaxServerFrame);
    if (!frame) {
        return fail(ClientErrc::protocol, "kanał zdarzeń: ramka spoza kontraktu");
    }
    ClientResult<std::int64_t> synced = 0;
    if (const auto* ping = std::get_if<api::PingEvent>(&frame->data)) {
        const api::EventFrame pong{frame->seq, api::PongEvent{ping->t}};
        if (auto sent = events.send(api::to_json(pong)); !sent) {
            return fail(ClientErrc::network, sent.error().message);
        }
    } else if (const auto* hello = std::get_if<api::HelloEvent>(&frame->data)) {
        synced = sync.on_hello(*hello);
    } else if (const auto* delta = std::get_if<api::LibraryDeltaEvent>(&frame->data)) {
        synced = sync.on_delta(*delta);
    } else if (std::holds_alternative<api::ResyncHintEvent>(frame->data)) {
        synced = sync.sync();
    } else if (std::holds_alternative<api::DeviceRevokedEvent>(frame->data)) {
        return EventsState::revoked;
    }
    if (!synced) {
        return std::unexpected(std::move(synced.error()));
    }
    return EventsState::running;
}

}  // namespace es::cli::app
