import QtQuick
import EmuStart

// Klucz IGDB serwera (8-57): zapisany pokazuje tylko „jest”, nigdy wartość. Pod spodem przebieg zadania.
Column {
    id: panel
    spacing: 10

    signal down()

    readonly property bool hasId: AdminState.secrets["igdb_client_id"] === true
    readonly property bool hasSecret: AdminState.secrets["igdb_client_secret"] === true
    readonly property bool ready: hasId && hasSecret
    property bool confirming: false

    function submit() {
        AdminState.saveIgdbKey(idField.text, secretField.text)
        if (idField.text.trim() !== "" && secretField.text.trim() !== "") {
            idField.text = ""
            secretField.text = ""
        }
    }

    Text {
        objectName: "igdbStatus"
        width: parent.width
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        color: panel.ready ? Theme.textMuted : Theme.text
        font.family: Theme.bodyFont; font.pixelSize: 15
        text: panel.ready ? "Klucz IGDB jest zapisany. Serwer raz na dobę i po skanie ROM-ów rozpoznaje serie i daty premier gier, a wynik dostają wszyscy gracze."
              : panel.hasId || panel.hasSecret ? "Klucz IGDB jest niepełny. Wpisz obie części."
              : "Bez klucza IGDB serwer nie rozpoznaje serii ani dat premier. Darmowy klucz: dev.twitch.tv/console, „Register Your Application”, potem Client ID i Client Secret."
    }
    FormField {
        id: idField
        objectName: "igdbId"
        width: Math.min(parent.width, 460)
        size: 14
        label: "Client ID"
        activeFocusOnTab: true
        Keys.onDownPressed: secretField.forceActiveFocus()
    }
    FormField {
        id: secretField
        objectName: "igdbSecret"
        width: Math.min(parent.width, 460)
        size: 14
        label: "Client Secret"
        password: true
        activeFocusOnTab: true
        Keys.onUpPressed: idField.forceActiveFocus()
        Keys.onDownPressed: panel.down()
    }
    ButtonRow {
        width: parent.width
        spacing: 12
        ActionButton {
            objectName: "igdbSave"
            text: "ZAPISZ KLUCZ"
            size: 13
            primary: !panel.ready
            onActivated: panel.submit()
        }
        ActionButton {
            objectName: "igdbCheck"
            visible: panel.ready
            text: "SPRAWDŹ TERAZ"
            size: 13
            primary: true
            onActivated: AdminState.checkIgdb()
        }
        ActionButton {
            objectName: "igdbDelete"
            visible: panel.hasId || panel.hasSecret
            text: panel.confirming ? "POTWIERDŹ USUNIĘCIE" : "USUŃ KLUCZ"
            size: 13
            primary: panel.confirming
            onActivated: {
                if (panel.confirming) AdminState.deleteIgdbKey()
                panel.confirming = !panel.confirming
            }
        }
    }
    Text {
        width: parent.width
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.family: Theme.bodyFont; font.pixelSize: 14
        text: "Dane: IGDB.com i Wikidata"
    }
}
