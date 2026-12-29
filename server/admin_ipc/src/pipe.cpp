#include "es/srv/admin_ipc/pipe.hpp"

#include "es/api/dto.hpp"
#include "es/api/enums.hpp"
#include "es/common/error_text.hpp"
#include "es/common/utf8.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h musi być pierwszy
#include <boost/asio/buffer.hpp>
#include <boost/asio/error.hpp>
#include <boost/asio/io_context.hpp>
#include <boost/beast/core/buffers_to_string.hpp>
#include <boost/beast/core/flat_buffer.hpp>
#include <boost/beast/http/error.hpp>
#include <boost/beast/http/parser.hpp>
#include <boost/beast/http/read.hpp>
#include <boost/beast/http/write.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/system/system_error.hpp>
#include <sddl.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace es::srv::admin_ipc {

namespace net = boost::asio;
namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;

namespace {

// ----------------------------------------------------------------------------------------- uchwyty i błędy
struct HandleCloser {
    void operator()(HANDLE h) const noexcept {
        if (h != nullptr && h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
        }
    }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

std::unexpected<IpcError> os_fail(IpcErrc code, std::string what, DWORD err = GetLastError()) {
    return std::unexpected(IpcError{code, err, std::move(what) + " (błąd " + std::to_string(err) + ")"});
}

std::string narrow(std::wstring_view w) {
    auto r = common::utf16_to_utf8(
        std::u16string_view(reinterpret_cast<const char16_t*>(w.data()), w.size()));  // NOLINT
    return r ? std::move(*r) : std::string{};
}

std::wstring widen(std::string_view s) {
    auto r = common::utf8_to_utf16(s);
    return r ? std::wstring(reinterpret_cast<const wchar_t*>(r->data()), r->size())
             : std::wstring{};  // NOLINT
}

std::optional<std::string> sid_string(PSID sid) {
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(sid, &text)) {
        return std::nullopt;
    }
    std::string out = narrow(text);
    LocalFree(text);
    return out;
}

std::optional<std::string> token_user_sid(HANDLE token) {
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size == 0) {
        return std::nullopt;
    }
    std::vector<std::byte> buf(size);
    if (!GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
        return std::nullopt;
    }
    return sid_string(reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid);  // NOLINT: bufor TOKEN_USER
}

// ------------------------------------------------------------------------- strumień synchroniczny na HANDLE
// Spełnia SyncReadStream i SyncWriteStream z Asio, więc Beast czyta i pisze HTTP wprost po pipe.
class HandleStream {
public:
    explicit HandleStream(HANDLE h, HANDLE stop_event = nullptr, bool overlapped = false,
                          DWORD wait_ms = INFINITE) noexcept
        : h_(h),
          stop_event_(stop_event),
          overlapped_(overlapped || stop_event != nullptr),
          wait_ms_(wait_ms) {}

    // Wymagany przez `websocket::stream`, który tworzy na nim timer także dla operacji synchronicznych.
    // Kontekst nigdy nie jest uruchamiany: używane są tylko operacje synchroniczne.
    using executor_type = net::io_context::executor_type;
    [[nodiscard]] static executor_type get_executor() noexcept {
        static net::io_context unused;
        return unused.get_executor();
    }

