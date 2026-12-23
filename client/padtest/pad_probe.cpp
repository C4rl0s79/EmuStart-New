#include "pad_probe.hpp"

#include <QCoreApplication>
#include <QFile>
#include <windows.h>
#include <xinput.h>

#include <array>
#include <utility>

#if defined(ES_HAVE_SDL3)
#include <SDL3/SDL.h>
#endif

namespace {

constexpr std::array<std::pair<int, const char*>, 14> kButtons{{{XINPUT_GAMEPAD_A, "A"},
                                                                {XINPUT_GAMEPAD_B, "B"},
                                                                {XINPUT_GAMEPAD_X, "X"},
                                                                {XINPUT_GAMEPAD_Y, "Y"},
                                                                {XINPUT_GAMEPAD_BACK, "Select"},
                                                                {XINPUT_GAMEPAD_START, "Start"},
                                                                {XINPUT_GAMEPAD_LEFT_SHOULDER, "LB"},
                                                                {XINPUT_GAMEPAD_RIGHT_SHOULDER, "RB"},
                                                                {XINPUT_GAMEPAD_LEFT_THUMB, "L3"},
                                                                {XINPUT_GAMEPAD_RIGHT_THUMB, "R3"},
                                                                {XINPUT_GAMEPAD_DPAD_UP, "góra"},
                                                                {XINPUT_GAMEPAD_DPAD_DOWN, "dół"},
                                                                {XINPUT_GAMEPAD_DPAD_LEFT, "lewo"},
                                                                {XINPUT_GAMEPAD_DPAD_RIGHT, "prawo"}}};

QVariantMap axis(const QString& name, double value) {
    return {{QStringLiteral("name"), name}, {QStringLiteral("value"), value}};
}

QVariantMap state(const QStringList& buttons, const QVariantList& axes) {
    return {{QStringLiteral("buttons"), buttons.join(QStringLiteral("  "))}, {QStringLiteral("axes"), axes}};
}

QVariantMap pad(const QString& api, const QString& name, const QString& id, const QString& kind,
                const QString& problem) {
    return {{QStringLiteral("api"), api},
            {QStringLiteral("name"), name},
            {QStringLiteral("id"), id},
            {QStringLiteral("kind"), kind},
            {QStringLiteral("problem"), problem}};
}

}  // namespace

PadProbe::PadProbe(QObject* parent) : QObject(parent) {
#if defined(ES_HAVE_SDL3)
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    sdl_ = SDL_Init(SDL_INIT_GAMEPAD);
#endif
    connect(&timer_, &QTimer::timeout, this, &PadProbe::poll);
    timer_.start(33);
    poll();
}

PadProbe::~PadProbe() {
#if defined(ES_HAVE_SDL3)
    if (sdl_) {
        SDL_Quit();
    }
#endif
}

void PadProbe::poll() {
    QVariantList pads;
    QVariantList live;
    int xinput = 0;
    int phantoms = 0;
    int others = 0;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
        XINPUT_STATE s{};
        if (XInputGetState(i, &s) != ERROR_SUCCESS) {
            continue;
        }
        ++xinput;
        pads.append(pad(QStringLiteral("XInput"), QStringLiteral("Pad Xbox %1").arg(i + 1), {},
                        QStringLiteral("slot %1").arg(i), {}));
        QStringList buttons;
        for (const auto& [mask, name] : kButtons) {
            if ((s.Gamepad.wButtons & mask) != 0) {
                buttons.append(QString::fromUtf8(name));
            }
        }
        live.append(state(buttons, {axis(QStringLiteral("Lewa ↔"), s.Gamepad.sThumbLX / 32768.0),
                                    axis(QStringLiteral("Lewa ↕"), s.Gamepad.sThumbLY / 32768.0),
                                    axis(QStringLiteral("Prawa ↔"), s.Gamepad.sThumbRX / 32768.0),
                                    axis(QStringLiteral("Prawa ↕"), s.Gamepad.sThumbRY / 32768.0),
                                    axis(QStringLiteral("LT"), s.Gamepad.bLeftTrigger / 255.0),
                                    axis(QStringLiteral("RT"), s.Gamepad.bRightTrigger / 255.0)}));
    }
