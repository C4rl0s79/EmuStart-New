import QtQuick

// Okno wyboru nad ekranem gry (instalacja, extras, odinstalowanie): sekcje pól do zaznaczenia, suma rozmiaru i
// przyciski potwierdź / ANULUJ. Pad i klawiatura: góra/dół między rzędami (sekcje, potem przyciski), lewo/prawo
// w rzędzie, Enter zaznacza, B zamyka. Pierwsze zaznaczone pole sekcji `atLeastOne` jest „główne” (język).
FocusScope {
    id: dialog

    property string title
    property string note  // tekst nad przyciskami (np. co stanie się z odznaczonymi plikami)
    // [{id, title, atLeastOne, items: [{key, label, bytes}]}]; kolejność pól = kolejność wyniku.
    property var sections: []
    property var chosen: ({})  // id sekcji → zaznaczone klucze
    property string confirmText
    property real size: 18
    signal confirmed(var chosen)
    signal canceled()

    function isOn(sectionId, key) {
        return (chosen[sectionId] || []).indexOf(key) >= 0
    }
    function toggle(section, key) {
        var list = chosen[section.id] || []
        var on = list.indexOf(key) >= 0
        if (on && section.atLeastOne && list.length === 1)
            return  // co najmniej jedno pole
        var next = {}
        for (var k in chosen)
            next[k] = chosen[k]
        next[section.id] = section.items.map(function (i) { return i.key })
                                        .filter(function (x) { return x === key ? !on : list.indexOf(x) >= 0 })
        chosen = next
    }
    readonly property real totalBytes: {
        var sum = 0
        for (var s = 0; s < sections.length; ++s)
            for (var i = 0; i < sections[s].items.length; ++i)
                if (sections[s].items[i].bytes && isOn(sections[s].id, sections[s].items[i].key))
                    sum += sections[s].items[i].bytes
        return sum
    }
    readonly property bool anyChosen: {
        for (var k in chosen)
            if (chosen[k].length > 0)
                return true
        return false
    }
    function mb(bytes) {
        return (bytes / 1000000).toLocaleString(Qt.locale("pl_PL"), "f", bytes < 10000000 ? 1 : 0) + " MB"
    }

    // Rzędy do nawigacji: pola każdej sekcji, na końcu przyciski.
    function rows() {
        var out = []
        for (var s = 0; s < sectionRepeater.count; ++s) {
            var rep = sectionRepeater.itemAt(s).chips
            var row = []
            for (var i = 0; i < rep.count; ++i)
                row.push(rep.itemAt(i))
            if (row.length > 0)
                out.push(row)
        }
        out.push(anyChosen ? [confirmButton, cancelButton] : [cancelButton])
        return out
    }
    function focusStart() {
        (anyChosen ? confirmButton : cancelButton).forceActiveFocus()
    }

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        if (a === "back") {
            dialog.canceled()
            event.accepted = true
            return
        }
        if (a !== "up" && a !== "down" && a !== "left" && a !== "right")
            return
        var all = rows()
        for (var r = 0; r < all.length; ++r) {
            var i = -1
            for (var j = 0; j < all[r].length; ++j)
                if (all[r][j].activeFocus)
                    i = j
            if (i < 0)
                continue
            if (a === "left" || a === "right") {
                all[r][Math.max(0, Math.min(all[r].length - 1, i + (a === "right" ? 1 : -1)))].forceActiveFocus()
            } else {
                var row = all[Math.max(0, Math.min(all.length - 1, r + (a === "down" ? 1 : -1)))]
                row[Math.min(i, row.length - 1)].forceActiveFocus()
            }
            break
        }
        event.accepted = true
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.background
        opacity: 0.85
    }

    Rectangle {
        id: panel
        anchors.centerIn: parent
        width: Math.min(parent.width * 0.85, dialog.size * 60)
        height: Math.min(parent.height * 0.9, body.implicitHeight + dialog.size * 3)
        radius: dialog.size * 0.6
        color: Theme.surface
        border.color: Theme.surfaceRaised
        border.width: 2
        clip: true

        Column {
            id: body
            anchors.fill: parent
            anchors.margins: dialog.size * 1.5
            spacing: dialog.size

            Text {
                objectName: "dialogTitle"
                width: parent.width
                text: dialog.title
                color: Theme.text
                font.family: Theme.displayFont
                font.pixelSize: dialog.size * 1.6
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            Repeater {
                id: sectionRepeater
                model: dialog.sections
                Column {
                    id: sectionColumn
                    required property var modelData
                    property alias chips: chipRepeater
                    width: body.width
                    spacing: dialog.size * 0.5
                    Text {
                        text: sectionColumn.modelData.title
                        color: Theme.textMuted
                        font.family: Theme.bodyFont
                        font.pixelSize: dialog.size
                        textFormat: Text.PlainText
                    }
                    Flow {
                        width: parent.width
                        spacing: dialog.size * 0.8
                        Repeater {
                            id: chipRepeater
                            model: sectionColumn.modelData.items
                            ActionButton {
                                required property var modelData
                                objectName: "opt_" + sectionColumn.modelData.id + "_" + modelData.key
                                readonly property bool on: dialog.isOn(sectionColumn.modelData.id, modelData.key)
                                // Znacznik ✓ obok koloru: wybór widać nie tylko po barwie.
                                text: (on ? "✓ " : "") + modelData.label
                                      + (modelData.bytes ? "  " + dialog.mb(modelData.bytes) : "")
                                primary: on
                                size: dialog.size * 0.9
                                onActivated: dialog.toggle(sectionColumn.modelData, modelData.key)
                            }
                        }
                    }
                }
            }
            Text {
                objectName: "dialogNote"
                width: parent.width
                visible: text.length > 0
                text: (dialog.totalBytes > 0 ? "Razem: " + dialog.mb(dialog.totalBytes) + ". " : "") + dialog.note
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: dialog.size
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            Row {
                spacing: dialog.size
                ActionButton { id: confirmButton; objectName: "dialogConfirm"; text: dialog.confirmText
                               size: dialog.size * 1.2; visible: dialog.anyChosen
                               onActivated: dialog.confirmed(dialog.chosen) }
                ActionButton { id: cancelButton; objectName: "dialogCancel"; text: "ANULUJ"; primary: false
                               size: dialog.size * 1.2; onActivated: dialog.canceled() }
            }
        }
    }
}