    template <class MutableBufferSequence>
    std::size_t read_some(const MutableBufferSequence& buffers, boost::system::error_code& ec) {
        for (auto it = net::buffer_sequence_begin(buffers); it != net::buffer_sequence_end(buffers); ++it) {
            const net::mutable_buffer b = *it;
            if (b.size() == 0) {
                continue;
            }
            if (stop_event_ != nullptr && WaitForSingleObject(stop_event_, 0) == WAIT_OBJECT_0) {
                ec = boost::system::error_code(static_cast<int>(ERROR_OPERATION_ABORTED),
                                               boost::system::system_category());
                return 0;
            }
            DWORD got = 0;
            const DWORD want = static_cast<DWORD>(std::min<std::size_t>(b.size(), std::size_t{1} << 20U));
            BOOL ok = FALSE;
            DWORD e = ERROR_SUCCESS;
            if (overlapped_) {
                OVERLAPPED ov{};
                const UniqueHandle ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
                ov.hEvent = ev.get();
                ok = ReadFile(h_, b.data(), want, &got, &ov);
                finish_overlapped(ov, ok, got, e);
            } else {
                ok = ReadFile(h_, b.data(), want, &got, nullptr);
                e = ok ? ERROR_SUCCESS : GetLastError();
            }
            if (!ok) {
                if (e == ERROR_MORE_DATA) {
                    ec = {};
                    return got;
                }
                ec = (e == ERROR_BROKEN_PIPE || e == ERROR_PIPE_NOT_CONNECTED || e == ERROR_NO_DATA)
                         ? boost::system::error_code(net::error::eof)
                         : boost::system::error_code(static_cast<int>(e), boost::system::system_category());
                return got;
            }
            ec = got == 0 ? boost::system::error_code(net::error::eof) : boost::system::error_code{};
            return got;
        }
        ec = {};
        return 0;
    }

    template <class MutableBufferSequence>
    std::size_t read_some(const MutableBufferSequence& buffers) {
        boost::system::error_code ec;
        const std::size_t n = read_some(buffers, ec);
        if (ec) {
            throw boost::system::system_error(ec);
        }
        return n;
    }

    template <class ConstBufferSequence>
    std::size_t write_some(const ConstBufferSequence& buffers, boost::system::error_code& ec) {
        for (auto it = net::buffer_sequence_begin(buffers); it != net::buffer_sequence_end(buffers); ++it) {
            const net::const_buffer b = *it;
            if (b.size() == 0) {
                continue;
            }
            if (stop_event_ != nullptr && WaitForSingleObject(stop_event_, 0) == WAIT_OBJECT_0) {
                ec = boost::system::error_code(static_cast<int>(ERROR_OPERATION_ABORTED),
                                               boost::system::system_category());
                return 0;
            }
            DWORD put = 0;
            const DWORD want = static_cast<DWORD>(std::min<std::size_t>(b.size(), std::size_t{1} << 20U));
            BOOL ok = FALSE;
            DWORD e = ERROR_SUCCESS;
            if (overlapped_) {
                OVERLAPPED ov{};
                const UniqueHandle ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
                ov.hEvent = ev.get();
                ok = WriteFile(h_, b.data(), want, &put, &ov);
                finish_overlapped(ov, ok, put, e);
            } else {
                ok = WriteFile(h_, b.data(), want, &put, nullptr);
                e = ok ? ERROR_SUCCESS : GetLastError();
            }
            if (!ok) {
                ec = (e == ERROR_BROKEN_PIPE || e == ERROR_NO_DATA)
                         ? boost::system::error_code(net::error::broken_pipe)
                         : boost::system::error_code(static_cast<int>(e), boost::system::system_category());
                return put;
            }
            ec = {};
            return put;
        }
        ec = {};
        return 0;
    }

    template <class ConstBufferSequence>
    std::size_t write_some(const ConstBufferSequence& buffers) {
        boost::system::error_code ec;
        const std::size_t n = write_some(buffers, ec);
        if (ec) {
            throw boost::system::system_error(ec);
        }
        return n;
    }

    [[nodiscard]] HANDLE native_handle() const noexcept { return h_; }

private:
    void finish_overlapped(OVERLAPPED& ov, BOOL& ok, DWORD& count, DWORD& err) const noexcept {
        if (ok) {
            err = ERROR_SUCCESS;
            return;
        }
        err = GetLastError();
        if (err != ERROR_IO_PENDING) {
            return;
        }
        DWORD wait = WAIT_OBJECT_0;
        if (stop_event_ != nullptr) {
            const HANDLE waits[2] = {ov.hEvent, stop_event_};
            wait = WaitForMultipleObjects(2, waits, FALSE, wait_ms_);
        } else {
            wait = WaitForSingleObject(ov.hEvent, wait_ms_);
        }
        if (wait == WAIT_OBJECT_0) {
            ok = GetOverlappedResult(h_, &ov, &count, FALSE);
            err = ok ? ERROR_SUCCESS : GetLastError();
        } else {
            CancelIoEx(h_, &ov);
            GetOverlappedResult(h_, &ov, &count, TRUE);
            ok = FALSE;
            err = wait == WAIT_TIMEOUT ? WAIT_TIMEOUT : ERROR_OPERATION_ABORTED;
        }
    }

