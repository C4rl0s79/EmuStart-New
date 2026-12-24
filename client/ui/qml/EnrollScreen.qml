import QtQuick

// Rejestracja urządzenia (ARCHITECTURE §6.8): link z QR / panelu (`esn-enroll:…` z kluczem serwera), login, hasło,
// nazwa urządzenia. Sama klawiatura albo pad: góra/dół między polami, Enter na POŁĄCZ.
FocusScope {
    id: page

    readonly property real u: AppState.tv ? Theme.tvScale(width, height) : 1
    readonly property real size: AppState.tv ? Theme.tvText * u : 18
    readonly property var order: AppState.enrollOptional ? [link, login, password, device, connect, back] : [link, login, password, device, connect]
    readonly property alias linkField: link
    readonly property alias loginField: login
    readonly property alias passwordField: password
    readonly property alias connectButton: connect
    signal submitted(string link, string login, string password, string device)

    function move(step) {
        for (var i = 0; i < order.length; ++i) {
            if (order[i].activeFocus) {
                order[Math.max(0, Math.min(order.length - 1, i + step))].forceActiveFocus()
                return
            }
        }
        link.forceActiveFocus()
    }
    function submit() {
        page.submitted(link.text, login.text, password.text, device.text)
    }

    Component.onCompleted: link.forceActiveFocus()

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        if (a === "back" && AppState.enrollOptional && !AppState.enrolling) {
            AppState.cancelEnroll()
            event.accepted = true
        } else if (a === "down" || (a === "accept" && !connect.activeFocus)) {
            move(1)
            event.accepted = true
        } else if (a === "up") {
            move(-1)
            event.accepted = true
        }
    }

    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width * 0.8, 40 * page.size)
        spacing: page.size

        Text {
            text: "PODŁĄCZ DO SERWERA"
            color: Theme.primary
            font.family: Theme.displayFont
            font.pixelSize: page.size * 1.6
            textFormat: Text.PlainText
        }
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: "Wklej link rejestracji (esn-enroll:…) ze strony albo z panelu serwera. Link z kodem wystarczy: login i hasło możesz zostawić puste."
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: page.size * 0.85
            textFormat: Text.PlainText
        }
        FormField { id: link; width: parent.width; size: page.size; label: "Link rejestracji" }
        FormField { id: login; width: parent.width; size: page.size; label: "Login (niewymagany przy linku z kodem)" }
        FormField { id: password; width: parent.width; size: page.size; label: "Hasło (niewymagane przy linku z kodem)"; password: true }
        FormField {
            id: device
            width: parent.width
            size: page.size
            label: "Nazwa tego komputera"
            text: AppState.defaultDeviceName()
        }
        ActionButton {
            id: connect
            objectName: "connectButton"
            text: AppState.enrolling ? "ŁĄCZĘ…" : "POŁĄCZ"
            size: page.size
            onActivated: if (!AppState.enrolling) page.submit()
        }
        ActionButton {
            id: back
            objectName: "enrollBack"
            visible: AppState.enrollOptional
            primary: false
            text: "WRÓĆ BEZ ZMIAN"
            size: page.size
            onActivated: if (!AppState.enrolling) AppState.cancelEnroll()
        }
        Text {
            objectName: "enrollError"
            width: parent.width
            visible: text.length > 0
            wrapMode: Text.WordWrap
            text: AppState.enrollError
            color: Theme.warning
            font.family: Theme.bodyFont
            font.pixelSize: Math.max(page.size, 24)  // Muchomor na Nocy leśnej tylko dużym tekstem
            textFormat: Text.PlainText
        }
    }
}
