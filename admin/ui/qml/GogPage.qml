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
    property bool confirmDisconnect: false
    readonly property var gog: AdminState.gog
    readonly property int autoMode: gog.autoDownload === undefined ? 2 : gog.autoDownload
    readonly property var actions: [
        {label: "ZALOGUJ", primary: true, run: function () { page.loggingIn = true; AdminState.gogLoginStart() }},
        {label: "SYNCHRONIZUJ LISTĘ", primary: false, run: function () { AdminState.gogSync("gog_library_refresh") }},
        {label: "SPRAWDŹ BUILDY", primary: false, run: function () { AdminState.gogSync("gog_check") }},
        {label: "SPRAWDŹ MAGAZYN", primary: false, run: function () { AdminState.gogVerify() }},
        {label: "FOLDER EXTRAS…", primary: false, run: function () { extrasPicker.open() }},
        // Przełącza po kolei: wszystkie → tylko aktualizacje → nic → wszystkie.
        {label: "POBIERAJ: " + ["NIC", "AKTUALIZACJE", "WSZYSTKIE"][page.autoMode], primary: false,
         run: function () { AdminState.setAutoDownload((page.autoMode + 2) % 3) }},
        {label: page.confirmDisconnect ? "POTWIERDŹ ODŁĄCZENIE" : "ODŁĄCZ", primary: false,
         run: function () {
             if (page.confirmDisconnect) AdminState.gogDisconnect()
             page.confirmDisconnect = !page.confirmDisconnect
         }}]

    function finish() {
        if (url.text.trim().length === 0) return
        AdminState.gogLoginFinish(url.text)
        url.text = ""
    }

    onCurrentActionChanged: if (currentAction !== 6) confirmDisconnect = false

    // Folder extras na dysku serwera (5b-5): `<folder>/<slug gry>/<plik>`; reguły ścieżki sprawdza serwer.
    FolderDialog {
        id: extrasPicker
        title: "Wybierz folder extras GOG"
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
        width: Math.min(parent.width, 640)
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
                        ["Produkty", page.gog.owned === undefined ? "—" : page.gog.owned + " posiadane / " + page.gog.ingested + " pobrane"],
                        ["Lista gier", page.gog.refreshed || "—"],
                        ["Następne sprawdzenie", page.gog.nextCheck || "—"],
                        ["Magazyn", page.gog.store || "—"],
                        ["Extras", page.gog.extras || "—"],
                        ["Pobieranie automatyczne", AdminState.autoDownloadText(page.autoMode)],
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

    Row {
        id: buttons
        anchors.top: card.bottom
        anchors.topMargin: 16
        spacing: 10
        Repeater {
            model: page.actions
            Rectangle {
                required property var modelData
                required property int index
                objectName: "gogAction_" + index
                width: label.implicitWidth + 24
                height: 36
                radius: 6
                color: modelData.primary ? Theme.primary : Theme.secondary
                border.color: page.currentAction === index && page.activeFocus && !url.activeFocus ? Theme.text : "transparent"
                border.width: 2
                Text {
                    id: label
                    anchors.centerIn: parent
                    text: modelData.label
                    color: Theme.primaryInk
                    font.family: Theme.displayFont
                    font.pixelSize: 13
                    textFormat: Text.PlainText
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: { page.currentAction = index; page.forceActiveFocus(); modelData.run() }
                }
            }
        }
    }

    // Wynik ostatniej akcji na karcie (nie tylko na dolnym pasku).
    Text {
        id: note
        objectName: "gogNote"
        anchors.top: buttons.bottom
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
        anchors.top: note.visible ? note.bottom : buttons.bottom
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
        Row {
            spacing: 10
            Rectangle {
                width: Math.min(page.width - 260, 520); height: 40; radius: 6; color: Theme.surface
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
            Rectangle {
                width: pasteLabel.implicitWidth + 24; height: 40; radius: 6; color: Theme.secondary
                Text { id: pasteLabel; anchors.centerIn: parent; text: "WKLEJ"; color: Theme.primaryInk; font.family: Theme.displayFont; font.pixelSize: 13; textFormat: Text.PlainText }
                MouseArea { anchors.fill: parent; onClicked: { url.text = ""; url.paste(); url.forceActiveFocus() } }
            }
            Rectangle {
                objectName: "gogFinish"
                width: finishLabel.implicitWidth + 24; height: 40; radius: 6; color: Theme.primary
                Text { id: finishLabel; anchors.centerIn: parent; text: "ZAKOŃCZ"; color: Theme.primaryInk; font.family: Theme.displayFont; font.pixelSize: 13; textFormat: Text.PlainText }
                MouseArea { anchors.fill: parent; onClicked: page.finish() }
            }
        }
    }
}