    HANDLE h_;
    HANDLE stop_event_ = nullptr;
    bool overlapped_ = false;
    DWORD wait_ms_ = INFINITE;
};

// Beast woła `teardown` przy zamknięciu WebSocket; pipe zamyka właściciel uchwytu.
void teardown(beast::role_type /*role*/, HandleStream& /*stream*/, boost::system::error_code& ec) {
    ec = {};
}

// Bajty czekające w pipe bez blokowania; false = pipe rozłączony.
bool pipe_available(HANDLE h, DWORD& avail) {
    avail = 0;
    return PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr) != 0;
}

using PipeWebSocket = websocket::stream<HandleStream>;

constexpr std::string_view kEventsTarget = "/api/v1/admin/events";

Response problem_response(api::ErrorCode code, std::string_view detail) {
    const api::Problem p = api::make_problem(code, detail);
    Response res{static_cast<http::status>(p.status), 11};
    res.set(http::field::content_type, "application/problem+json");
    res.body() = api::to_json(p);
    return res;
}

}  // namespace

// ------------------------------------------------------------------------------------------- funkcje
// pomocnicze
IpcResult<std::string> current_process_sid() {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) {
        return os_fail(IpcErrc::os_error, "OpenProcessToken");
    }
    const UniqueHandle token(raw);
    auto sid = token_user_sid(raw);
    if (!sid) {
        return os_fail(IpcErrc::os_error, "GetTokenInformation(TokenUser)");
    }
    return *sid;
}

std::uint32_t current_process_session() {
    DWORD session = kNoConsoleSession;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    return session;
}

std::filesystem::path current_process_image() {
    std::wstring buf(32768, L'\0');
    // GetModuleFileNameW: ścieżka Win32 także na ramdysku ImDisk (QueryFullProcessImageNameW daje tam
    // `\Device\…`).
    buf.resize(GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size())));
    return std::filesystem::path(buf);
}

// --------------------------------------------------------------------------------------------------- serwer
struct PipeServer::Impl {
    ServerOptions options;
    Handler handler;
    CallerPolicy policy;
    std::vector<UniqueHandle> pipes;
    UniqueHandle stop_event;
    std::vector<std::thread> threads;
    std::atomic<bool> stopping{false};
    std::atomic<unsigned> running{0};
    std::atomic<std::uint64_t> rejected{0};
    std::atomic<std::uint64_t> served{0};

    void log(std::string_view msg) const {
        if (options.log) {
            options.log(msg);
        }
    }

