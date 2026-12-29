import QtQuick

// Okno wyboru nad ekranem gry (instalacja, DLC, extras, odinstalowanie): sekcje pól do zaznaczenia, suma rozmiaru
// i przyciski potwierdź / ANULUJ. Pad i klawiatura: góra/dół między widocznymi rzędami pól (potem przyciski),
// lewo/prawo w rzędzie, Enter zaznacza, B zamyka. Długie listy przewijają się za fokusem (pasek z prawej); tytuł,
// suma i przyciski zostają na miejscu. Sekcja z wieloma polami ma WSZYSTKIE / ŻADNE. Pierwsze zaznaczone pole
// sekcji `atLeastOne` jest „główne” (język). Sekcja `single`: zaznaczenie pola odznacza pozostałe (jeden język).
FocusScope {
    id: dialog
    readonly property bool tabFence: true  // Input.tab

    property string title
    property string note  // tekst nad przyciskami (np. co stanie się z odznaczonymi plikami)
    // [{id, title, atLeastOne, single, sideBySide, items: [{key, label, bytes}]}]; kolejność pól = kolejność wyniku.
    property var sections: []
    property var chosen: ({})  // id sekcji → zaznaczone klucze
    property string confirmText
    property string otherText  // drugi przycisk obok potwierdzenia; pusty = brak
    property bool allowEmpty: false  // potwierdzenie także bez zaznaczonych pól
    property bool showTotal: true  // suma zaznaczonych pozycji
    property bool careful: false  // zmienia albo usuwa coś na dysku: na start zaznaczone jest ANULUJ
    property bool danger: false  // potwierdzenie usuwa albo odbiera dostęp: przycisk ostrzegawczy
    property real size: 18
    signal confirmed(var chosen)
    signal other()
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
        next[section.id] = section.single ? [key]
                         : section.items.map(function (i) { return i.key })
                                        .filter(function (x) { return x === key ? !on : list.indexOf(x) >= 0 })
        chosen = next
    }
    function setAll(section, on) {
        var next = {}
        for (var k in chosen)
            next[k] = chosen[k]
        next[section.id] = on ? section.items.map(function (i) { return i.key }) : []
        chosen = next
    }
    function allOn(section) {
        return (chosen[section.id] || []).length === section.items.length
    }
    readonly property bool canConfirm: anyChosen || allowEmpty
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

    // Rzędy do nawigacji: WSZYSTKIE/ŻADNE i widoczne linie pól każdej sekcji (Flow łamie długą listę), na końcu
    // przyciski.
    function rows() {
        var out = []
        for (var s = 0; s < sectionRepeater.count; ++s) {
            var sec = sectionRepeater.itemAt(s)
            if (sec.allButton.visible)
                out.push([sec.allButton])
            var row = []
            for (var i = 0; i < sec.chips.count; ++i) {
                var chip = sec.chips.itemAt(i)
                if (row.length > 0 && chip.y !== row[row.length - 1].y) {
                    out.push(row)
                    row = []
                }
                row.push(chip)
            }
            if (row.length > 0)
                out.push(row)
        }
        out.push([confirmButton, otherButton, cancelButton].filter(function (b) { return b.visible }))
        return out
    }
    function focusStart() {
        (canConfirm && !careful ? confirmButton : cancelButton).forceActiveFocus()
    }
    // Fokus zawsze w widoku listy.
    function reveal(item) {
        flickWheel.reveal(item, dialog.size * 0.5)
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
                id: titleText
                objectName: "dialogTitle"
                width: parent.width
                text: dialog.title
                color: Theme.text
                font.family: Theme.displayFont
                font.pixelSize: dialog.size * 1.6
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            Item {
                width: parent.width
                // Lista bierze tyle, ile zostaje po tytule, sumie i przyciskach.
                height: Math.min(sectionsColumn.implicitHeight,
                                 dialog.height * 0.9 - dialog.size * 3 - titleText.height - noteText.height
                                 - buttons.height - body.spacing * 3)
                Flickable {
                    id: flick
                    objectName: "dialogList"
                    anchors.fill: parent
                    anchors.leftMargin: -edge  // zaznaczone pole rośnie; bez zapasu lista ucina mu brzeg
                    anchors.rightMargin: scrollBar.visible ? dialog.size : 0
                    readonly property real edge: dialog.size * 0.6
                    contentHeight: sectionsColumn.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    SmoothWheel { id: flickWheel; target: flick }
                    Column {
                        id: sectionsColumn
                        x: flick.edge
                        width: flick.width - flick.edge
                        spacing: dialog.size
                        Repeater {
                            id: sectionRepeater
                            model: dialog.sections
                            Column {
                                id: sectionColumn
                                required property var modelData
                                property alias chips: chipRepeater
                                property alias allButton: allToggle
                                width: sectionsColumn.width
                                spacing: dialog.size * 0.5
                                ButtonRow {
                                    spacing: dialog.size
                                    Text {
                                        text: sectionColumn.modelData.title
                                        color: Theme.textMuted
                                        font.family: Theme.bodyFont
                                        font.pixelSize: dialog.size
                                        textFormat: Text.PlainText
                                    }
                                    ActionButton {
                                        id: allToggle
                                        objectName: "all_" + sectionColumn.modelData.id
                                        visible: !sectionColumn.modelData.atLeastOne && !sectionColumn.modelData.sideBySide
                                                 && sectionColumn.modelData.items.length > 3
                                        readonly property bool on: dialog.allOn(sectionColumn.modelData)
                                        text: on ? "ŻADNE" : "WSZYSTKIE"
                                        primary: false
                                        size: dialog.size * 0.8
                                        onActivated: dialog.setAll(sectionColumn.modelData, !on)
                                        onActiveFocusChanged: if (activeFocus) dialog.reveal(this)
                                    }
                                }
                                ButtonRow {
                                    spacing: dialog.size * 0.8
                                    Repeater {
                                        id: chipRepeater
                                        model: sectionColumn.modelData.items
                                        ActionButton {
                                            required property var modelData
                                            objectName: "opt_" + sectionColumn.modelData.id + "_" + modelData.key
                                            readonly property bool on: dialog.isOn(sectionColumn.modelData.id,
                                                                                   modelData.key)
                                            // Znacznik ✓ obok koloru: wybór widać nie tylko po barwie.
                                            // Główny język: pierwszy zaznaczony, gdy zaznaczonych jest kilka.
                                            readonly property bool primaryLang: on && sectionColumn.modelData.atLeastOne === true
                                                && (dialog.chosen[sectionColumn.modelData.id] || []).length > 1
                                                && dialog.chosen[sectionColumn.modelData.id][0] === modelData.key
                                            text: (on ? "✓ " : "") + modelData.label + (primaryLang ? " · GŁÓWNY" : "")
                                                  + (modelData.bytes ? "  " + dialog.mb(modelData.bytes) : "")
                                            primary: on
                                        quiet: true
                                            size: dialog.size * 0.9
                                            // Listy (DLC, extras) jedna pozycja pod drugą; języki obok siebie.
                                            alignLeft: !sectionColumn.modelData.atLeastOne && !sectionColumn.modelData.sideBySide
                                            width: alignLeft ? sectionColumn.width : implicitWidth
                                            onActivated: dialog.toggle(sectionColumn.modelData, modelData.key)
                                            onActiveFocusChanged: if (activeFocus) dialog.reveal(this)
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                // Pasek przewijania: widać, że lista ma ciąg dalszy; kółko myszy przewija `flick`.
                Rectangle {
                    id: scrollBar
                    objectName: "dialogScrollBar"
                    visible: flick.contentHeight > flick.height + 1
                    anchors.right: parent.right
                    width: dialog.size * 0.4
                    height: parent.height
                    radius: width / 2
                    color: Theme.surfaceRaised
                    Rectangle {
                        width: parent.width
                        radius: width / 2
                        color: Theme.textMuted
                        height: Math.max(parent.width * 2, parent.height * flick.height / Math.max(1, flick.contentHeight))
                        y: (parent.height - height) * flick.contentY / Math.max(1, flick.contentHeight - flick.height)
                    }
                }
            }
            Text {
                id: noteText
                objectName: "dialogNote"
                width: parent.width
                visible: text.length > 0
                text: (dialog.showTotal && dialog.totalBytes > 0 ? "Razem: " + dialog.mb(dialog.totalBytes) + ". " : "") + dialog.note
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: dialog.size
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            ButtonRow {
                id: buttons
                spacing: dialog.size
                ActionButton { id: confirmButton; objectName: "dialogConfirm"; text: dialog.confirmText; danger: dialog.danger
                               size: dialog.size * 1.1; visible: dialog.canConfirm
                               onActivated: dialog.confirmed(dialog.chosen) }
                ActionButton { id: otherButton; objectName: "dialogOther"; text: dialog.otherText; primary: false
                               size: dialog.size * 1.1; visible: dialog.otherText !== ""; onActivated: dialog.other() }
                ActionButton { id: cancelButton; objectName: "dialogCancel"; text: "ANULUJ"; primary: false
                               size: dialog.size * 1.1; quiet: true; onActivated: dialog.canceled() }
            }
        }
    }
}
