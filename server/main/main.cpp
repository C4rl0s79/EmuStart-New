// es-server: program konsoli (usługa Windows dochodzi z instalatorem). Ctrl+C, Ctrl+Break i zamknięcie
// konsoli zatrzymują serwer porządnie.
#include "es/common/path.hpp"
#include "es/common/version.hpp"
#include "es/srv/main/config.hpp"
#include "es/srv/main/server.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/signal_set.hpp>

#include <atomic>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#ifdef ES_SERVER_EMBEDDED_ADMIN
#include "es/admin/ui/admin_state.hpp"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QtQml/qqmlextensionplugin.h>

Q_IMPORT_QML_PLUGIN(EmuStartPlugin)
Q_IMPORT_QML_PLUGIN(EsAdminPlugin)
#endif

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

std::filesystem::path self_exe_path() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    return std::filesystem::path(buf);
#else
    return "es-server";
#endif
}

std::filesystem::path default_config() {
#ifdef _WIN32
    return self_exe_path().parent_path() / "es-server.json";
#else
    return "es-server.json";
#endif
}

#ifdef ES_SERVER_EMBEDDED_ADMIN
std::mutex& ui_log_mutex() {
    static std::mutex mu;
    return mu;
}

std::filesystem::path& ui_log_path() {
    static std::filesystem::path p;
    return p;
}

void write_ui_log(const std::string& line) {
    const std::lock_guard lock(ui_log_mutex());
    if (ui_log_path().empty()) {
        return;
    }
    std::ofstream out(ui_log_path(), std::ios::app);
    if (out) {
        out << line << '\n';
        out.flush();
    }
}

void qt_log_handler(QtMsgType type, const QMessageLogContext& /*ctx*/, const QString& msg) {
    if (type == QtDebugMsg) {
        return;
    }
    const char* tag = type == QtWarningMsg    ? "WARN"
                      : type == QtCriticalMsg ? "CRIT"
                      : type == QtFatalMsg    ? "FATAL"
                                              : "INFO";
    write_ui_log(std::string("[Qt ") + tag + "] " + msg.toUtf8().toStdString());
}
#endif

int usage() {
    std::cerr
        << "użycie: es-server [--config <plik es-server.json>] [--pipe <nazwa>] [--headless] | --version\n";
    return 2;
}

int run(const std::vector<std::filesystem::path>& args) {
    std::filesystem::path config = default_config();
    es::srv::main::ServerOptions opts;
    bool headless = false;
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
        } else if (a == "--headless") {
            headless = true;
        } else {
            return usage();
        }
    }
    const auto cfg = es::srv::main::load_or_init_config(config);
    if (!cfg) {
        std::cerr << "es-server: konfiguracja " << es::common::utf8_of(config) << ": " << cfg.error() << '\n';
        return 1;
    }
    std::atomic<bool> restart_requested{false};
    opts.config_path = config;
    boost::asio::io_context signals_io;
    opts.on_restart_requested = [&] {
        restart_requested.store(true);
        signals_io.stop();
#ifdef ES_SERVER_EMBEDDED_ADMIN
        if (QCoreApplication::instance() != nullptr) {
            QMetaObject::invokeMethod(QCoreApplication::instance(), "quit", Qt::QueuedConnection);
        }
#endif
    };

    const auto spawn_self = [] {
#ifdef _WIN32
        std::wstring cmd = GetCommandLineW();
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi) !=
            0) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
#endif
    };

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

#ifdef ES_SERVER_EMBEDDED_ADMIN
    if (!headless) {
        ui_log_path() = self_exe_path().parent_path() / "es-server-ui.log";
        qInstallMessageHandler(qt_log_handler);
        int qt_argc = 1;
        char name[] = "es-server";
        char* qt_argv[] = {name, nullptr};
        QGuiApplication app(qt_argc, qt_argv);
        QGuiApplication::setApplicationName(QStringLiteral("EmuStart Server"));
        const std::wstring pipe =
            opts.admin_pipe.value_or(std::wstring(es::srv::admin_ipc::kDefaultPipeName));
        es::admin::ui::AdminState::instance()->start(pipe, self_exe_path());

        QQmlApplicationEngine engine;
        QObject::connect(
            &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
            [](const QUrl& url) {
                write_ui_log("objectCreationFailed: " + url.toString().toUtf8().toStdString());
                QCoreApplication::exit(1);
            },
            Qt::QueuedConnection);
        engine.loadFromModule("EsAdmin", "AdminMain");
        int rc = 1;
        if (!engine.rootObjects().isEmpty()) {
            rc = QGuiApplication::exec();
        } else {
            write_ui_log("loadFromModule(EsAdmin, AdminMain): rootObjects empty");
        }
        std::cout << "es-server: zatrzymywanie\n";
        (*server)->stop();
        server->reset();
        if (restart_requested.load()) {
            spawn_self();
        }
        return rc;
    }
#else
    (void)headless;
#endif

    boost::asio::signal_set sigset(signals_io, SIGINT, SIGTERM);
#ifdef SIGBREAK
    sigset.add(SIGBREAK);  // Ctrl+Break i zamknięcie okna konsoli
#endif
    sigset.async_wait([](const boost::system::error_code&, int) {});
    signals_io.run();
    std::cout << "es-server: zatrzymywanie\n";
    (*server)->stop();
    server->reset();
    if (restart_requested.load()) {
        spawn_self();
    }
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