    // SID i sesja klienta. Impersonacja trwa tylko na czas odczytu tokenu.
    std::optional<CallerInfo> identify(HANDLE pipe) const {
        if (!ImpersonateNamedPipeClient(pipe)) {
            return std::nullopt;
        }
        HANDLE raw = nullptr;
        const BOOL opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &raw);
        if (!RevertToSelf()) {
            std::abort();  // wątek dalej działałby z tokenem klienta: nie wolno kontynuować
        }
        if (!opened) {
            return std::nullopt;
        }
        const UniqueHandle token(raw);
        auto sid = token_user_sid(raw);
        ULONG session = 0;
        if (!sid || !GetNamedPipeClientSessionId(pipe, &session)) {
            return std::nullopt;
        }
        return CallerInfo{std::move(*sid), static_cast<std::uint32_t>(session)};
    }

    // Kontrola wywołującego. ImpersonateNamedPipeClient działa dopiero po odczytaniu danych z pipe, dlatego
    // wywoływana jest po pierwszym odczycie żądania, ale przed jakąkolwiek odpowiedzią.
    std::optional<LocalCaller> authorize(HANDLE pipe) {
        const std::optional<CallerInfo> info = identify(pipe);
        CallerPolicy current = policy;
        current.console_session = options.console_session
                                      ? options.console_session()
                                      : static_cast<std::uint32_t>(WTSGetActiveConsoleSessionId());
        const auto reject = check_caller(info, current);
        if (reject || !info) {
            rejected.fetch_add(1);
            log(std::string("panel lokalny: odrzucony wywołujący (") +
                to_string(reject.value_or(CallerReject::no_identity)) + ")");
            return std::nullopt;
        }
        return LocalCaller{info->sid, info->session};
    }

    // Kanał zdarzeń panelu na tym połączeniu: WebSocket po pipe, obsługa przez `options.events`.
    void run_events(HANDLE pipe, const Request& req) {
        class Channel final : public EventsChannel {
        public:
            Channel(HANDLE h, HANDLE stop_ev, const std::atomic<bool>& stopping)
                : ws_(HandleStream(h, stop_ev)), h_(h), stopping_(stopping) {}
            bool accept(const Request& req) {
                boost::system::error_code ec;
                ws_.read_message_max(4096);  // ramki od panelu: tylko pong i zamknięcie
                ws_.accept(req, ec);
                ws_.text(true);
                return !ec;
            }
            bool send(std::string_view text) override {
                boost::system::error_code ec;
                ws_.write(net::buffer(text.data(), text.size()), ec);
                return !ec;
            }
            // shortcut: czyta tylko, gdy pipe ma bajty; ramka zbuforowana w WebSocket czeka do następnych
            // bajtów. Panel wysyła najwyżej pong i zamknięcie, a rozłączenie i tak wykrywa PeekNamedPipe albo
            // zapis.
            bool poll() override {
                DWORD avail = 0;
                while (pipe_available(h_, avail) && avail > 0) {
                    boost::system::error_code ec;
                    beast::flat_buffer buf;
                    ws_.read(buf, ec);  // pong albo ping od panelu; treść pomijana
                    if (ec) {
                        return false;
                    }
                }
                return pipe_available(h_, avail);
            }
            [[nodiscard]] bool stopping() const noexcept override { return stopping_.load(); }

        private:
            PipeWebSocket ws_;
            HANDLE h_;
            const std::atomic<bool>& stopping_;
        };
        Channel channel(pipe, stop_event.get(), stopping);
        if (!channel.accept(req)) {
            return;
        }
        try {
            options.events(channel);
        } catch (const std::exception&) {
            // Kanał kończy się razem z połączeniem; wątek instancji pipe obsługuje następne.
            if (options.log) {
                options.log("kanał zdarzeń panelu przerwany wyjątkiem");
            }
        }
    }

    void serve(HANDLE pipe) {
        HandleStream stream(pipe, stop_event.get());
        beast::flat_buffer buffer;
        std::optional<LocalCaller> caller;
        while (!stopping.load()) {
            http::request_parser<http::string_body> parser;
            parser.header_limit(static_cast<std::uint32_t>(options.max_header_bytes));
            parser.body_limit(options.max_body_bytes);
            boost::system::error_code ec;
            http::read(stream, buffer, parser, ec);
            if (stopping.load() || ec == http::error::end_of_stream || ec == net::error::eof) {
                return;
            }
            if (!caller) {
                caller = authorize(pipe);
                if (!caller) {
                    return;  // rozłączenie bez odpowiedzi
                }
            }
            Response res;
            bool keep_alive = false;
            if (ec == http::error::header_limit || ec == http::error::body_limit) {
                res = problem_response(api::ErrorCode::limit_exceeded, "żądanie przekracza limit");
            } else if (ec) {
                res = problem_response(api::ErrorCode::bad_request, "niepoprawne żądanie HTTP");
            } else {
                Request req = parser.release();
                if (options.events && websocket::is_upgrade(req) && req.target() == kEventsTarget) {
                    run_events(pipe, req);
                    return;  // pipe należy do kanału do końca połączenia
                }
                keep_alive = req.keep_alive();
                try {
                    res = handler(req, *caller);
                } catch (const std::exception&) {
                    res = problem_response(api::ErrorCode::internal, "błąd wewnętrzny");
                }
                served.fetch_add(1);
            }
            res.version(11);
            res.keep_alive(keep_alive);
            res.prepare_payload();
            http::write(stream, res, ec);
            if (ec || !keep_alive) {
                return;
            }
        }
    }

    void worker(HANDLE pipe) {
        const UniqueHandle ev(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        while (!stopping.load()) {
            ResetEvent(ev.get());
            OVERLAPPED ov{};
            ov.hEvent = ev.get();
            BOOL connected = ConnectNamedPipe(pipe, &ov);
            DWORD err = connected ? ERROR_SUCCESS : GetLastError();
            if (!connected && err == ERROR_IO_PENDING) {
                const HANDLE waits[2] = {ov.hEvent, stop_event.get()};
                const DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
                DWORD unused = 0;
                if (w == WAIT_OBJECT_0) {
                    connected = GetOverlappedResult(pipe, &ov, &unused, FALSE);
                    err = connected ? ERROR_SUCCESS : GetLastError();
                } else {
                    CancelIoEx(pipe, &ov);
                    GetOverlappedResult(pipe, &ov, &unused, TRUE);
                    break;
                }
            }
            if (stopping.load()) {
                break;
            }
            if (connected || err == ERROR_PIPE_CONNECTED) {
                serve(pipe);
                if (!stopping.load()) {
                    FlushFileBuffers(pipe);
                }
            }
            DisconnectNamedPipe(pipe);
        }
        running.fetch_sub(1);
    }
};

