// Serwer i klient pipe w jednym procesie (ADR 0019): wymiana żądań, odrzucanie wywołujących, podszycie,
// limity.
#include "es/srv/admin_ipc/pipe.hpp"

#include <boost/beast/http/field.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <future>
#include <random>
#include <set>
#include <string>
#include <thread>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h musi być pierwszy
#include <aclapi.h>
#include <sddl.h>

using namespace es::srv::admin_ipc;
using namespace std::chrono_literals;

namespace {

std::wstring unique_pipe_name() {
    std::random_device rd;
    return L"\\\\.\\pipe\\es-admin-test-" + std::to_wstring(rd()) + L"-" + std::to_wstring(rd());
}

ServerOptions test_options(std::wstring name) {
    ServerOptions o;
    o.pipe_name = std::move(name);
    o.instances = 2;
    // Test działa też w CI, gdzie proces nie jest w sesji konsoli: „konsolą” jest sesja testu.
    o.console_session = [] { return current_process_session(); };
    return o;
}

Response echo(const Request& req, const LocalCaller& caller) {
    Response res{http::status::ok, 11};
    res.set(http::field::content_type, "text/plain");
    res.body() = std::string(req.method_string()) + " " + std::string(req.target()) + " " + req.body() + " " +
                 caller.sid;
    return res;
}

Request get(std::string target, std::string body = {}) {
    Request req{body.empty() ? http::verb::get : http::verb::post, target, 11};
    req.set(http::field::host, "localpipe");
    req.body() = std::move(body);
    return req;
}

}  // namespace

TEST_CASE("Pipe: zadania i odpowiedzi w jednym polaczeniu (keep-alive)", "[fast][admin_ipc]") {
    const std::wstring name = unique_pipe_name();
    auto server = PipeServer::start(test_options(name), echo);
    REQUIRE(server.has_value());
    auto client = PipeClient::connect(name, current_process_image(), 2s);
    REQUIRE(client.has_value());
    const std::string sid = current_process_sid().value();
    for (int i = 0; i < 3; ++i) {
        auto res = client->send(get("/api/v1/admin/x", "b" + std::to_string(i)));
        REQUIRE(res.has_value());
        CHECK(res->result() == http::status::ok);
        CHECK(res->body() == "POST /api/v1/admin/x b" + std::to_string(i) + " " + sid);
    }
    CHECK((*server)->served() == 3);
    CHECK((*server)->rejected() == 0);
}

TEST_CASE("Pipe: druga instancja serwera pod ta sama nazwa nie startuje (FIRST_PIPE_INSTANCE)",
          "[fast][admin_ipc]") {
    const std::wstring name = unique_pipe_name();
    auto first = PipeServer::start(test_options(name), echo);
    REQUIRE(first.has_value());
    auto second = PipeServer::start(test_options(name), echo);
    REQUIRE_FALSE(second.has_value());
    CHECK(second.error().code == IpcErrc::pipe_taken);
}

TEST_CASE("Pipe: wywolujacy spoza konta serwera jest rozlaczany bez odpowiedzi", "[fast][admin_ipc]") {
    const std::wstring name = unique_pipe_name();
    ServerOptions o = test_options(name);
    o.server_sid = "S-1-5-18";  // reguła oczekuje SYSTEM; DACL nadal wpuszcza konto procesu testu
    auto server = PipeServer::start(o, echo);
    REQUIRE(server.has_value());
    auto client = PipeClient::connect(name, current_process_image(), 2s);
    REQUIRE(client.has_value());
    auto res = client->send(get("/api/v1/admin/x"));
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == IpcErrc::closed);
    CHECK((*server)->served() == 0);
    for (int i = 0; i < 100 && (*server)->rejected() == 0; ++i) {
        std::this_thread::sleep_for(10ms);
    }
    CHECK((*server)->rejected() == 1);
}

TEST_CASE("Pipe: wywolujacy z innej sesji niz konsola jest rozlaczany", "[fast][admin_ipc]") {
    const std::wstring name = unique_pipe_name();
    ServerOptions o = test_options(name);
    o.console_session = [] { return current_process_session() + 1; };
    auto server = PipeServer::start(o, echo);
    REQUIRE(server.has_value());
    auto client = PipeClient::connect(name, current_process_image(), 2s);
    REQUIRE(client.has_value());
    auto res = client->send(get("/api/v1/admin/x"));
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == IpcErrc::closed);
}

TEST_CASE("Pipe: klient odrzuca serwer o innym obrazie procesu (podszycie)", "[fast][admin_ipc]") {
    const std::wstring name = unique_pipe_name();
    auto server = PipeServer::start(test_options(name), echo);
    REQUIRE(server.has_value());
    auto client = PipeClient::connect(name, "C:\\Program Files\\EmuStart\\es-server.exe", 2s);
    REQUIRE_FALSE(client.has_value());
    CHECK(client.error().code == IpcErrc::server_identity);
    // Istniejący, ale inny plik (porównanie ścieżek NT, nie tylko „plik nie istnieje”).
    auto other = PipeClient::connect(name, "C:\\Windows\\System32\\cmd.exe", 2s);
    REQUIRE_FALSE(other.has_value());
    CHECK(other.error().code == IpcErrc::server_identity);
    CHECK((*server)->served() == 0);
}

