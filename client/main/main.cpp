#include "es/cli/app/package_installer.hpp"
#include "es/common/diag.hpp"
#include "es/common/version.hpp"
#include "es/ui/android_bridge.hpp"
#include "es/ui/app_state.hpp"
#include "es/ui/deck_desktop.hpp"
#include "es/ui/gamepad_input.hpp"
#include "es/ui/image_provider.hpp"
#include "es/update/self_update.hpp"

#include <QGuiApplication>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QtQml/qqmlextensionplugin.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <QStandardPaths>
#endif

#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

Q_IMPORT_QML_PLUGIN(EmuStartPlugin)

namespace {

QtMessageHandler g_qt_messages = nullptr;

void qt_message(QtMsgType type, const QMessageLogContext& context, const QString& text) {
    if (type != QtDebugMsg) {
        es::common::diag::line("Qt: " + text.toStdString());
    }
    if (g_qt_messages != nullptr) {
        g_qt_messages(type, context, text);
    }
}

}  // namespace

int main(int argc, char* argv[]) {
    bool tv = false;
    bool hidden = false;   // start razem z Windows (8-16)
    bool players = false;  // wybór gracza (6d-1)
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::cout << "es-client " << es::common::kVersion << '\n'
                      << std::flush;  // zamykanie bibliotek gubiło tekst
            return 0;
        }
        if (std::strcmp(argv[i], "--tv") == 0) {
            tv = true;
        }
        if (std::strcmp(argv[i], "--deck") == 0) {
            hidden = true;
        }
        if (std::strcmp(argv[i], "--players") == 0) {
            players = true;
        }
    }

    QGuiApplication app(argc, argv);
    QGuiApplication::setQuitOnLastWindowClosed(false);  // decyduje Main.qml: przy Decku okno się chowa
    QGuiApplication::setApplicationName(QStringLiteral("EmuStart"));
    QGuiApplication::setApplicationVersion(
        QString::fromUtf8(es::common::kVersion.data(), static_cast<qsizetype>(es::common::kVersion.size())));

    // Klient przenośny (ADR 0014): <root> = katalog programu, bez QStandardPaths.
#ifdef _WIN32
    const std::filesystem::path root =
        std::filesystem::path(QCoreApplication::applicationDirPath().toStdWString());
#else
    // Android: obok programu nie wolno pisać; prywatny katalog aplikacji, niedostępny dla innych.
    // Systemowa ścieżka prowadzi przez dowiązanie (/data/user/0), a baza dowiązań nie otwiera.
    std::error_code path_error;
    std::filesystem::path root =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation).toStdString();
    std::filesystem::create_directories(root, path_error);
    if (auto real = std::filesystem::canonical(root, path_error); !path_error) {
        root = std::move(real);
    }
    es::cli::app::default_roms_dir() = es::ui::shared_games_dir().toStdString() + "/roms";
#endif
    es::ui::connect_vault();
    es::ui::connect_decoder();
    es::ui::connect_emulators();
    std::vector<std::wstring> args;
    for (const QString& a : QCoreApplication::arguments().mid(1)) {
        args.push_back(a.toStdWString());
    }
    // Jeden klient na folder: baza i pliki programu są wspólne, a podmiana czeka na zamknięcie.
    bool busy = false;
    const auto program = es::update::client_at(root);
    std::optional<es::update::FileLock> only;
    {
        std::error_code ec;
        std::filesystem::create_directories(root / "data", ec);
        if (auto lock = es::update::FileLock::take(program.running_lock, &busy)) {
            only.emplace(std::move(*lock));
        }
    }
    if (busy && hidden) {
        return 0;
    }
    if (busy) {
        if (es::ui::show_running_client()) {
            return 0;
        }
#ifdef _WIN32
        if (HWND window = FindWindowW(nullptr, L"EmuStart"); window != nullptr) {
            ShowWindow(window, IsIconic(window) != 0 ? SW_RESTORE : SW_SHOW);
            SetForegroundWindow(window);
        }
#endif
        return 0;
    }
    if (!es::update::may_start(program, args)) {
        return 0;  // trwa podmiana programu; launcher uruchomi go zaraz sam
    }
    std::optional<es::common::diag::Session> diagnostics;  // 7-18: plik obok programu włącza pomiary
    if (std::error_code ec; std::filesystem::exists(root / "diagnostyka.txt", ec)) {
        diagnostics.emplace(es::common::diag::file_sink(root / "data" / "logs" / "diagnostyka.log"));
        es::common::diag::line("start es-client " + std::string(es::common::kVersion));
        g_qt_messages = qInstallMessageHandler(qt_message);
    }
    es::ui::AppState* state = es::ui::AppState::instance();
    if (tv) {
        state->forceTv();
    }
    state->startCore(root, players  ? QStringLiteral("players")
                           : hidden ? QStringLiteral("hidden")
                                    : QString());

    es::ui::GamepadInput pad;
    QObject::connect(&pad, &es::ui::GamepadInput::padsChanged, state, &es::ui::AppState::setPads);
    QObject::connect(&pad, &es::ui::GamepadInput::scrolled, state, &es::ui::AppState::scrolled);
    QObject::connect(&pad, &es::ui::GamepadInput::padUsed, state, [state](const QString& kind) {
        state->setProperty("padKind", kind);
        state->setProperty("padActive", true);
    });
    QQmlApplicationEngine engine;
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); },
        Qt::QueuedConnection);
    // Silnik przejmuje dostawcę na własność.
    engine.addImageProvider(QStringLiteral("es"), new es::ui::EsImageProvider(root / "data" / "images"));
    engine.setInitialProperties(
        {{QStringLiteral("manageFullscreen"), true}, {QStringLiteral("startHidden"), hidden}});
    engine.loadFromModule("EmuStart", "Main");
    QObject::connect(state, &es::ui::AppState::coreStarted, &app, [&engine, program] {
        if (!engine.rootObjects().isEmpty()) {
            es::update::confirm_update(program);
        }
    });
    const int code = QGuiApplication::exec();
    if (state->relaunch()) {
        state->stopCore();
        only.reset();
        QStringList next{QStringLiteral("--players")};
        if (tv) {
            next.append(QStringLiteral("--tv"));
        }
        QProcess::startDetached(QCoreApplication::applicationFilePath(), next);
    } else {
        state->stopCore(QDeadlineTimer(5000));
    }
    return code;
}