PipeServer::PipeServer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

PipeServer::~PipeServer() {
    stop();
}

std::uint64_t PipeServer::rejected() const noexcept {
    return impl_->rejected.load();
}

std::uint64_t PipeServer::served() const noexcept {
    return impl_->served.load();
}

IpcResult<std::unique_ptr<PipeServer>> PipeServer::start(ServerOptions options, Handler handler) {
    if (!handler || options.instances == 0 || options.instances > kMaxInstances) {
        return std::unexpected(IpcError{IpcErrc::os_error, 0, "nieprawidłowe opcje serwera pipe"});
    }
    auto own = current_process_sid();
    if (!own) {
        return std::unexpected(own.error());
    }
    auto impl = std::make_unique<Impl>();
    impl->policy.server_sid = options.server_sid.empty() ? *own : options.server_sid;
    impl->policy.extra_sids = options.extra_sids;
    std::vector<std::string> acl_extra = options.extra_sids;
    if (impl->policy.server_sid != *own) {
        acl_extra.push_back(impl->policy.server_sid);
    }
    const std::wstring sddl = widen(pipe_sddl(*own, acl_extra));
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr)) {
        return os_fail(IpcErrc::os_error, "ConvertStringSecurityDescriptorToSecurityDescriptorW");
    }
    impl->stop_event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!impl->stop_event) {
        LocalFree(sd);
        return os_fail(IpcErrc::os_error, "CreateEventW");
    }
    SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), sd, FALSE};
    for (unsigned i = 0; i < options.instances; ++i) {
        const DWORD open_mode =
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (i == 0 ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0);
        HANDLE h =
            CreateNamedPipeW(options.pipe_name.c_str(), open_mode,
                             PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                             options.instances, 64 * 1024, 64 * 1024, 0, &sa);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            LocalFree(sd);
            return os_fail(err == ERROR_ACCESS_DENIED || err == ERROR_PIPE_BUSY ? IpcErrc::pipe_taken
                                                                                : IpcErrc::os_error,
                           "CreateNamedPipeW", err);
        }
        impl->pipes.emplace_back(h);
    }
    LocalFree(sd);
    impl->options = std::move(options);
    impl->handler = std::move(handler);
    impl->running = static_cast<unsigned>(impl->pipes.size());
    Impl* raw = impl.get();
    for (const UniqueHandle& pipe : impl->pipes) {
        HANDLE h = pipe.get();
        impl->threads.emplace_back([raw, h] { raw->worker(h); });
    }
    return std::unique_ptr<PipeServer>(new PipeServer(std::move(impl)));
}

