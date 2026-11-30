#pragma once

// Panel lokalny po named pipe (ADR 0019, docs/api/admin-local.yaml „Transport i dostęp”): serwer z kontrolami
// wywołującego i HTTP/1.1, klient dla es-admin ze sprawdzeniem procesu serwera. Tylko Windows.

#include "es/srv/admin_ipc/caller.hpp"

#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace es::srv::admin_ipc {

namespace http = boost::beast::http;
using Request = http::request<http::string_body>;
using Response = http::response<http::string_body>;

inline constexpr std::wstring_view kDefaultPipeName = L"\\\\.\\pipe\\es-server-admin";
inline constexpr unsigned kMaxInstances = 4;
inline constexpr std::size_t kMaxHeaderBytes = std::size_t{16} * 1024U;
inline constexpr std::size_t kMaxBodyBytes =
    std::size_t{16} * 1024U * 1024U;  // największy x-es-max-body panelu

enum class IpcErrc {
    pipe_taken,       // nazwa pipe zajęta przez inny proces (FILE_FLAG_FIRST_PIPE_INSTANCE)
    not_running,      // serwer nie nasłuchuje
    timeout,          // wszystkie instancje zajęte do końca limitu czasu
    server_identity,  // proces po drugiej stronie pipe nie jest oczekiwanym serwerem
    closed,           // serwer rozłączył (np. odrzucony wywołujący) albo przerwał odpowiedź
    protocol,         // niepoprawna odpowiedź HTTP
    os_error,         // inny błąd systemu
};

struct IpcError {
    IpcErrc code = IpcErrc::os_error;
    unsigned long os_error = 0;  // GetLastError, gdy dotyczy
    std::string message;
};

template <class T>
using IpcResult = std::expected<T, IpcError>;

struct LocalCaller {
    std::string sid;
    std::uint32_t session = 0;
};

// Obsługa żądania po pozytywnej kontroli wywołującego. Wyjątek → 500 problem+json.
using Handler = std::function<Response(const Request&, const LocalCaller&)>;

struct ServerOptions {
    std::wstring pipe_name{kDefaultPipeName};
    unsigned instances = kMaxInstances;  // 1..4
    // SID konta serwera dla reguły kontroli; puste = konto bieżącego procesu (produkcja). DACL zawsze
    // wpuszcza konto procesu serwera, ten SID, SID-y dodatkowe i SYSTEM.
    std::string server_sid;
    std::vector<std::string> extra_sids;
    // Sesja konsoli; puste = WTSGetActiveConsoleSessionId (produkcja). Testy podają własną sesję.
    std::function<std::uint32_t()> console_session;
    std::size_t max_header_bytes = kMaxHeaderBytes;
    std::size_t max_body_bytes = kMaxBodyBytes;
    std::function<void(std::string_view)> log;  // zdarzenia bez danych żądań
};

class PipeServer {
public:
    // Tworzy wszystkie instancje od razu (pierwsza z FILE_FLAG_FIRST_PIPE_INSTANCE) i trzyma je otwarte przez
    // cały czas działania, więc obcy proces nie przejmie nazwy między połączeniami.
    [[nodiscard]] static IpcResult<std::unique_ptr<PipeServer>> start(ServerOptions options, Handler handler);

    PipeServer(const PipeServer&) = delete;
    PipeServer& operator=(const PipeServer&) = delete;
    ~PipeServer();

    void stop() noexcept;  // przerywa oczekiwanie i trwające połączenia, czeka na wątki

    [[nodiscard]] std::uint64_t rejected() const noexcept;  // odrzuceni wywołujący
    [[nodiscard]] std::uint64_t served() const noexcept;    // obsłużone żądania

    struct Impl;

private:
    explicit PipeServer(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

class PipeClient {
public:
    // Łączy się z poziomem SECURITY_IDENTIFICATION (serwer nie może działać jako klient) i sprawdza, że
    // proces serwera ma obraz `expected_server_image` (porównanie pełnych ścieżek bez wielkości liter).
    [[nodiscard]] static IpcResult<PipeClient> connect(std::wstring_view pipe_name,
                                                       const std::filesystem::path& expected_server_image,
                                                       std::chrono::milliseconds timeout);

    PipeClient(PipeClient&& other) noexcept;
    PipeClient& operator=(PipeClient&& other) noexcept;
    PipeClient(const PipeClient&) = delete;
    PipeClient& operator=(const PipeClient&) = delete;
    ~PipeClient();

    [[nodiscard]] IpcResult<Response> send(Request request);

    struct Impl;

private:
    explicit PipeClient(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

// SID użytkownika bieżącego procesu ("S-1-5-21-...").
[[nodiscard]] IpcResult<std::string> current_process_sid();
// Sesja bieżącego procesu (ProcessIdToSessionId).
[[nodiscard]] std::uint32_t current_process_session();
// Pełna ścieżka obrazu bieżącego procesu.
[[nodiscard]] std::filesystem::path current_process_image();

}  // namespace es::srv::admin_ipc