TEST_CASE("Pipe: brak serwera i limit tresci", "[fast][admin_ipc]") {
    auto none = PipeClient::connect(unique_pipe_name(), current_process_image(), 200ms);
    REQUIRE_FALSE(none.has_value());
    CHECK(none.error().code == IpcErrc::not_running);

    const std::wstring name = unique_pipe_name();
    ServerOptions o = test_options(name);
    o.max_body_bytes = 1024;
    auto server = PipeServer::start(o, echo);
    REQUIRE(server.has_value());
    auto client = PipeClient::connect(name, current_process_image(), 2s);
    REQUIRE(client.has_value());
    auto res = client->send(get("/api/v1/admin/x", std::string(2048, 'x')));
    REQUIRE(res.has_value());
    CHECK(res->result() == http::status::payload_too_large);
    CHECK(res->at(http::field::content_type) == "application/problem+json");
}

TEST_CASE("Pipe 8-114: serwer bez odpowiedzi - klient nie czeka bez konca", "[fast][admin_ipc]") {
    const std::wstring name = unique_pipe_name();
    std::promise<void> release;
    auto server = PipeServer::start(test_options(name), [gate = release.get_future().share()](
                                                            const Request& req, const LocalCaller& caller) {
        gate.wait();
        return echo(req, caller);
    });
    REQUIRE(server.has_value());
    auto client = PipeClient::connect(name, current_process_image(), 2s);
    REQUIRE(client.has_value());
    const auto res = client->send(get("/api/v1/admin/x"), 200ms);
    release.set_value();
    REQUIRE_FALSE(res.has_value());
    CHECK(res.error().code == IpcErrc::timeout);
    // 8-118: spóźniona odpowiedź nie trafia do następnego pytania; panel łączy się od nowa.
    CHECK_FALSE(client->send(get("/api/v1/admin/y")).has_value());
}

TEST_CASE("Pipe: wyjatek w obsludze daje 500, a stop konczy oczekujace watki", "[fast][admin_ipc]") {
    const std::wstring name = unique_pipe_name();
    auto server = PipeServer::start(test_options(name), [](const Request&, const LocalCaller&) -> Response {
        throw std::runtime_error("x");
    });
    REQUIRE(server.has_value());
    auto client = PipeClient::connect(name, current_process_image(), 2s);
    REQUIRE(client.has_value());
    auto res = client->send(get("/api/v1/admin/x"));
    REQUIRE(res.has_value());
    CHECK(res->result() == http::status::internal_server_error);
    const auto t0 = std::chrono::steady_clock::now();
    (*server)->stop();
    CHECK(std::chrono::steady_clock::now() - t0 < 3s);
}

TEST_CASE("Pipe: system zapisal DACL tylko z kontem serwera i SYSTEM", "[fast][admin_ipc]") {
    const std::wstring name = unique_pipe_name();
    auto server = PipeServer::start(test_options(name), echo);
    REQUIRE(server.has_value());
    HANDLE h = CreateFileW(name.c_str(), READ_CONTROL, 0, nullptr, OPEN_EXISTING,
                           SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    PSECURITY_DESCRIPTOR sd = nullptr;
    REQUIRE(GetSecurityInfo(h, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, nullptr,
                            nullptr, &sd) == ERROR_SUCCESS);
    LPWSTR text = nullptr;
    REQUIRE(ConvertSecurityDescriptorToStringSecurityDescriptorW(sd, SDDL_REVISION_1,
                                                                 DACL_SECURITY_INFORMATION, &text, nullptr));
    const std::wstring got(text);
    LocalFree(text);
    LocalFree(sd);
    CloseHandle(h);
    // System zapisuje znane konta skrótami (SY, LA, NS...), więc porównujemy zbiory pełnych SID-ów: każdy
    // wpis ACE zamieniony z powrotem na SID przez ConvertStringSidToSidW (rozumie skróty i pełne SID-y).
    CHECK(got.starts_with(L"D:P"));
    std::set<std::string> trustees;
    std::size_t aces = 0;
    for (std::size_t open = got.find(L'('); open != std::wstring::npos; open = got.find(L'(', open + 1)) {
        const std::size_t close = got.find(L')', open);
        REQUIRE(close != std::wstring::npos);
        const std::wstring ace = got.substr(open + 1, close - open - 1);
        CHECK(ace.starts_with(L"A;"));  // tylko wpisy zezwalające
        const std::wstring trustee = ace.substr(ace.rfind(L';') + 1);
        PSID psid = nullptr;
        REQUIRE(ConvertStringSidToSidW(trustee.c_str(), &psid));
        LPWSTR full = nullptr;
        REQUIRE(ConvertSidToStringSidW(psid, &full));
        const std::wstring wfull(full);
        std::string ascii;  // SID w postaci tekstowej to wyłącznie ASCII
        for (const wchar_t c : wfull) {
            ascii.push_back(static_cast<char>(c));
        }
        trustees.insert(ascii);
        LocalFree(full);
        LocalFree(psid);
        ++aces;
    }
    std::set<std::string> expected = {current_process_sid().value(), "S-1-5-18"};
    CHECK(trustees == expected);
    CHECK(aces == expected.size());
}

TEST_CASE("Pipe: wielokrotne open_events i natychmiastowe niszczenie bez zakleszczenia",
          "[fast][admin_ipc]") {
    const std::wstring name = unique_pipe_name();
    auto o = test_options(name);
    o.instances = 4;
    o.events = [](EventsChannel& ch) {
        while (!ch.stopping() && ch.poll()) {
            std::this_thread::sleep_for(20ms);
        }
    };
    auto server = PipeServer::start(std::move(o), echo);
    REQUIRE(server.has_value());

    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; ++i) {
        auto client = PipeClient::connect(name, current_process_image(), 2s);
        REQUIRE(client.has_value());
        auto ev = client->open_events();
        REQUIRE(ev.has_value());
        // Natychmiastowe wyjście z zakresu niszczy Events (musi przerwać ReadFile bez czekania).
    }
    CHECK(std::chrono::steady_clock::now() - t0 < 3s);
}