void PipeServer::stop() noexcept {
    if (!impl_ || impl_->stopping.exchange(true)) {
        return;
    }
    // AUD-04: I/O nakładane + zdarzenie zamknięcia, bez pętli sleep.
    if (impl_->stop_event) {
        SetEvent(impl_->stop_event.get());
    }
    for (std::thread& t : impl_->threads) {
        if (t.joinable()) {
            t.join();
        }
    }
    impl_->pipes.clear();
}

// --------------------------------------------------------------------------------------------------- klient
struct PipeClient::Impl {
    UniqueHandle pipe;
    beast::flat_buffer buffer;
};

PipeClient::PipeClient(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
PipeClient::PipeClient(PipeClient&& other) noexcept = default;
PipeClient& PipeClient::operator=(PipeClient&& other) noexcept = default;
PipeClient::~PipeClient() = default;

IpcResult<PipeClient> PipeClient::connect(std::wstring_view pipe_name,
                                          const std::filesystem::path& expected_server_image,
                                          std::chrono::milliseconds timeout) {
    const std::wstring name(pipe_name);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    HANDLE h = INVALID_HANDLE_VALUE;
    for (;;) {
        h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            break;
        }
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND) {
            return os_fail(IpcErrc::not_running, "serwer nie nasłuchuje", err);
        }
        if (err != ERROR_PIPE_BUSY) {
            return os_fail(IpcErrc::os_error, "CreateFileW", err);
        }
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0 || !WaitNamedPipeW(name.c_str(), static_cast<DWORD>(left.count()))) {
            return os_fail(IpcErrc::timeout, "wszystkie instancje pipe zajęte", ERROR_PIPE_BUSY);
        }
    }
    UniqueHandle pipe(h);

    // Czy po drugiej stronie jest oczekiwany serwer (podszycie: obcy proces z tą samą nazwą pipe).
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(h, &pid)) {
        return os_fail(IpcErrc::server_identity, "GetNamedPipeServerProcessId");
    }
    const UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process) {
        return os_fail(IpcErrc::server_identity, "OpenProcess(serwer pipe)");
    }
    // Obie ścieżki w postaci NT (`\Device\…`): dla dysku bez mapowania DOS rozpoznawanego przez
    // QueryFullProcessImageNameW (ramdysk ImDisk) postać Win32 procesu to `\Device\ImDisk0\…`, nie `E:\…`.
    std::wstring image(32768, L'\0');
    DWORD size = static_cast<DWORD>(image.size());
    if (!QueryFullProcessImageNameW(process.get(), PROCESS_NAME_NATIVE, image.data(), &size)) {
        return os_fail(IpcErrc::server_identity, "QueryFullProcessImageNameW");
    }
    image.resize(size);
    HANDLE raw_file = CreateFileW(expected_server_image.c_str(), FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (raw_file == INVALID_HANDLE_VALUE) {
        return os_fail(IpcErrc::server_identity, "brak pliku serwera");
    }
    const UniqueHandle file(raw_file);
    std::wstring expected(32768, L'\0');
    const DWORD len =
        GetFinalPathNameByHandleW(file.get(), expected.data(), static_cast<DWORD>(expected.size()),
                                  FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
    if (len == 0 || len >= expected.size()) {
        return os_fail(IpcErrc::server_identity, "GetFinalPathNameByHandleW");
    }
    expected.resize(len);
    const std::wstring& actual = image;
    if (CompareStringOrdinal(expected.c_str(), static_cast<int>(expected.size()), actual.c_str(),
                             static_cast<int>(actual.size()), TRUE) != CSTR_EQUAL) {
        return std::unexpected(
            IpcError{IpcErrc::server_identity, 0, "pipe należy do innego procesu niż serwer"});
    }
    auto impl = std::make_unique<Impl>();
    impl->pipe = std::move(pipe);
    return PipeClient(std::move(impl));
}

// Odbiór w osobnym wątku blokującym w `ws.read`: WebSocket buforuje bajty kolejnych ramek u siebie, więc
// sprawdzanie pipe (PeekNamedPipe) gubiłoby ramkę, która przyszła razem z poprzednią.
struct PipeClient::Events::Impl {
    UniqueHandle pipe;
    UniqueHandle stop_event;
    PipeWebSocket ws;
    std::mutex mu;
    std::condition_variable cv;
    std::deque<std::string> frames;
    std::optional<std::string> error;  // rozłączenie albo błąd protokołu
    std::thread reader;

    explicit Impl(UniqueHandle h)
        : pipe(std::move(h)),
          stop_event(CreateEventW(nullptr, TRUE, FALSE, nullptr)),
          ws(HandleStream(pipe.get(), stop_event.get(), true)) {}
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() {
        if (stop_event) {
            SetEvent(stop_event.get());
        }
        if (reader.joinable()) {
            CancelIoEx(pipe.get(), nullptr);
            reader.join();
        }
    }

    void start() {
        reader = std::thread([this] {
            for (;;) {
                beast::flat_buffer buf;
                boost::system::error_code ec;
                ws.read(buf, ec);
                const std::lock_guard lock(mu);
                if (ec) {
                    error = "kanał zdarzeń: " + es::common::error_text(ec);
                    cv.notify_all();
                    return;
                }
                frames.push_back(beast::buffers_to_string(buf.data()));
                cv.notify_all();
            }
        });
    }
};

PipeClient::Events::Events(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
PipeClient::Events::Events(Events&&) noexcept = default;
PipeClient::Events& PipeClient::Events::operator=(Events&&) noexcept = default;
PipeClient::Events::~Events() = default;

IpcResult<std::optional<std::string>> PipeClient::Events::read(std::chrono::milliseconds timeout) {
    std::unique_lock lock(impl_->mu);
    impl_->cv.wait_for(lock, timeout, [this] { return !impl_->frames.empty() || impl_->error.has_value(); });
    if (!impl_->frames.empty()) {
        std::string text = std::move(impl_->frames.front());
        impl_->frames.pop_front();
        return std::optional<std::string>(std::move(text));
    }
    if (impl_->error) {
        return std::unexpected(IpcError{IpcErrc::closed, 0, *impl_->error});
    }
    return std::optional<std::string>{};
}

IpcResult<PipeClient::Events> PipeClient::open_events() {
    auto events = std::make_unique<Events::Impl>(std::move(impl_->pipe));
    events->ws.read_message_max(std::size_t{128} * 1024U);  // events.md: klient odrzuca ramki > 128 KiB
    boost::system::error_code ec;
    events->ws.handshake("localhost", kEventsTarget, ec);
    if (ec) {
        return std::unexpected(
            IpcError{IpcErrc::protocol, 0, "upgrade kanału zdarzeń: " + es::common::error_text(ec)});
    }
    events->start();
    return Events(std::move(events));
}

IpcResult<Response> PipeClient::send(Request request, std::chrono::milliseconds timeout) {
    HandleStream stream(impl_->pipe.get(), nullptr, true, static_cast<DWORD>(timeout.count()));
    request.version(11);
    request.prepare_payload();
    boost::system::error_code ec;
    http::write(stream, request, ec);
    if (ec) {
        return std::unexpected(IpcError{IpcErrc::closed, 0, "zapis żądania: " + es::common::error_text(ec)});
    }
    http::response_parser<http::string_body> parser;
    parser.body_limit(std::size_t{64} * 1024U * 1024U);
    http::read(stream, impl_->buffer, parser, ec);
    if (ec == http::error::end_of_stream || ec == net::error::eof) {
        return std::unexpected(IpcError{IpcErrc::closed, 0, "serwer rozłączył bez odpowiedzi"});
    }
    if (ec == boost::system::error_code(WAIT_TIMEOUT, boost::system::system_category())) {
        impl_->pipe.reset();  // spóźniona odpowiedź nie może trafić do następnego pytania
        return std::unexpected(IpcError{IpcErrc::timeout, WAIT_TIMEOUT, "serwer nie odpowiada"});
    }
    if (ec) {
        return std::unexpected(
            IpcError{IpcErrc::protocol, 0, "odczyt odpowiedzi: " + es::common::error_text(ec)});
    }
    return parser.release();
}

}  // namespace es::srv::admin_ipc
