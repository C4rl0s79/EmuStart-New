// es-server: program konsoli (usługa Windows dochodzi z instalatorem). Ctrl+C, Ctrl+Break i zamknięcie
// konsoli zatrzymują serwer porządnie.
#include "es/common/diag.hpp"
#include "es/common/path.hpp"
#include "es/common/version.hpp"
#include "es/srv/main/config.hpp"
#include "es/srv/main/log_file.hpp"
#include "es/srv/main/server.hpp"
#include "es/update/self_update.hpp"

#include <boost/asio/io_context.hpp>
#include <boost/asio/signal_set.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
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

// Linia stanu w oknie serwera (5d-4): co robi zadanie w tle, z obracającą się kreską, żeby było widać, że
// serwer pracuje; przy zamykaniu — na co czeka. Tylko gdy wyjście to konsola (nie plik ani potok).
class StatusLine {
public:
    StatusLine(const es::srv::main::Server& server, const std::atomic<bool>& stopping) {
#ifdef _WIN32
        DWORD mode = 0;
        if (GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) == 0) {
            return;
        }
#endif
        active_ = true;
        thread_ = std::jthread([&server, &stopping](const std::stop_token& st) {
            static constexpr std::string_view kFrames = "|/-\\";
            std::size_t frame = 0;
            std::size_t last = 0;
            while (!st.stop_requested()) {
                const auto what = server.activity_text();
                std::string line;
                line += kFrames[frame++ % kFrames.size()];
                line += ' ';
                line += stopping.load() ? (what ? "zatrzymywanie — czekam na koniec kroku: " + *what
                                                : std::string("zatrzymywanie…"))
                                        : what.value_or("bezczynny");
                // Długość w znakach (punkty kodowe UTF-8), nie w bajtach: tyle kolumn czyści następna linia.
                const auto len = static_cast<std::size_t>(std::ranges::count_if(
                    line, [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; }));
                if (len < last) {
                    line.append(last - len, ' ');  // dociera do końca poprzedniej, dłuższej linii
                }
                last = len;
                std::cout << '\r' << line << std::flush;
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
            std::cout << '\n' << std::flush;
        });
    }
    StatusLine(const StatusLine&) = delete;
    StatusLine& operator=(const StatusLine&) = delete;
    StatusLine(StatusLine&&) = delete;
    StatusLine& operator=(StatusLine&&) = delete;
    ~StatusLine() = default;  // jthread: zatrzymanie i dołączenie
    // Linia działa (wyjście to konsola); inaczej komunikaty idą zwykłymi wierszami.
    [[nodiscard]] bool active() const noexcept { return active_; }

private:
    bool active_ = false;
    std::jthread thread_;
};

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

// Okno zamiast samej konsoli: po błędzie startu konsola znika razem z komunikatem.
[[maybe_unused]] bool ask(const std::string& text, bool question) {
#ifdef _WIN32
    return MessageBoxW(nullptr, es::common::path_of(text).c_str(), L"EmuStart Server",
                       (question ? MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING : MB_OK | MB_ICONERROR) |
                           MB_SETFOREGROUND) == IDYES;
#else
    (void)text;
    (void)question;
    return false;
#endif
}

bool confirm_restore(const es::srv::main::RestoreOffer& offer) {
    const std::chrono::sys_time<std::chrono::milliseconds> made{std::chrono::milliseconds(offer.made)};
    const auto local = std::chrono::current_zone()->to_local(std::chrono::floor<std::chrono::minutes>(made));
    return ask(std::format("Serwer nie może użyć swojej bazy danych: {}.\n\n"
                           "Przywrócić ostatnią sprawną kopię z {:%Y-%m-%d %H:%M}?\n\n"
                           "Zmiany zrobione później przepadną. Obecna baza zostanie zachowana obok pod "
                           "inną nazwą. „Nie” zamyka serwer bez żadnych zmian.",
                           offer.damage, local),
               true);
}

int usage() {
    std::cerr
        << "użycie: es-server [--config <plik es-server.json>] [--pipe <nazwa>] [--headless] | --version\n";
    return 2;
}