#if defined(ES_HAVE_SDL3)
    SDL_Event event;
    while (sdl_ && SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_JOYSTICK_ADDED) {
            (void)SDL_OpenJoystick(event.jdevice.which);  // zamyka SDL_Quit
        }
    }
    int count = 0;
    SDL_JoystickID* const ids = sdl_ ? SDL_GetJoysticks(&count) : nullptr;
    for (int i = 0; ids != nullptr && i < count; ++i) {
        SDL_Joystick* const j = SDL_GetJoystickFromID(ids[i]);
        if (j == nullptr) {
            continue;  // jeszcze nieotwarty
        }
        const int axes = SDL_GetNumJoystickAxes(j);
        const int buttons = SDL_GetNumJoystickButtons(j);
        const char* const path = SDL_GetJoystickPath(j);
        const QString where = QString::fromUtf8(path != nullptr ? path : "");
        const bool by_xinput = where.startsWith(QStringLiteral("XInput"));
        const bool phantom = axes <= 0;
        phantoms += phantom ? 1 : 0;
        others += !phantom && !by_xinput ? 1 : 0;
        const char* const name = SDL_GetJoystickName(j);
        pads.append(pad(
            QStringLiteral("SDL"), QString::fromUtf8(name != nullptr ? name : "bez nazwy"),
            QStringLiteral("%1:%2  %3")
                .arg(SDL_GetJoystickVendor(j), 4, 16, QLatin1Char('0'))
                .arg(SDL_GetJoystickProduct(j), 4, 16, QLatin1Char('0'))
                .arg(where),
            QStringLiteral("gałki i spusty: %1, przyciski: %2, krzyżaki: %3")
                .arg(axes)
                .arg(buttons)
                .arg(SDL_GetNumJoystickHats(j)),
            phantom ? QStringLiteral("Atrapa: urządzenie bez gałek. Tworzy ją odbiornik albo klawiatura, nie "
                                     "drugi pad. Emulator czytający pady przez SDL pokaże ją na liście.")
                    : QString()));
        QStringList pressed;
        for (int b = 0; b < buttons; ++b) {
            if (SDL_GetJoystickButton(j, b)) {
                pressed.append(QString::number(b + 1));
            }
        }
        for (int h = 0; h < SDL_GetNumJoystickHats(j); ++h) {
            if (const int hat = SDL_GetJoystickHat(j, h); hat != 0) {
                pressed.append(QStringLiteral("krzyżak %1").arg(hat));
            }
        }
        QVariantList values;
        for (int a = 0; a < axes && a < 12; ++a) {
            values.append(axis(QStringLiteral("oś %1").arg(a + 1), SDL_GetJoystickAxis(j, a) / 32768.0));
        }
        live.append(state(pressed, values));
    }
    SDL_free(ids);
#endif
    const QString verdict =
        xinput == 1 && others == 0 ? QStringLiteral("W porządku: jeden pad Xbox.")
        : xinput > 0               ? QStringLiteral("Pady Xbox: %1, inne pady: %2.").arg(xinput).arg(others)
        : others > 0               ? QStringLiteral(
                                         "Nie ma pada w trybie Xbox (XInput), są inne pady: %1. Skróty Select + przycisk "
                                         "w emulatorach działają tylko w trybie Xbox.")
                                         .arg(others)
        : phantoms > 0
            ? QStringLiteral(
                  "Odbiornik jest podłączony, ale pad się nie zgłasza. Włącz pad i ustaw tryb Xbox.")
            : QStringLiteral("Nie widać żadnego pada.");
    const QString extra = phantoms > 0 && xinput + others > 0
                              ? QStringLiteral(" Atrapy odbiornika: %1, można je pominąć.").arg(phantoms)
                              : QString();
    if (const QString full = verdict + extra; pads != pads_ || full != verdict_) {
        pads_ = pads;
        verdict_ = full;
        emit padsChanged();
    }
    if (live != live_) {
        live_ = live;
        emit liveChanged();
    }
}

QString PadProbe::report() const {
    QString out = verdict_ + QLatin1Char('\n');
    for (qsizetype i = 0; i < pads_.size(); ++i) {
        const QVariantMap p = pads_[i].toMap();
        const QVariantMap l = live_[i].toMap();
        out += QStringLiteral("\n[%1] %2\n")
                   .arg(p[QStringLiteral("api")].toString(), p[QStringLiteral("name")].toString());
        for (const char* key : {"id", "kind", "problem"}) {
            if (const QString v = p[QString::fromLatin1(key)].toString(); !v.isEmpty()) {
                out += v + QLatin1Char('\n');
            }
        }
        out += QStringLiteral("wciśnięte: %1\n").arg(l[QStringLiteral("buttons")].toString());
        for (const QVariant& a : l[QStringLiteral("axes")].toList()) {
            out += QStringLiteral("%1 = %2\n")
                       .arg(a.toMap()[QStringLiteral("name")].toString())
                       .arg(a.toMap()[QStringLiteral("value")].toDouble(), 0, 'f', 2);
        }
    }
    return out;
}

void PadProbe::save() {
    QFile file(QCoreApplication::applicationDirPath() + QStringLiteral("/raport-pada.txt"));
    const bool ok = file.open(QIODevice::WriteOnly) && file.write(report().toUtf8()) > 0;
    saved_ =
        (ok ? QStringLiteral("Zapisano: ") : QStringLiteral("Nie udało się zapisać: ")) + file.fileName();
    emit savedChanged();
}

void PadProbe::rumble(int index) {
    int row = 0;
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) {
        XINPUT_STATE s{};
        if (XInputGetState(i, &s) == ERROR_SUCCESS && row++ == index) {
            XINPUT_VIBRATION on{40000, 40000};
            XInputSetState(i, &on);
            QTimer::singleShot(400, this, [i] {
                XINPUT_VIBRATION off{};
                XInputSetState(i, &off);
            });
        }
    }
}
