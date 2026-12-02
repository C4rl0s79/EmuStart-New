// R3-19 (decyzja 2026-12-01): pamięć serwera przy 200 połączeniach WebSocket; w budżecie (≤ 64 MiB przyrostu)
// limit `EventHubOptions::max_total` = 256. Serwer działa w osobnym procesie (ten sam program testów w trybie
// serwera), więc pomiar nie obejmuje klientów testu.
#include "server_fixture.hpp"

#include "es/net/events_client.hpp"

#include <windows.h>
// Po windows.h: psapi korzysta z jego typów.
#include <psapi.h>

#include <cstdlib>
#include <fstream>
#include <memory>
#include <thread>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

constexpr const char* kChildEnv = "ES_R3_19_SERVER_FILE";

std::size_t private_bytes(HANDLE process) {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof pmc;
    REQUIRE(GetProcessMemoryInfo(process,
                                 reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),  // NOLINT: API Win32
                                 sizeof pmc) != 0);
    return pmc.PrivateUsage;
}

std::string utf8(const std::wstring& w) {
    return fs::path(w).string();
}

}  // namespace

// Tryb serwera (uruchamiany tylko przez test niżej): serwer testowy, adres i pipe do pliku, czeka na plik
// `.stop`.
TEST_CASE("R3-19 serwer w osobnym procesie", "[.r3_19_server]") {
    const char* file = std::getenv(kChildEnv);  // NOLINT(concurrency-mt-unsafe): jeden wątek testu
    REQUIRE(file != nullptr);
    Fixture f;
    {
        std::ofstream out(fs::path(file).concat(".tmp"));
        out << f.port() << '\n' << utf8(f.pipe) << '\n';
    }
    fs::rename(fs::path(file).concat(".tmp"), file);
    const fs::path stop = fs::path(file).concat(".stop");
    for (int i = 0; i < 6000 && !fs::exists(stop); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

TEST_CASE("R3-19: 200 polaczen WebSocket w budzecie pamieci serwera, limit lacznie 256", "[client][budget]") {
    constexpr int kConnections = 200;
    constexpr int kPerDevice = 4;  // EventHubOptions::max_per_device (bez zmian)
    constexpr std::size_t kBudget = std::size_t{64} << 20U;
    const Dir dir;
    const fs::path info = dir.path / "serwer.txt";

    // Ten sam program w trybie serwera.
    wchar_t self[MAX_PATH];
    REQUIRE(GetModuleFileNameW(nullptr, self, MAX_PATH) > 0);
    std::wstring cmd = L"\"" + std::wstring(self) + L"\" \"[.r3_19_server]\"";
    REQUIRE(SetEnvironmentVariableW(L"ES_R3_19_SERVER_FILE", info.c_str()) != 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    REQUIRE(CreateProcessW(self, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                           &pi) != 0);
    REQUIRE(SetEnvironmentVariableW(L"ES_R3_19_SERVER_FILE", nullptr) != 0);
    const auto stop_child = [&] {
        std::ofstream(fs::path(info).concat(".stop")) << "stop";
        WaitForSingleObject(pi.hProcess, 30'000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    };
    for (int i = 0; i < 300 && !fs::exists(info); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    REQUIRE(fs::exists(info));
    std::uint16_t port = 0;
    std::string pipe_utf8;
    {
        std::ifstream in(info);
        in >> port >> pipe_utf8;
    }
    const std::wstring pipe = fs::path(pipe_utf8).wstring();

    // Urządzenia przez panel procesu serwera (obraz serwera = ten sam program testów).
    auto admin = ipc::PipeClient::connect(pipe, ipc::current_process_image(), std::chrono::seconds(5));
    REQUIRE(admin.has_value());
    const auto call = [&](bhttp::verb verb, const std::string& path, const std::string& body) {
        ipc::Request req{verb, "/api/v1/admin/" + path, 11};
        req.set(bhttp::field::content_type, "application/json");
        req.body() = body;
        req.prepare_payload();
        return admin->send(req).value();
    };
    std::vector<std::unique_ptr<app::Session>> sessions;
    for (int i = 0; i < kConnections / kPerDevice; ++i) {
        const auto code =
            api::parse_enroll_code_created(call(bhttp::verb::post, "enroll-codes", R"({"user_id":1})").body())
                .value();
        auto target = app::parse_enroll_uri(code.enroll_uri).value();
        target.endpoints.front().port = port;
        app::EnrollOptions o;
        o.http = quick();
        sessions.push_back(std::make_unique<app::Session>(
            app::enroll(target, {"alice", kHaslo, "Urz" + std::to_string(i)}, o).value(), quick()));
    }

    const std::size_t before = private_bytes(pi.hProcess);
    std::vector<std::unique_ptr<net::EventsClient>> conns;
    for (auto& s : sessions) {
        const auto& id = s->identity();
        const auto token = s->access_token().value();
        for (int k = 0; k < kPerDevice; ++k) {
            auto ws = std::make_unique<net::EventsClient>(std::vector<net::Endpoint>{{"127.0.0.1", port}},
                                                          id.spki_sha256, id.host);
            const auto ok = ws->connect(token);
            INFO("połączenie nr " << conns.size() + 1 << ": "
                                  << (ok ? std::string("ok") : ok.error().message));
            REQUIRE(ok.has_value());
            conns.push_back(std::move(ws));
        }
    }
    // Każde połączenie przyjęte (hello), a nie zamknięte limitem 1013.
    for (auto& ws : conns) {
        bool hello = false;
        for (int i = 0; i < 50 && !hello; ++i) {
            auto text = ws->read(std::chrono::milliseconds(100));
            REQUIRE(text.has_value());
            hello = *text && text->value().find(R"("type":"hello")") != std::string::npos;
        }
        REQUIRE(hello);
    }
    const std::size_t grown = private_bytes(pi.hProcess) - before;
    WARN("R3-19: " << conns.size() << " połączeń, przyrost pamięci prywatnej serwera " << (grown >> 10U)
                   << " KiB (" << (grown / conns.size() >> 10U) << " KiB na połączenie)");
    CHECK(grown <= kBudget);
    conns.clear();
    stop_child();
}