int run(const std::vector<std::filesystem::path>& args) {
    std::filesystem::path config = default_config();
    es::srv::main::ServerOptions opts;
    bool headless = false;
    const auto program = es::update::server_at(self_exe_path().parent_path());
    std::vector<std::wstring> same_args;  // do ponownego startu, także z innego folderu bieżącego
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::filesystem::path& a = args[i];
        if (a == "--version") {
            std::cout << "es-server " << es::common::kVersion << '\n';
            return 0;
        }
        if (a == "--config" && i + 1 < args.size()) {
            config = std::filesystem::absolute(args[++i]);
            same_args.insert(same_args.end(), {a.wstring(), config.wstring()});
        } else if (a == "--pipe" && i + 1 < args.size()) {
            opts.admin_pipe = args[++i].wstring();
            same_args.insert(same_args.end(), {a.wstring(), *opts.admin_pipe});
        } else if (a == "--headless") {
            headless = true;
            same_args.push_back(a.wstring());
        } else if (a.wstring() != es::update::kPostUpdateArg) {
            return usage();
        }
    }
    // Launcher podmienia pliki dopiero, gdy żaden serwer z tego folderu nie działa.
    const auto running = es::update::FileLock::share(program.running_lock);
    std::vector<std::wstring> start_args = same_args;  // launcher działa z innego folderu bieżącego
    if (std::ranges::find(args, std::filesystem::path(es::update::kPostUpdateArg)) != args.end()) {
        start_args.emplace_back(es::update::kPostUpdateArg);
    }
    if (!es::update::may_start(program, start_args)) {
        std::cout << "es-server: trwa aktualizacja programu, serwer za chwilę uruchomi się sam\n";
        return 0;
    }
    const auto cfg = es::srv::main::load_or_init_config(config);
    if (!cfg) {
        std::cerr << "es-server: konfiguracja " << es::common::utf8_of(config) << ": " << cfg.error() << '\n';
        return 1;
    }
    // Log w plikach (5d-8): wszystko z `std::cerr` także do `<server_data>\logs`, nowy plik przy starcie i co
    // 24 h.
    es::srv::main::LogTee server_log(std::cerr, cfg->data_dir / "logs");
    std::optional<es::common::diag::Session> diagnostics;  // 7-18: plik obok programu włącza pomiary
    if (std::error_code ec; std::filesystem::exists(self_exe_path().parent_path() / "diagnostyka.txt", ec)) {
        // Osobny plik: log serwera nie ma limitu rozmiaru, a zapytania przysyła też internet.
        diagnostics.emplace(es::common::diag::file_sink(cfg->data_dir / "logs" / "diagnostyka.log"));
        es::common::diag::line("diagnostyka włączona");
    }
    std::atomic<bool> restart_requested{false};
    std::string new_version;
    opts.config_path = config;
    opts.update_files = program.dir / "new";
    if (const auto failed = es::update::failed_update(program)) {
        opts.failed_update = failed->version;
        opts.update_started = failed->started_ms;
        std::cerr << "es-server: wersja " << *opts.failed_update
                  << " nie uruchomiła się, wróciła poprzednia\n";
    }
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

    opts.on_update_requested = [&](const std::string& version) {
        new_version = version;
        opts.on_restart_requested();
    };
    // Po zamknięciu serwera: nowa wersja przez launchera albo ta sama jeszcze raz.
    const auto start_again = [&] {
        if (!new_version.empty()) {
            const auto r = es::update::begin_update(program, new_version, same_args);
            if (r) {
                return;
            }
            std::cerr << "es-server: aktualizacja programu: " << r.error() << '\n';
            es::update::mark_failed(program, new_version);
        }
        if (const auto r =
                es::update::start_program(self_exe_path(), same_args, std::filesystem::current_path());
            !r) {
            std::cerr << "es-server: " << r.error() << '\n';
        }
    };

    bool window = !headless;  // pytania i błędy startu w oknie tylko przy uruchomieniu przez użytkownika
#ifdef _WIN32
    DWORD mode = 0;
    window = window && GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0;
#endif
    if (window) {
        opts.confirm_restore = confirm_restore;
    }
    auto server = es::srv::main::Server::start(*cfg, opts);
    if (!server) {
        std::cerr << "es-server: start: " << server.error() << '\n';
        if (window && !es::update::in_trial(program)) {  // przy próbie zaraz wróci poprzednia wersja
            ask("Serwer nie wystartował: " + server.error(), false);
        }
        return 1;
    }
    es::update::forget_failed_update(program);  // dopiero teraz: baza jest już przywrócona
    {
        std::ostringstream started;
        started << "es-server " << es::common::kVersion << ", server_id " << (*server)->server_id()
                << ", pin SPKI " << (*server)->spki_sha256();
        std::cout << started.str() << '\n';
        server_log.note(started.str());
    }
    for (const auto& ep : (*server)->bound()) {
        std::ostringstream line;
        line << "nasłuch " << ep;
        std::cout << line.str() << '\n';
        server_log.note(line.str());
    }
    std::atomic<bool> stopping{false};
    std::optional<StatusLine> status;
    status.emplace(**server, stopping);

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
            es::update::confirm_update(program);
            rc = restart_requested.load() ? 0 : QGuiApplication::exec();
        } else {
            write_ui_log("loadFromModule(EsAdmin, AdminMain): rootObjects empty");
        }
        es::admin::ui::AdminState::instance()->stop();
        stopping.store(true);
        if (!status->active()) {
            std::cout << "es-server: zatrzymywanie\n" << std::flush;
        }
        (*server)->stop();
        status.reset();
        std::cout << "es-server: zatrzymany\n";
        server->reset();
        if (restart_requested.load()) {
            start_again();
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
    es::update::confirm_update(program);
    sigset.async_wait([](const boost::system::error_code&, int) {});
    signals_io.run();
    stopping.store(true);
    if (!status->active()) {
        std::cout << "es-server: zatrzymywanie\n" << std::flush;
    }
    (*server)->stop();
    status.reset();
    std::cout << "es-server: zatrzymany\n";
    server->reset();
    if (restart_requested.load()) {
        start_again();
    }
    return 0;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);  // polskie znaki, „—” i „…” w oknie serwera (jak es-admin-cli)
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
