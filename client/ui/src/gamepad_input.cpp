#include "es/ui/gamepad_input.hpp"

#include "es/cli/infra/game_window.hpp"
#include "es/cli/infra/pads.hpp"
#include "es/ui/android_bridge.hpp"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QWindow>

#if defined(ES_HAVE_SDL3)
#include <SDL3/SDL.h>
#endif

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>
#include <vector>

namespace es::ui {

namespace {

#if defined(ES_HAVE_SDL3)
std::optional<PadButton> button_of(Uint8 b) {
    switch (b) {
        case SDL_GAMEPAD_BUTTON_SOUTH:
            return PadButton::a;
        case SDL_GAMEPAD_BUTTON_EAST:
            return PadButton::b;
        case SDL_GAMEPAD_BUTTON_WEST:
            return PadButton::x;
        case SDL_GAMEPAD_BUTTON_NORTH:
            return PadButton::y;
        case SDL_GAMEPAD_BUTTON_BACK:
            return PadButton::back;
        case SDL_GAMEPAD_BUTTON_START:
            return PadButton::start;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:
            return PadButton::lb;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER:
            return PadButton::rb;
        case SDL_GAMEPAD_BUTTON_DPAD_UP:
            return PadButton::up;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
            return PadButton::down;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
            return PadButton::left;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
            return PadButton::right;
        default:
            return std::nullopt;
    }
}

QString kind_of(SDL_JoystickID id) {
    switch (SDL_GetGamepadTypeForID(id)) {
        case SDL_GAMEPAD_TYPE_PS3:
        case SDL_GAMEPAD_TYPE_PS4:
        case SDL_GAMEPAD_TYPE_PS5:
            return QStringLiteral("ps");
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
            return QStringLiteral("nintendo");
        default:
            return QStringLiteral("xbox");
    }
}

bool is_xinput(SDL_JoystickID id) {
    const char* const path = SDL_GetGamepadPathForID(id);
    return path != nullptr && std::string_view(path).starts_with("XInput#");
}
#endif

}  // namespace

#if defined(ES_HAVE_SDL3)
void GamepadInput::publish_pads() {
    std::vector<cli::infra::GamePad> pads;
    int count = 0;
    SDL_JoystickID* const ids = SDL_GetGamepads(&count);
    for (int i = 0; ids != nullptr && i < count; ++i) {
        cli::infra::GamePad p;
        p.xinput = is_xinput(ids[i]);
        if (p.xinput) {
            p.slot = std::clamp(SDL_GetGamepadPathForID(ids[i])[7] - '0', 0, 3);
        }
        p.vendor = SDL_GetGamepadVendorForID(ids[i]);
        p.product = SDL_GetGamepadProductForID(ids[i]);
        const char* const name = SDL_GetGamepadNameForID(ids[i]);
        p.name = name != nullptr ? name : "Pad";
        if (p.xinput) {
            p.name = p.name.substr(0, p.name.find(" #"));  // „#1” to miejsce w Windows, nie nazwa pada
        }
        SDL_Gamepad* const open = SDL_GetGamepadFromID(ids[i]);
        const char* const serial = open != nullptr ? SDL_GetGamepadSerial(open) : nullptr;
        p.id = serial != nullptr ? serial : "";
        pads.push_back(std::move(p));
    }
    SDL_free(ids);
    cli::infra::identify_pads(pads);
    QVariantList list;
    for (const cli::infra::GamePad& p : pads) {
        list.append(QVariantMap{{QStringLiteral("id"), QString::fromStdString(p.id)},
                                {QStringLiteral("name"), QString::fromStdString(p.name)}});
    }
    cli::infra::set_pads(std::move(pads));
    emit padsChanged(list);
}

// Pady XInput czyta wątek gry sam (`xinput_buttons`); tu tylko pozostałe.
void GamepadInput::publish_buttons() {
    static constexpr std::array<std::pair<SDL_GamepadButton, std::uint16_t>, 15> kMask{
        {{SDL_GAMEPAD_BUTTON_SOUTH, 0x1000},
         {SDL_GAMEPAD_BUTTON_EAST, 0x2000},
         {SDL_GAMEPAD_BUTTON_WEST, 0x4000},
         {SDL_GAMEPAD_BUTTON_NORTH, 0x8000},
         {SDL_GAMEPAD_BUTTON_BACK, 0x0020},
         {SDL_GAMEPAD_BUTTON_START, 0x0010},
         {SDL_GAMEPAD_BUTTON_GUIDE, cli::infra::kPadHome},
         {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x0100},
         {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x0200},
         {SDL_GAMEPAD_BUTTON_LEFT_STICK, 0x0040},
         {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0x0080},
         {SDL_GAMEPAD_BUTTON_DPAD_UP, 0x0001},
         {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x0002},
         {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x0004},
         {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x0008}}};
    std::uint16_t all = 0;
    int count = 0;
    SDL_JoystickID* const ids = SDL_GetGamepads(&count);
    for (int i = 0; ids != nullptr && i < count; ++i) {
        SDL_Gamepad* const pad = is_xinput(ids[i]) ? nullptr : SDL_GetGamepadFromID(ids[i]);
        for (const auto& [button, mask] : kMask) {
            if (pad != nullptr && SDL_GetGamepadButton(pad, button)) {
                all = static_cast<std::uint16_t>(all | mask);
            }
        }
    }
    SDL_free(ids);
    cli::infra::set_sdl_buttons(all);
}
#endif

GamepadInput::GamepadInput(QObject* parent) : QObject(parent) {
#if defined(ES_HAVE_SDL3)
    // Home i Select w trakcie gry (6b-22); interfejsu to nie rusza, bo `send` bez okna z fokusem nic nie
    // robi.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    started_ = SDL_Init(SDL_INIT_GAMEPAD);
    if (started_) {
        connect(&timer_, &QTimer::timeout, this, &GamepadInput::poll);
        timer_.start(16);
    }
#elif defined(Q_OS_ANDROID)
    connect(&timer_, &QTimer::timeout, this, &GamepadInput::tick);
    timer_.start(16);
    // Zdarzenia przychodzą z wątku okna Androida.
    const auto on_ui = [this](auto work) {
        QMetaObject::invokeMethod(this, std::move(work), Qt::QueuedConnection);
    };
    connect_pads({.button =
                      [this, on_ui](PadButton b, bool down, const QString& kind) {
                          on_ui([this, b, down, kind] {
                              emit padUsed(kind);
                              press(b, down);
                          });
                      },
                  .axes =
                      [this, on_ui](const PadAxes& a) {
                          on_ui([this, a] {
                              sticks(a.x, a.y, a.scroll);
                              triggers(a.lt, a.rt);
                          });
                      },
                  .devices =
                      [this, on_ui](const QVariantList& pads) {
                          on_ui([this, pads] {
                              release();
                              emit padsChanged(pads);
                          });
                      }});
#endif
}

GamepadInput::~GamepadInput() {
#if defined(ES_HAVE_SDL3)
    if (started_) {
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }
#elif defined(Q_OS_ANDROID)
    connect_pads({});
#endif
}

int GamepadInput::key_of(PadAction action) noexcept {
    switch (action) {
        case PadAction::up:
            return Qt::Key_Up;
        case PadAction::down:
            return Qt::Key_Down;
        case PadAction::left:
            return Qt::Key_Left;
        case PadAction::right:
            return Qt::Key_Right;
        case PadAction::accept:
            return Qt::Key_Return;
        case PadAction::back:
            return Qt::Key_Escape;
        case PadAction::prev:
            return Qt::Key_PageUp;
        case PadAction::next:
            return Qt::Key_PageDown;
        case PadAction::menu:
            return Qt::Key_F10;
        case PadAction::zoom_out:
            return Qt::Key_ZoomOut;
        case PadAction::zoom_in:
            return Qt::Key_ZoomIn;
        case PadAction::options:
            return Qt::Key_F2;
        case PadAction::preview:
            return Qt::Key_F3;
    }
    return 0;
}

void GamepadInput::send(PadAction action) {
    QWindow* w = QGuiApplication::focusWindow();
    if (w == nullptr) {
        return;
    }
    const int key = key_of(action);
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
    QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
    QGuiApplication::sendEvent(w, &press);
    QGuiApplication::sendEvent(w, &release);
}

void GamepadInput::repeat() {
    const bool pad = pad_x_ != 0 || pad_y_ != 0;
    if (const auto a = stick_.update(pad ? pad_x_ : x_, pad ? pad_y_ : y_, StickRepeat::Clock::now())) {
        send(*a);
    }
}

// Krzyżak: wciśnięty powtarza jak drążek. Krok od razu, więc krótkie naciśnięcie nie ginie między odczytami.
bool GamepadInput::direction(PadAction action, bool down) {
    constexpr std::int16_t kFull = 32767;
    const auto set = [&](std::int16_t& axis, std::int16_t value) {
        if (down || axis == value) {
            axis = down ? value : std::int16_t{0};
        }
        repeat();
        return true;
    };
    switch (action) {
        case PadAction::left:
            return set(pad_x_, -kFull);
        case PadAction::right:
            return set(pad_x_, kFull);
        case PadAction::up:
            return set(pad_y_, -kFull);
        case PadAction::down:
            return set(pad_y_, kFull);
        default:
            return false;
    }
}

void GamepadInput::poll() {
#if defined(ES_HAVE_SDL3)
    SDL_Event e;
    bool changed = false;
    bool buttons = false;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
            case SDL_EVENT_GAMEPAD_ADDED:
                changed = true;
                emit padUsed(kind_of(e.gdevice.which));  // właśnie podłączony
                (void)SDL_OpenGamepad(e.gdevice.which);  // zamykany przy usunięciu albo SDL_QuitSubSystem
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                changed = true;
                release();
                if (SDL_Gamepad* g = SDL_GetGamepadFromID(e.gdevice.which); g != nullptr) {
                    SDL_CloseGamepad(g);
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                buttons = true;
                if (e.gbutton.down) {
                    emit padUsed(kind_of(e.gbutton.which));
                }
                if (const auto b = button_of(e.gbutton.button)) {
                    press(*b, e.gbutton.down);
                }
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
                    x_ = e.gaxis.value;
                } else if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
                    y_ = e.gaxis.value;
                } else if (e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHTY) {
                    scroll_ = e.gaxis.value;
                } else if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER && lt_.update(e.gaxis.value)) {
                    send(PadAction::zoom_out);
                } else if (e.gaxis.axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER && rt_.update(e.gaxis.value)) {
                    send(PadAction::zoom_in);
                }
                break;
            default:
                break;
        }
    }
    if (changed) {
        publish_pads();
    }
    if (changed || buttons) {
        publish_buttons();
    }
    tick();
