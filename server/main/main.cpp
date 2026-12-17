// es-server: program konsoli (usługa Windows dochodzi z instalatorem). Ctrl+C, Ctrl+Break i zamknięcie
// konsoli zatrzymują serwer porządnie.
#include "es/common/path.hpp"
#include "es/common/version.hpp"
#include "es/srv/main/config.hpp"
#include "es/srv/main/server.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/signal_set.hpp>

#include <csignal>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

std::filesystem::path default_config() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    return std::filesystem::path(buf).parent_path() / "es-server.json";
#else
    return "es-server.json";
#endif
}

int usage() {
    std::cerr << "użycie: es-server [--config <plik es-server.json>] [--pipe <nazwa>] | --version\n";
    return 2;
}

int run(const std::vector<std::filesystem::path>& args) {
    std::filesystem::path config = default_config();
    es::srv::main::ServerOptions opts;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::filesystem::path& a = args[i];
        if (a == "--version") {
            std::cout << "es-server " << es::common::kVersion << '\n';
            return 0;
        }
        if (a == "--config" && i + 1 < args.size()) {
            config = args[++i];
        } else if (a == "--pipe" && i + 1 < args.size()) {
            opts.admin_pipe = args[++i].wstring();
        } else {
            return usage();
        }
    }
    const auto cfg = es::srv::main::load_or_init_config(config);
    if (!cfg) {
        std::cerr << "es-server: konfiguracja " << es::common::utf8_of(config) << ": " << cfg.error() << '\n';
        return 1;
    }
    auto server = es::srv::main::Server::start(*cfg, opts);
    if (!server) {
        std::cerr << "es-server: start: " << server.error() << '\n';
        return 1;
    }
    std::cout << "es-server " << es::common::kVersion << ", server_id " << (*server)->server_id()
              << ", pin SPKI " << (*server)->spki_sha256() << '\n';
    for (const auto& ep : (*server)->bound()) {
        std::cout << "nasłuch " << ep << '\n';
    }

    boost::asio::io_context signals_io;
    boost::asio::signal_set signals(signals_io, SIGINT, SIGTERM);
#ifdef SIGBREAK
    signals.add(SIGBREAK);  // Ctrl+Break i zamknięcie okna konsoli
#endif
    signals.async_wait([](const boost::system::error_code&, int) {});
    signals_io.run();
    std::cout << "es-server: zatrzymywanie\n";
    (*server)->stop();
    return 0;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    try {
        std::vector<std::filesystem::path> args(argv + 1, argv + argc);  // NOLINT(*-pointer-arithmetic)
        return run(args);
    } catch (const std::exception& e) {
        std::cerr << "es-server: wyjatek: " << e.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "es-server: nieznany wyjatek\n";
        return 1;
    }
}
#else
int main(int argc, char** argv) {
    try {
        std::vector<std::filesystem::path> args(argv + 1, argv + argc);  // NOLINT(*-pointer-arithmetic)
        return run(args);
    } catch (const std::exception& e) {
        std::cerr << "es-server: wyjatek: " << e.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "es-server: nieznany wyjatek\n";
        return 1;
    }
}
#endif
