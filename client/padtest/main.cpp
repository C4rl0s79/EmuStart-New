// Sprawdzanie padów: okno z listą na żywo; `--raport` wypisuje raport do pliku obok programu i kończy.
#include "pad_probe.hpp"

#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QTimer>

int main(int argc, char* argv[]) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("EmuStart — sprawdzanie pada"));
    PadProbe probe;
    if (QGuiApplication::arguments().contains(QStringLiteral("--raport"))) {
        QTimer::singleShot(1500, &probe, [&probe] {  // SDL zgłasza urządzenia po chwili
            probe.save();
            QCoreApplication::quit();
        });
        return QGuiApplication::exec();
    }
    QQmlApplicationEngine engine;
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app, [] { QCoreApplication::exit(1); },
        Qt::QueuedConnection);
    engine.setInitialProperties({{QStringLiteral("probe"), QVariant::fromValue(&probe)}});
    engine.loadFromModule("EsPadTest", "PadTest");
    return QGuiApplication::exec();
}
