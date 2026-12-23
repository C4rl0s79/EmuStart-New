pragma Singleton
import QtQuick

// Jedno miejsce mapowania wejścia na akcje (pad w 4f-2 przyjdzie jako te same akcje): strzałki, Enter = A,
// Esc/Backspace = B, PageUp/PageDown = LB/RB, F10/Menu = Start,
// ZoomOut/ZoomIn albo −/+ = LT/RT, F2 = X, F3 = Y. Pad (GamepadInput) wysyła te same klawisze.
QtObject {
    function action(event) {
        switch (event.key) {
        case Qt.Key_Up: return "up"
        case Qt.Key_Down: return "down"
        case Qt.Key_Left: return "left"
        case Qt.Key_Right: return "right"
        case Qt.Key_Return:
        case Qt.Key_Enter:
        case Qt.Key_Space: return "accept"
        case Qt.Key_Escape:
        case Qt.Key_Backspace: return "back"
        case Qt.Key_PageUp: return "prev"
        case Qt.Key_PageDown: return "next"
        case Qt.Key_F10:
        case Qt.Key_Menu: return "menu"
        case Qt.Key_ZoomOut:
        case Qt.Key_Minus: return "zoomOut"
        case Qt.Key_ZoomIn:
        case Qt.Key_Plus:
        case Qt.Key_Equal: return "zoomIn"
        case Qt.Key_F2: return "options"
        case Qt.Key_F3: return "preview"
        }
        return ""
    }
}
