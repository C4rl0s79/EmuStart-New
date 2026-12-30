pragma Singleton
import QtQuick

// Jedno miejsce mapowania wejścia na akcje (pad w 4f-2 przyjdzie jako te same akcje): strzałki, Enter = A,
// Esc/Backspace = B, PageUp/PageDown = LB/RB, F10/Menu = Start,
// ZoomOut/ZoomIn albo −/+ = LT/RT, F2 = X, F3 = Y. Pad (GamepadInput) wysyła te same klawisze.
QtObject {
    // Podpowiedzi piszemy nazwami Xbox; ten sam przycisk (to samo miejsce) na padzie PlayStation i Nintendo.
    readonly property var padNames: ({
        ps: {A: "✕", B: "○", X: "□", Y: "△", LB: "L1", RB: "R1", LT: "L2", RT: "R2", START: "OPTIONS"},
        nintendo: {A: "B", B: "A", X: "Y", Y: "X", LB: "L", RB: "R", LT: "ZL", RT: "ZR", START: "+"}
    })
    function padName(buttons) {
        var names = padNames[AppState.padKind] || {}
        return buttons.split(" ").map(function (b) { return names[b] || b }).join(" ")
    }

    // Kolejka pobierania otwierana z każdego ekranu TV (obsługa w Main.qml).
    readonly property var queueHint: ({button: "Y", label: "Pobieranie" + (AppState.queue.length > 0 ? " (" + AppState.queue.length + ")" : "")})

    // Dotyk: podpowiedź pada jest przyciskiem i robi to samo.
    function press(button) {
        AppState.pressKey(({A: Qt.Key_Return, B: Qt.Key_Escape, X: Qt.Key_F2, Y: Qt.Key_F3, START: Qt.Key_F10, LB: Qt.Key_PageUp,
                            RB: Qt.Key_PageDown, LT: Qt.Key_ZoomOut, RT: Qt.Key_ZoomIn})[button])
    }

    property int keyboards: 0  // otwarte klawiatury ekranowe; okna wyskakujące same czekają na ich zamknięcie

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
        case Qt.Key_Back:  // „wstecz” Androida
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

    // Góra/dół po ekranie, nie po kolejności: element najbliższej linii nad albo pod `from`, najbliżej jego lewej
    // krawędzi. Rzędy przycisków zawijają się różnie zależnie od okna. Brak takiej linii: null.
    function vertical(items, from, down) {
        var p = from.mapToItem(null, 0, 0)
        var best = null, bestY = 0, bestX = 0
        for (var i = 0; i < items.length; ++i) {
            var it = items[i]
            var half = Math.min(it.height, from.height) / 2
            var q = it.mapToItem(null, 0, 0)
            var dy = (q.y + it.height / 2 - p.y - from.height / 2) * (down ? 1 : -1)
            var dx = Math.abs(q.x - p.x)
            if (it === from || !it.visible || dy <= half)
                continue
            if (!best || dy < bestY - half || (dy < bestY + half && dx < bestX)) {
                best = it; bestY = dy; bestX = dx
            }
        }
        return best
    }
    // Tab w polu i na przycisku: następne pole albo przycisk po kolei. Z okna nałożonego na ekran (`tabFence`) nie wychodzi
    // na to, co jest pod spodem; bez takiego okna działa zwykły Tab.
    function tab(item, event, forward) {
        function fenceOf(i) { while (i && i.tabFence !== true) i = i.parent; return i }
        var fence = fenceOf(item.parent)
        event.accepted = !!fence
        if (!fence) return
        var next = item.nextItemInFocusChain(forward)
        for (var n = 0; next && next !== item && n < 500; ++n) {
            if (fenceOf(next.parent) === fence) { next.forceActiveFocus(forward ? Qt.TabFocusReason : Qt.BacktabFocusReason); return }
            next = next.nextItemInFocusChain(forward)
        }
    }
    function focused(items) {
        for (var i = 0; i < items.length; ++i)
            if (items[i].activeFocus) return items[i]
        return null
    }
}
