#include "es/common/version.hpp"

#include <QGuiApplication>
#include <QQmlApplicationEngine>

#include <cstring>
#include <iostream>

int main(int argc, char* argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--version") == 0) {
            std::cout << "es-client " << es::common::kVersion << '\n';
            return 0;
        }
    }

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("EmuStart"));
    QGuiApplication::setApplicationVersion(
        QString::fromUtf8(es::common::kVersion.data(), static_cast<qsizetype>(es::common::kVersion.size())));

    QQmlApplicationEngine engine;
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); },
        Qt::QueuedConnection);
    engine.loadFromModule("EmuStart", "Main");
    return QGuiApplication::exec();
}
