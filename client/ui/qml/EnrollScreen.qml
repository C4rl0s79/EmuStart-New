import QtQuick

// Rejestracja urządzenia (ARCHITECTURE §6.8): link ze strony serwera albo z panelu (`esn-enroll:…` z kluczem
// serwera). Login i hasło pojawiają się tylko przy linku bez kodu. Klawiatura albo pad: góra/dół, Enter na POŁĄCZ.
FocusScope {
    id: page

    readonly property real u: AppState.tv ? Theme.tvScale(width, height) : 1
    readonly property real size: AppState.tv ? Theme.tvText * u : 18
    property bool handheld: AppState.handheld
    property string scanNote
    readonly property string kind: AppState.linkKind(link.text)
    readonly property bool byLogin: kind === "login"
    readonly property bool complete: kind === "code" || byLogin && login.text !== "" && password.text !== ""
    readonly property var order: AppState.enrolling ? [stop]
        : (page.handheld ? [scan] : []).concat([link, paste]).concat(byLogin ? [login, password] : []).concat([device]).concat(complete ? [connect] : []).concat(AppState.enrollOptional ? [back] : [])
    readonly property alias linkField: link
    readonly property alias loginField: login
    readonly property alias passwordField: password
    readonly property alias connectButton: connect
    readonly property alias pasteButton: paste
    readonly property alias scanButton: scan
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
        if (complete) page.submitted(link.text, byLogin ? login.text : "", byLogin ? password.text : "", device.text)
    }
    function pasteLink() { useLink(AppState.clipboardText()) }
    // Link wklejony i zeskanowany: to samo pole i ta sama kontrola, łączy dopiero POŁĄCZ.
    function useLink(text) {
        page.scanNote = ""
        if (text !== "") link.text = text
        if (complete) connect.forceActiveFocus()
        else if (byLogin) login.forceActiveFocus()
    }
    Connections {
        target: AppState
        function onCodeScanned(text, failed) {
            if (AppState.enrolling) return
            if (failed) page.scanNote = "Skaner kodów nie działa na tym urządzeniu. Skopiuj link ze strony serwera i wklej go tutaj."
            else page.useLink(text)
        }
        function onEnrollingChanged() { if (AppState.enrolling) stop.forceActiveFocus(); else if (stop.activeFocus || !page.activeFocus) (page.complete ? connect : page.first).forceActiveFocus() }
    }

    // Telefon: pole tekstowe od razu wysuwa klawiaturę, która zasłania przyciski.
    readonly property var first: page.handheld ? scan : link
    Component.onCompleted: first.forceActiveFocus()

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        if (a === "back" && AppState.enrollOptional && !AppState.enrolling) {
            AppState.cancelEnroll()
            event.accepted = true
        } else if (a === "down" || a === "accept") {  // na przycisku Enter bierze sam przycisk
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
            width: parent.width
            wrapMode: Text.WordWrap
            text: "POŁĄCZ Z BIBLIOTEKĄ GIER"
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: page.size * 1.6
            textFormat: Text.PlainText
        }
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: "Otwórz stronę swojego serwera EmuStart, naciśnij „Pokaż link”" + (page.handheld ? " i zeskanuj kod QR albo skopiuj link i wklej go tutaj." : ", skopiuj go i wklej tutaj.") + " Nie masz adresu strony? Poproś osobę, która prowadzi serwer."
                  + (AppState.tv ? " Do wklejenia linku użyj klawiatury." : "")
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: page.size * 0.85
            textFormat: Text.PlainText
        }
        ActionButton {
            id: scan
            objectName: "scanCode"
            visible: page.handheld && !AppState.enrolling
            text: "SKANUJ KOD QR"
            size: page.size
            onActivated: AppState.scanCode()
        }
        Text {
            objectName: "scanNote"
            width: parent.width
            visible: text !== "" && !AppState.enrolling
            text: page.scanNote
            wrapMode: Text.WordWrap
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.size * 0.9
            textFormat: Text.PlainText
        }
        FormField { id: link; width: parent.width; size: page.size; enabled: !AppState.enrolling; label: "Link do połączenia"; placeholder: "esn-enroll:…" }
        ActionButton {
            id: paste
            objectName: "pasteLink"
            primary: false
            visible: !AppState.enrolling
            text: "WKLEJ LINK"
            size: page.size
            onActivated: page.pasteLink()
        }
        Text {
            objectName: "linkNote"
            width: parent.width
            visible: text !== "" && !AppState.enrolling
            text: page.kind === "bad" ? "To nie jest cały link do połączenia. Skopiuj go jeszcze raz; zaczyna się od „esn-enroll:”."
                  : page.kind === "code" ? "Link jest poprawny. Naciśnij POŁĄCZ."
                  : page.byLogin ? "Ten link wymaga konta. Wpisz login i hasło z serwera; administrator zatwierdzi " + (page.handheld ? "urządzenie." : "komputer.") : ""
            wrapMode: Text.WordWrap
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.size * 0.9
            textFormat: Text.PlainText
        }
        FormField { id: login; width: parent.width; size: page.size; visible: page.byLogin; enabled: !AppState.enrolling; label: "Login" }
        FormField { id: password; width: parent.width; size: page.size; visible: page.byLogin; enabled: !AppState.enrolling; label: "Hasło"; password: true }
        FormField {
            id: device
            width: parent.width
            size: page.size
            enabled: !AppState.enrolling
            label: page.handheld ? "Nazwa tego urządzenia (możesz ją zmienić)" : "Nazwa tego komputera (możesz ją zmienić)"
            text: AppState.defaultDeviceName()
        }
        Text {
            objectName: "enrollStage"
            width: parent.width
            visible: AppState.enrolling
            text: AppState.enrollWaiting ? "Serwer przyjął zgłoszenie. Czekam, aż administrator zatwierdzi " + (page.handheld ? "to urządzenie" : "ten komputer") + ". Program połączy się sam, nie musisz nic robić."
                                         : "Łączę się z serwerem…"
            wrapMode: Text.WordWrap
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
        ActionButton {
            id: stop
            objectName: "enrollStop"
            visible: AppState.enrolling
            primary: false
            text: AppState.enrollWaiting ? "ANULUJ OCZEKIWANIE" : "ANULUJ"
            size: page.size
            onActivated: AppState.stopEnroll()
        }
        ActionButton {
            id: connect
            objectName: "connectButton"
            visible: page.complete && !AppState.enrolling
            text: "POŁĄCZ"
            size: page.size
            onActivated: if (!AppState.enrolling) page.submit()
        }
        ActionButton {
            id: back
            objectName: "enrollBack"
            visible: AppState.enrollOptional && !AppState.enrolling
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
