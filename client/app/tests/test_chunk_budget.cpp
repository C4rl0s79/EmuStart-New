// 4h-3 (ARCHITECTURE §5): serwer wysyła chunk strumieniem po 1 MiB, więc 8 równoczesnych pobrań chunka 32 MiB
// nie trzyma 8 × 32 MiB w pamięci. Serwer działa w osobnym procesie (ten sam program testów w trybie
// serwera), więc pomiar nie obejmuje klientów testu.
#include "package_fixture.hpp"

#include "es/crypto/hex.hpp"

#include <windows.h>
// Po windows.h: psapi korzysta z jego typów.
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <fstream>
#include <thread>

using namespace es::cli;
using namespace es_cli_test;
namespace fs = std::filesystem;

namespace {

constexpr const char* kChildEnv = "ES_CHUNK_BUDGET_SERVER_FILE";
constexpr std::size_t kChunkBytes = std::size_t{32} << 20U;  // kMaxChunkSize

std::string big_chunk() {
    std::string s(kChunkBytes, '\0');
    for (std::size_t i = 0; i < s.size(); ++i) {
        s[i] = static_cast<char>((i * 2654435761U) >> 24U);
    }
    return s;
}

std::size_t private_bytes(HANDLE process) {
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof pmc;
    if (GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),  // NOLINT: API Win32
                             sizeof pmc) == 0) {
        return 0;
    }
    return pmc.PrivateUsage;
}

}  // namespace

// Tryb serwera (uruchamiany tylko przez test niżej): serwer testowy z pakietem `gog:7` (jeden chunk 32 MiB),
// adres i pipe do pliku, czeka na plik `.stop`.
TEST_CASE("Chunk 32 MiB: serwer w osobnym procesie", "[.chunk_budget_server]") {
    const char* file = std::getenv(kChildEnv);  // NOLINT(concurrency-mt-unsafe): jeden wątek testu
    REQUIRE(file != nullptr);
    Fixture f;
    publish(f, {TestFile{"duzy.bin", {big_chunk()}}}, "1");
    {
        std::ofstream out(fs::path(file).concat(".tmp"));
        out << f.port() << '\n' << fs::path(f.pipe).string() << '\n';
    }
    fs::rename(fs::path(file).concat(".tmp"), file);
    const fs::path stop = fs::path(file).concat(".stop");
    for (int i = 0; i < 6000 && !fs::exists(stop); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

TEST_CASE("Chunk 32 MiB: 8 pobran naraz w budzecie pamieci serwera", "[client][budget]") {
    constexpr int kClients = 8;
    constexpr std::size_t kBudget = std::size_t{64} << 20U;  // bez strumienia: 8 × 32 MiB = 256 MiB
    const Dir dir;
    const fs::path info = dir.path / "serwer.txt";

    wchar_t self[MAX_PATH];
    REQUIRE(GetModuleFileNameW(nullptr, self, MAX_PATH) > 0);
    std::wstring cmd = L"\"" + std::wstring(self) + L"\" \"[.chunk_budget_server]\"";
    REQUIRE(SetEnvironmentVariableW(L"ES_CHUNK_BUDGET_SERVER_FILE", info.c_str()) != 0);
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    REQUIRE(CreateProcessW(self, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                           &pi) != 0);
    REQUIRE(SetEnvironmentVariableW(L"ES_CHUNK_BUDGET_SERVER_FILE", nullptr) != 0);
    const auto stop_child = [&] {
        std::ofstream(fs::path(info).concat(".stop")) << "stop";
        WaitForSingleObject(pi.hProcess, 30'000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    };
    for (int i = 0; i < 600 && !fs::exists(info); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    REQUIRE(fs::exists(info));
    std::uint16_t port = 0;
    std::string pipe_utf8;
    {
        std::ifstream in(info);
        in >> port >> pipe_utf8;
    }

    // Urządzenie przez panel procesu serwera (obraz serwera = ten sam program testów).
    auto admin = ipc::PipeClient::connect(fs::path(pipe_utf8).wstring(), ipc::current_process_image(),
                                          std::chrono::seconds(5));
    REQUIRE(admin.has_value());
    ipc::Request req{bhttp::verb::post, "/api/v1/admin/enroll-codes", 11};
    req.set(bhttp::field::content_type, "application/json");
    req.body() = R"({"user_id":1})";
    req.prepare_payload();
    const auto code = api::parse_enroll_code_created(admin->send(req).value().body()).value();
    auto target = app::parse_enroll_uri(code.enroll_uri).value();
    target.endpoints.front().port = port;
    app::EnrollOptions o;
    o.http = quick();
    auto http = quick();
    http.max_response_bytes = kChunkBytes + (std::size_t{1} << 20U);
    app::Session session(app::enroll(target, {"alice", kHaslo, "Pomiar"}, o).value(), http);

    const auto index = session.send({bhttp::verb::get, "/api/v1/packages/gog:7/index", {}, {}});
    REQUIRE(index.has_value());
    REQUIRE(index->result() == bhttp::status::ok);
    const std::string url = "/api/v1/packages/gog:7/v/" +
                            es::crypto::to_hex(es::crypto::sha256(index->body())) + "/chunks/" +
                            es::crypto::to_hex(es::crypto::sha256(big_chunk()));

    const std::size_t before = private_bytes(pi.hProcess);
    std::atomic<bool> done{false};
    std::size_t peak = before;
    std::thread sampler([&] {
        while (!done.load()) {
            peak = std::max(peak, private_bytes(pi.hProcess));
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    std::atomic<int> ok{0};
    std::vector<std::thread> clients;
    for (int i = 0; i < kClients; ++i) {
        clients.emplace_back([&] {
            const auto res = session.send({bhttp::verb::get, url, {}, {}});
            if (res && res->result() == bhttp::status::ok && res->body().size() == kChunkBytes) {
                ok.fetch_add(1);
            }
        });
    }
    for (std::thread& t : clients) {
        t.join();
    }
    done = true;
    sampler.join();
    CHECK(ok.load() == kClients);
    const std::size_t grown = peak - before;
    WARN("4h-3: " << kClients << " pobrań chunka 32 MiB naraz, najwyższy przyrost pamięci prywatnej serwera "
                  << (grown >> 10U) << " KiB");
    CHECK(grown <= kBudget);
    stop_child();
}
