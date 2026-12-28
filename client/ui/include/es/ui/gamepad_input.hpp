#pragma once

// Pad przez SDL3 na wątku UI (ARCHITECTURE §5): zdarzenia pada co 16 ms zamieniane na klawisze, które
// obsługuje `Input.qml` (A = Enter, B = Esc, krzyżak / drążek = strzałki, LB/RB = PageUp/PageDown, Start =
// F10), i wysyłane do okna z fokusem. Bez SDL3 w buildzie (ES_HAVE_SDL3) klasa nic nie robi.

#include "es/ui/pad_mapping.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <QVariantList>

namespace es::ui {

class GamepadInput : public QObject {
    Q_OBJECT

public:
    explicit GamepadInput(QObject* parent = nullptr);
    GamepadInput(const GamepadInput&) = delete;
    GamepadInput& operator=(const GamepadInput&) = delete;
    GamepadInput(GamepadInput&&) = delete;
    GamepadInput& operator=(GamepadInput&&) = delete;
    ~GamepadInput() override;

    // Klawisz Qt dla akcji (ten sam, który mapuje Input.qml).
    [[nodiscard]] static int key_of(PadAction action) noexcept;

signals:
    void padsChanged(const QVariantList& pads);  // podłączone pady: `id`, `name`
    void padUsed(const QString& kind);           // `xbox`, `ps` albo `nintendo`
    void scrolled(double amount);                // prawy drążek: wychylenie (−1…1) razy czas w sekundach

private:
    void poll();
    void repeat();
    bool direction(PadAction action, bool down);
    void publish_pads();
    static void publish_buttons();
    static void send(PadAction action);

    QTimer timer_;
    StickRepeat stick_;
    TriggerPress lt_;
    TriggerPress rt_;
    std::int16_t x_ = 0;
    std::int16_t y_ = 0;
    std::int16_t scroll_ = 0;
    QElapsedTimer scroll_clock_;
    std::int16_t pad_x_ = 0;  // krzyżak jako pełne wychylenie; ma pierwszeństwo przed drążkiem
    std::int16_t pad_y_ = 0;
    bool started_ = false;
};

}  // namespace es::ui
