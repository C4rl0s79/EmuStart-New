// es-admin: okno panelu administracji serwera (ADR 0019, decyzja 2026-12-02). Ten sam użytkownik Windows co
// serwer, bez UAC; pipe i obraz serwera jak w es-admin-cli (`--pipe`, `--server`).
#include "es/admin/ui/admin_state.hpp"
#include "es/common/version.hpp"
#include "es/srv/admin_ipc/pipe.hpp"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QtQml/qqmlextensionplugin.h>

#include <cwchar>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

Q_IMPORT_QML_PLUGIN(EmuStartPlugin)
Q_IMPORT_QML_PLUGIN(EsAdminPlugin)

namespace {

std::mutex& log_mutex() {
    static std::mutex mu;
    return mu;
}

std::filesystem::path& log_path() {
    static std::filesystem::path p;
    return p;
}

void write_log(const std::string& line) {
    const std::lock_guard lock(log_mutex());
    if (log_path().empty()) {
        return;
    }
    std::ofstream out(log_path(), std::ios::app);
    if (out) {
        out << line << '\n';
        out.flush();
    }
}

void init_log() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    buf.resize(n);
    std::filesystem::path p = std::filesystem::path(buf).parent_path() / "es-admin.log";
    std::error_code ec;
    if (std::filesystem::file_size(p, ec) > (std::uintmax_t{1} << 20U)) {
        std::filesystem::resize_file(p, 0, ec);
    }
    log_path() = std::move(p);
#endif
}

void qt_log_handler(QtMsgType type, const QMessageLogContext& /*ctx*/, const QString& msg) {
    if (type == QtDebugMsg) {
        return;
    }
    const char* tag = type == QtWarningMsg    ? "WARN"
                      : type == QtCriticalMsg ? "CRIT"
                      : type == QtFatalMsg    ? "FATAL"
                                              : "INFO";
    write_log(std::string("[Qt ") + tag + "] " + msg.toUtf8().toStdString());
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    init_log();
    qInstallMessageHandler(qt_log_handler);
    try {
        std::wstring pipe(es::srv::admin_ipc::kDefaultPipeName);
        std::filesystem::path server;
        for (int i = 1; i < argc; ++i) {
            const std::wstring a = argv[i];
            if (a == L"--version") {
                std::cout << "es-admin " << es::common::kVersion << '\n' << std::flush;
                return 0;
            }
            if (a == L"--pipe" && i + 1 < argc) {
                pipe = argv[++i];
            } else if (a == L"--server" && i + 1 < argc) {
                server = argv[++i];
            }
        }
        int qt_argc = 1;
        char name[] = "es-admin";
        char* qt_argv[] = {name, nullptr};
        QGuiApplication app(qt_argc, qt_argv);
        QGuiApplication::setApplicationName(QStringLiteral("EmuStart Admin"));
        if (server.empty()) {
            server = std::filesystem::path(QCoreApplication::applicationDirPath().toStdWString()) /
                     "es-server.exe";
        }
        es::admin::ui::AdminState::instance()->start(pipe, server);

        QQmlApplicationEngine engine;
        QObject::connect(
            &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
            [](const QUrl& url) {
                write_log("objectCreationFailed: " + url.toString().toUtf8().toStdString());
                QCoreApplication::exit(1);
            },
            Qt::QueuedConnection);
        engine.loadFromModule("EsAdmin", "AdminMain");
        if (engine.rootObjects().isEmpty()) {
            write_log("loadFromModule(EsAdmin, AdminMain): rootObjects empty");
            return 1;
        }
        const int code = QGuiApplication::exec();
        es::admin::ui::AdminState::instance()->stop();
        return code;
    } catch (const std::exception& e) {
        write_log(std::string("wyjatek: ") + e.what());
        std::cerr << "es-admin: wyjatek: " << e.what() << '\n';
        return 1;
    } catch (...) {
        write_log("nieznany wyjatek");
        std::cerr << "es-admin: nieznany wyjatek\n";
        return 1;
    }
}
