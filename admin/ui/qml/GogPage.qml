import QtQuick
import QtQuick.Dialogs
import EmuStart

// Sekcja GOG (5a-10, wygląd: decyzja użytkownika): karta stanu konta, rząd przycisków, pole na wklejony adres
// końcowy tylko w trakcie logowania. Lewo/prawo wybiera przycisk, Enter wywołuje, dół → pole adresu.
FocusScope {
    id: page

    // Wyjście do menu: „wstecz” albo „w lewo” na pierwszym przycisku.
    signal leave()

    property int currentAction: 0
    property bool loggingIn: false
    readonly property var gog: AdminState.gog
    readonly property int autoMode: gog.autoDownload === undefined ? 2 : gog.autoDownload
    readonly property var actions: [
        {label: gog.state === "connected" ? "ZALOGUJ PONOWNIE" : "ZALOGUJ", primary: gog.state !== "connected", run: function () { page.loggingIn = true; AdminState.gogLoginStart() }},
        {label: "WYBIERZ FOLDER NA DODATKI…", primary: false, run: function () { extrasPicker.open() }},
        {label: "ODŁĄCZ KONTO GOG", danger: true, run: function () {
            Window.window.ask({title: "Odłączyć konto GOG?", button: "ODŁĄCZ KONTO",
                note: "Serwer przestanie pobierać i sprawdzać gry z GOG. Gry, które już pobrał, zostają.",
                run: function () { AdminState.gogDisconnect() }})
        }},
        // Jedyne miejsce, w którym wybiera się, co serwer pobiera sam (8-88). Kolejność = wartość ustawienia.
        mode(0, "NIC"), mode(1, "TYLKO NOWE WERSJE POBRANYCH GIER"), mode(2, "WSZYSTKIE GRY Z KONTA")]
    readonly property int firstMode: 3
    function mode(value, label) {
        var on = page.autoMode === value
        return {label: (on ? "● " : "○ ") + label, primary: on, run: function () { AdminState.setAutoDownload(value) }}
    }

    function finish() {
        if (url.text.trim().length === 0) return
        AdminState.gogLoginFinish(url.text)
        url.text = ""
    }

    // Folder extras na dysku serwera (5b-5): `<folder>/<slug gry>/<plik>`; reguły ścieżki sprawdza serwer.
    FolderDialog {
        id: extrasPicker
        title: "Wybierz folder na dodatki z GOG"
        onAccepted: AdminState.setExtrasFolder(
            decodeURIComponent(selectedFolder.toString().replace(/^file:\/{2,3}/, "")).replace(/\//g, "\\"))
    }

    Connections {
        target: AdminState
        function onGogLoginUrlChanged() {
            if (AdminState.gogLoginUrl.length > 0) Qt.openUrlExternally(AdminState.gogLoginUrl)
        }
        function onGogChanged() {
            if (AdminState.gog.state === "connected") page.loggingIn = false
        }
    }

    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "left": if (currentAction === 0) page.leave(); else currentAction -= 1; break
        case "back": page.leave(); break
        case "right": currentAction = Math.min(actions.length - 1, currentAction + 1); break
        case "accept": actions[currentAction].run(); break
        case "down": if (loggingIn) url.forceActiveFocus(); break
        default: return
        }
        event.accepted = true
    }

    Rectangle {
        id: card
        width: Math.min(parent.width, 960)
        height: fields.implicitHeight + 32
        radius: 8
        color: Theme.surface
        Column {
            id: fields
            x: 20; y: 16
            spacing: 8
            Repeater {
                model: [["Konto", page.gog.stateText === undefined ? "—"
                         : page.gog.stateText.toUpperCase() + (page.gog.userId ? " (id " + page.gog.userId + ")" : "")],
                        ["Gry", page.gog.owned === undefined ? "—" : page.gog.owned + " na koncie, " + page.gog.ingested + " na serwerze"],
                        ["Lista gier z dnia", page.gog.refreshed || "—"],
                        ["Następne sprawdzenie", page.gog.nextCheck || "—"],
                        ["Pliki gier", page.gog.store || "—"],
                        ["Folder na dodatki", page.gog.extras || "—"],
                        ["Serwer sam pobiera", AdminState.autoDownloadText(page.autoMode)],
                        ["Ostatni błąd", page.gog.error || "—"]]
                Row {
                    required property var modelData
                    spacing: 16
                    Text {
                        width: 200
                        text: modelData[0]
                        color: Theme.textMuted
                        font.family: Theme.bodyFont
                        font.pixelSize: 15
                        textFormat: Text.PlainText
                    }
                    Text {
                        objectName: "gog_" + modelData[0]
                        width: card.width - 260
                        wrapMode: Text.Wrap
                        text: modelData[1]
                        color: Theme.text
                        font.family: Theme.bodyFont
                        font.pixelSize: 15
                        textFormat: Text.PlainText
                    }
                }
            }
        }
    }

    ButtonRow {
        id: buttons
        anchors.top: card.bottom
        anchors.topMargin: 16
        width: page.width
        Repeater {
            model: page.actions.slice(0, page.firstMode)
            delegate: actionButton
        }
    }
    Text {
        id: modesTitle
        anchors.top: buttons.bottom
        anchors.topMargin: 20
        text: "Co serwer ma pobierać sam:"
        color: Theme.text
        font.family: Theme.bodyFont
        font.pixelSize: 16
    }
    ButtonRow {
        id: modes
        anchors.top: modesTitle.bottom
        anchors.topMargin: 8
        width: page.width
        Repeater {
            model: page.actions.slice(page.firstMode)
            delegate: actionButton
        }
    }
    Component {
        id: actionButton
            ActionButton {
                required property var modelData
                readonly property int number: page.actions.findIndex(function (a) { return a.label === modelData.label })
                objectName: "gogAction_" + number
                marked: page.currentAction === number && page.activeFocus && !url.activeFocus
                activeFocusOnTab: false
                primary: modelData.primary === true
                danger: modelData.danger === true
                text: modelData.label
                size: 13
                onActivated: { page.currentAction = number; page.forceActiveFocus(); modelData.run() }
            }
    }

    // Wynik ostatniej akcji na karcie (nie tylko na dolnym pasku).
    Text {
        id: note
        objectName: "gogNote"
        anchors.top: modes.bottom
        anchors.topMargin: 12
        width: page.width
        wrapMode: Text.Wrap
        visible: text.length > 0
        text: AdminState.message
        color: Theme.text
        font.family: Theme.bodyFont
        font.pixelSize: 16
        textFormat: Text.PlainText
    }

    Column {
        id: login
        visible: page.loggingIn
        anchors.top: note.visible ? note.bottom : modes.bottom
        anchors.topMargin: 20
        spacing: 8
        Text {
            width: page.width
            wrapMode: Text.Wrap
            text: "Zaloguj się na stronie GOG otwartej w przeglądarce, skopiuj adres końcowy (z code=) i wklej go tutaj."
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 14
            textFormat: Text.PlainText
        }
        ButtonRow {
            width: page.width
            Rectangle {
                width: Math.min(page.width, 520); height: 40; radius: 6; color: Theme.surface
                border.color: url.activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
                TextInput {
                    id: url
                    objectName: "gogUrl"
                    anchors.fill: parent; anchors.margins: 10
                    verticalAlignment: TextInput.AlignVCenter
                    clip: true
                    color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
                    activeFocusOnTab: true
                    Keys.onReturnPressed: page.finish()
                    Keys.onUpPressed: { url.focus = false; page.forceActiveFocus() }
                    Keys.onEscapePressed: { url.focus = false; page.forceActiveFocus() }
                    Text { visible: parent.text.length === 0; text: "https://embed.gog.com/on_login_success?…"; color: Theme.textMuted; font: parent.font }
                }
            }
            ActionButton {
                text: "WKLEJ"; primary: false; size: 13
                onActivated: { url.text = ""; url.paste(); url.forceActiveFocus() }
            }
            ActionButton {
                objectName: "gogFinish"
                text: "DOKOŃCZ LOGOWANIE"; size: 13
                onActivated: page.finish()
            }
        }
    }
}
