#include "es/ui/gamepad_input.hpp"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QWindow>

#if defined(ES_HAVE_SDL3)
#include <SDL3/SDL.h>
#endif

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
#endif

}  // namespace

GamepadInput::GamepadInput(QObject* parent) : QObject(parent) {
#if defined(ES_HAVE_SDL3)
    // Zdarzenia pada tylko, gdy okno klienta ma fokus (gra uruchomiona z klienta dostaje pad sama).
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    started_ = SDL_Init(SDL_INIT_GAMEPAD);
    if (started_) {
        connect(&timer_, &QTimer::timeout, this, &GamepadInput::poll);
        timer_.start(16);
    }
#endif
}

GamepadInput::~GamepadInput() {
#if defined(ES_HAVE_SDL3)
    if (started_) {
        SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }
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

void GamepadInput::poll() {
#if defined(ES_HAVE_SDL3)
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
            case SDL_EVENT_GAMEPAD_ADDED:
                (void)SDL_OpenGamepad(e.gdevice.which);  // zamykany przy usunięciu albo SDL_QuitSubSystem
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                if (SDL_Gamepad* g = SDL_GetGamepadFromID(e.gdevice.which); g != nullptr) {
                    SDL_CloseGamepad(g);
                }
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
                if (const auto b = button_of(e.gbutton.button)) {
                    if (const auto a = action_of(*b)) {
                        send(*a);
                    }
                }
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
                    x_ = e.gaxis.value;
                } else if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
                    y_ = e.gaxis.value;
                }
                break;
            default:
                break;
        }
    }
    if (const auto a = stick_.update(x_, y_, StickRepeat::Clock::now())) {
        send(*a);
    }
#endif
}

}  // namespace es::ui
