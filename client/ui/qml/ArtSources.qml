import QtQuick

// Źródła grafik (7-4): klucz gracza u dostawcy, sprawdzany przed zapisem.
// Góra/dół między pozycjami, B wraca.
FocusScope {
    id: page

    property real size: 18
    property int start: 0  // od którego serwisu zacząć; za ostatnim: klucze na innych komputerach
    signal closed()

    function focusables() {
        var out = []
        for (var i = 0; i < rows.count; ++i) out = out.concat(rows.itemAt(i).order)
        return out.concat(vault.order).concat([back])
    }
    function move(step) {
        var all = focusables().filter(function (i) { return i.visible })
        for (var i = 0; i < all.length; ++i) {
            if (all[i].activeFocus) {
                all[Math.max(0, Math.min(all.length - 1, i + step))].forceActiveFocus()
                return
            }
        }
        all[0].forceActiveFocus()
    }
    Component.onCompleted: {
        AppState.syncVault()
        Qt.callLater(function () {
            var r = rows.itemAt(page.start)
            if (r) r.order[0].forceActiveFocus()
            else if (rows.count === 0 || !vault.focusFirst()) move(1)
        })
    }

    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "right": move(1); break
        case "left": move(-1); break
        case "down": case "up":
            var from = Input.focused(focusables())
            var next = from ? Input.vertical(focusables(), from, Input.action(event) === "down") : null
            if (next) next.forceActiveFocus()
            else if (!from) move(1)
            break
        case "accept": move(1); break  // Enter w polu klucza → SPRAWDŹ I ZAPISZ
        case "back": page.closed(); break
        default: return
        }
        event.accepted = true
    }

    Rectangle { anchors.fill: parent; color: Theme.background }
    MouseArea { anchors.fill: parent }

    Connections {  // pole z fokusem w widoku, razem z opisem serwisu nad nim
        target: page.Window.window
        function onActiveFocusItemChanged() {
            var item = Input.focused(page.focusables())
            if (item) wheel.reveal(item, page.size * 6)
        }
    }
    Flickable {
        id: flick
        SmoothWheel { id: wheel; target: flick }
        anchors.fill: parent
        anchors.margins: AppState.tv ? parent.height * 0.05 : 40
        contentHeight: content.implicitHeight
        clip: true
        Column {
            id: content
            width: parent.width
            spacing: page.size
            Text {
                text: "ŹRÓDŁA GRAFIK"
                color: Theme.primary
                font.family: Theme.displayFont
                font.pixelSize: page.size * 1.8
                textFormat: Text.PlainText
            }
            Text {
                width: parent.width
                wrapMode: Text.WordWrap
                text: vault.shared ? "Klucze są zaszyfrowane na Twoich komputerach i na serwerze, który nie umie ich odczytać. Każdy trafia tylko do swojego serwisu."
                                   : "Klucz zostaje zaszyfrowany na tym komputerze i jest wysyłany tylko do swojego serwisu."
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: page.size
                textFormat: Text.PlainText
            }
            Repeater {
                id: rows
                model: AppState.artSources.length
                Column {
                    id: row
                    required property int index
                    readonly property var source: AppState.artSources[index] || ({})
                    readonly property var order: [key, secret, save, open, drop]
                    width: content.width
                    spacing: page.size * 0.6
                    // Wpisany klucz zostaje do poprawienia, a znika po przyjęciu przez serwis.
                    readonly property bool saved: source.ready === true && !source.checking && !source.failed
                    onSavedChanged: if (saved) { key.text = ""; secret.text = "" }
                    Text {
                        objectName: "artState" + row.index
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: row.source.label + (row.source.ready ? ": połączone" : ": niepołączone")
                        color: Theme.text
                        font.family: Theme.bodyFont
                        font.pixelSize: page.size * 1.2
                        textFormat: Text.PlainText
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        text: row.source.about + "\nKlucz dostaniesz na: " + row.source.keyPage
                        color: Theme.textMuted
                        font.family: Theme.bodyFont
                        font.pixelSize: page.size
                        textFormat: Text.PlainText
                    }
                    FormField {
                        id: key
                        objectName: "artKey" + row.index
                        width: Math.min(parent.width, 40 * page.size)
                        size: page.size
                        password: true
                        label: (row.source.keyLabel || "Klucz API") + (row.source.ready ? " (nowy, zastąpi zapisany)" : "")
                    }
                    FormField {
                        id: secret
                        objectName: "artSecret" + row.index
                        visible: (row.source.secretLabel || "").length > 0
                        width: key.width
                        size: page.size
                        password: true
                        label: row.source.secretLabel || ""
                    }
                    ButtonRow {
                        width: parent.width
                        spacing: page.size
                        ActionButton {
                            id: save
                            objectName: "artSave" + row.index
                            text: row.source.checking ? "SPRAWDZAM…" : "SPRAWDŹ I ZAPISZ"
                            size: page.size
                            onActivated: {
                                if (row.source.checking) return
                                AppState.setArtKey(row.source.id, key.text.trim() + (secret.visible ? ":" + secret.text.trim() : ""))
                            }
                        }
                        ActionButton {
                            id: open
                            objectName: "artOpen" + row.index
                            primary: false
                            text: "OTWÓRZ W PRZEGLĄDARCE"
                            size: page.size
                            onActivated: Qt.openUrlExternally(row.source.keyPage)
                        }
                        ActionButton {
                            id: drop
                            objectName: "artDrop" + row.index
                            visible: row.source.ready === true
                            primary: false
                            text: vault.shared ? "USUŃ NA WSZYSTKICH KOMPUTERACH" : "USUŃ KLUCZ"
                            size: page.size
                            onActivated: { save.forceActiveFocus(); AppState.removeArtKey(row.source.id) }
                        }
                    }
                    Text {
                        objectName: "artMessage" + row.index
                        width: parent.width
                        wrapMode: Text.WordWrap
                        visible: text.length > 0
                        text: row.source.message || ""
                        color: row.source.failed ? Theme.warning : Theme.text
                        font.family: Theme.bodyFont
                        font.pixelSize: Math.max(page.size, 24)
                        textFormat: Text.PlainText
                    }
                }
            }
            VaultPanel {
                id: vault
                width: parent.width
                size: page.size
            }
            ActionButton {
                id: back
                objectName: "artBack"
                primary: false
                text: "WRÓĆ"
                size: page.size
                onActivated: page.closed()
            }
        }
    }
}
