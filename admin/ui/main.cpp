// es-admin: okno panelu administracji serwera (ADR 0019, decyzja 2026-12-02). Ten sam użytkownik Windows co
// serwer, bez UAC; pipe i obraz serwera jak w es-admin-cli (`--pipe`, `--server`).
#include "es/admin/ui/admin_state.hpp"
#include "es/common/version.hpp"
#include "es/srv/admin_ipc/pipe.hpp"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QtQml/qqmlextensionplugin.h>

#include <cwchar>
#include <filesystem>
#include <iostream>
#include <string>

Q_IMPORT_QML_PLUGIN(EmuStartPlugin)
Q_IMPORT_QML_PLUGIN(EsAdminPlugin)

int wmain(int argc, wchar_t** argv) {
    std::wstring pipe(es::srv::admin_ipc::kDefaultPipeName);
    std::filesystem::path server;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--version") {
            std::cout << "es-admin " << es::common::kVersion << '\n';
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
        server =
            std::filesystem::path(QCoreApplication::applicationDirPath().toStdWString()) / "es-server.exe";
    }
    es::admin::ui::AdminState::instance()->start(pipe, server);

    QQmlApplicationEngine engine;
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); },
        Qt::QueuedConnection);
    engine.loadFromModule("EsAdmin", "AdminMain");
    return QGuiApplication::exec();
}