#endif
}

void GamepadInput::press(PadButton button, bool down) {
    const auto a = action_of(button);
    if (a && !direction(*a, down) && down) {
        send(*a);
    }
}

void GamepadInput::sticks(std::int16_t x, std::int16_t y, std::int16_t scroll) {
    x_ = x;
    y_ = y;
    scroll_ = scroll;
    repeat();
}

void GamepadInput::triggers(std::int16_t left, std::int16_t right) {
    if (lt_.update(left)) {
        send(PadAction::zoom_out);
    }
    if (rt_.update(right)) {
        send(PadAction::zoom_in);
    }
}

// Pad odłączony w trakcie trzymania nie przewija bez końca.
void GamepadInput::release() {
    lt_ = rt_ = {};
    pad_x_ = pad_y_ = x_ = y_ = scroll_ = 0;
}

void GamepadInput::tick() {
    repeat();
    // Przycięte okno nie przeskakuje potem o cały ekran.
    const double seconds =
        scroll_clock_.isValid() ? std::min(0.1, static_cast<double>(scroll_clock_.elapsed()) / 1000.0) : 0.0;
    scroll_clock_.start();
    if (const double s = scroll_of(scroll_); s != 0.0 && QGuiApplication::focusWindow() != nullptr) {
        emit scrolled(s * seconds);
    }
}

}  // namespace es::ui
