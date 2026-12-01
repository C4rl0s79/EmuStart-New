// es-admin: panel administracji serwera w konsoli (ADR 0019): ten sam użytkownik Windows co serwer, bez UAC.
#include "es/admin/cli.hpp"
#include "es/srv/admin_ipc/pipe.hpp"

#include <iostream>
#include <memory>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

namespace ipc = es::srv::admin_ipc;

std::string utf8(const std::wstring& w) {
    if (w.empty()) {
        return {};
    }
    const int n =
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// Wiersz z konsoli bez echa; bez konsoli (przekierowane wejście) zwykły wiersz ze stdin.
std::optional<std::string> read_line_hidden(std::string_view prompt) {
    std::cerr << prompt << std::flush;
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    const bool console = GetConsoleMode(in, &mode) != 0;
    if (console) {
        SetConsoleMode(in, mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT));
    }
    std::string line;
    const bool ok = static_cast<bool>(std::getline(std::cin, line));
    if (console) {
        SetConsoleMode(in, mode);
        std::cerr << '\n';
    }
    if (!ok) {
        return std::nullopt;
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

std::optional<std::string> read_secret(std::string_view prompt, bool twice) {
    auto first = read_line_hidden(prompt);
    if (!first || !twice) {
        return first;
    }
    const auto again = read_line_hidden("Powtórz: ");
    return again && *again == *first ? first : std::nullopt;
}

std::filesystem::path own_dir() {
    std::wstring buf(32768, L'\0');
    buf.resize(GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size())));
    return std::filesystem::path(buf).parent_path();
}

std::expected<es::admin::Send, std::string> connect(const es::admin::Options& opt) {
    const std::wstring pipe = opt.pipe.empty() ? std::wstring(ipc::kDefaultPipeName) : opt.pipe;
    const std::filesystem::path server = opt.server.empty() ? own_dir() / "es-server.exe" : opt.server;
    auto client = ipc::PipeClient::connect(pipe, server, std::chrono::seconds(5));
    if (!client) {
        return std::unexpected(client.error().message);
    }
    auto shared = std::make_shared<ipc::PipeClient>(std::move(*client));
    return es::admin::Send(
        [shared](es::admin::Request req) -> std::expected<es::admin::Response, std::string> {
            auto res = shared->send(std::move(req));
            if (!res) {
                return std::unexpected(res.error().message);
            }
            return std::move(*res);
        });
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        args.push_back(utf8(argv[i]));  // NOLINT(*-pointer-arithmetic)
    }
    es::admin::Io io{std::cout, std::cerr, read_secret};
    return es::admin::run(args, connect, io);
}
