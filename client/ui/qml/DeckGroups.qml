import QtQuick

// Okno „Grupy…” (8-15): kolejność, widoczność i nazwy zakładek Decka. Zmiany działają od razu.
Window {
    id: page

    required property var host
    property string chosen     // klucz zaznaczonej zakładki
    property bool renaming: false
    readonly property int row: host.allTabs.findIndex(function (t) { return t.key === chosen })

    transientParent: null
    title: "Grupy Decka"
    width: 560
    height: 640
    minimumWidth: 420
    minimumHeight: 360
    color: Theme.background

    function toggle(tab) { host.change("tabs", tab.key, "hidden", !tab.hidden) }
    function rename() {
        if (row < 0) return
        name.text = host.allTabs[row].label
        renaming = true
        name.forceActiveFocus()
    }
    function finish(save) {
        // Pusta albo pierwotna nazwa: zakładka wraca do swojej własnej.
        if (save && row >= 0) {
            var typed = name.text.trim().slice(0, 80)
            host.change("tabs", chosen, "title", typed === host.allTabs[row].name ? "" : typed)
        }
        renaming = false
        list.forceActiveFocus()
    }
    function pick(index) {
        if (index < 0 || index >= host.allTabs.length) return
        var key = host.allTabs[index].key
        if (renaming && key !== chosen) finish(true)  // wpisana nazwa należy do poprzedniej zakładki
        chosen = key
        list.positionViewAtIndex(index, ListView.Contain)
    }
    onVisibleChanged: if (visible) { if (row < 0) pick(0); list.forceActiveFocus() }

    Text {
        id: help
        x: 20
        y: 16
        width: parent.width - 40
        text: "Ptaszek pokazuje zakładkę na pasku; serie są na końcu listy. Przeciągnij, żeby zmienić kolejność; dwuklik zmienia nazwę."
        color: Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: 15
        wrapMode: Text.Wrap
        textFormat: Text.PlainText
    }

    ListView {
        id: list
        objectName: "deckGroupList"
        x: 20
        anchors.top: help.bottom
        anchors.topMargin: 12
        anchors.bottom: foot.top
        anchors.bottomMargin: 12
        width: parent.width - 40
        clip: true
        interactive: false
        boundsBehavior: Flickable.StopAtBounds
        activeFocusOnTab: true
        model: page.host.allTabs.length  // liczba, nie lista: przestawienie nie przewija na początek
        SmoothWheel { target: list }

        Keys.onPressed: (event) => {
            var by = event.key === Qt.Key_Up ? -1 : event.key === Qt.Key_Down ? 1 : 0
            if (by !== 0 && event.modifiers & Qt.ControlModifier) page.host.move(page.chosen, page.row + by)
            else if (by !== 0) page.pick(page.row + by)
            else if (event.key === Qt.Key_Space && page.row >= 0) page.toggle(page.host.allTabs[page.row])
            else if (event.key === Qt.Key_F2) page.rename()
            else if (event.key === Qt.Key_Escape) page.close()
            else return
            event.accepted = true
        }

        delegate: Rectangle {
            id: line
            required property int index
            readonly property var tab: page.host.allTabs[index] || ({label: "", name: "", games: 0, hidden: false, series: false})
            objectName: "deckGroup_" + index
            width: ListView.view.width
            height: 40
            radius: 6
            color: index === page.row ? Theme.surfaceRaised : "transparent"
            border.color: index === page.row && list.activeFocus ? Theme.focusRing : "transparent"
            border.width: 2
            Accessible.role: Accessible.CheckBox
            Accessible.name: tab.label
            Accessible.checked: !tab.hidden

            Rectangle {
                id: box
                x: 10
                anchors.verticalCenter: parent.verticalCenter
                width: 22
                height: 22
                radius: 4
                color: line.tab.hidden ? "transparent" : Theme.primary
                border.color: line.tab.hidden ? Theme.textMuted : Theme.primary
                border.width: 2
                Text {
                    anchors.centerIn: parent
                    visible: !line.tab.hidden
                    text: "✓"
                    color: Theme.primaryInk
                    font.family: Theme.bodyFont
                    font.pixelSize: 16
                    font.bold: true
                }
            }
            Text {
                x: 44
                width: count.x - x - 12
                height: parent.height
                text: line.tab.label + (line.tab.label !== line.tab.name ? "  (" + line.tab.name + ")" : "")
                color: line.tab.hidden ? Theme.textMuted : Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: 17
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
                textFormat: Text.PlainText
            }
            Text {
                id: count
                x: parent.width - width - 12
                height: parent.height
                text: (line.tab.series ? "seria  ·  " : "") + "gier: " + line.tab.games
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: 14
                verticalAlignment: Text.AlignVCenter
                textFormat: Text.PlainText
            }
        }

        MouseArea {  // jeden dla całej listy: wiersz pod kursorem zmienia się w trakcie przeciągania
            anchors.fill: parent
            property bool dragging: false
            function at(y) { return Math.max(0, Math.min(list.count - 1, Math.floor((y + list.contentY - list.originY) / 40))) }
            onPressed: (event) => {
                list.forceActiveFocus()
                dragging = false
                if (event.y + list.contentY - list.originY >= list.count * 40) return
                page.pick(at(event.y))
                dragging = event.x >= 44
                if (!dragging) page.toggle(page.host.allTabs[page.row])
            }
            onPositionChanged: (event) => {
                if (!dragging || at(event.y) === page.row) return
                page.host.move(page.chosen, at(event.y))
                list.positionViewAtIndex(page.row, ListView.Contain)
            }
            onDoubleClicked: (event) => { if (event.x >= 44 && page.row >= 0) page.rename() }
        }
    }

    Column {
        id: foot
        x: 20
        width: parent.width - 40
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 16
        spacing: 12
        FormField {
            id: name
            objectName: "deckGroupName"
            visible: page.renaming
            width: parent.width
            size: 17
            label: "Nazwa zakładki (pusta = pierwotna)"
            Keys.onPressed: (event) => {
                if (event.key === Qt.Key_Escape) page.finish(false)
                else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) page.finish(true)
                else return
                event.accepted = true
            }
        }
        ButtonRow {
            width: parent.width
            ActionButton { size: 16; quiet: true; primary: false; visible: !page.renaming; text: "Wyżej"; onActivated: page.host.move(page.chosen, page.row - 1) }
            ActionButton { size: 16; quiet: true; primary: false; visible: !page.renaming; text: "Niżej"; onActivated: page.host.move(page.chosen, page.row + 1) }
            ActionButton { size: 16; quiet: true; primary: false; visible: !page.renaming; text: "Zmień nazwę"; onActivated: page.rename() }
            ActionButton { size: 16; quiet: true; primary: false; visible: !page.renaming; text: page.host.allTabs.some(function (t) { return t.series }) ? "Wszystkie bez serii" : "Wszystkie"; onActivated: page.host.eachTab({hidden: false}, true) }
            ActionButton { size: 16; quiet: true; primary: false; visible: !page.renaming; text: "Żadna"; onActivated: page.host.eachTab({hidden: true}) }
            ActionButton { size: 16; quiet: true; primary: false; visible: page.renaming; text: "Anuluj"; onActivated: page.finish(false) }
            ActionButton { size: 16; text: page.renaming ? "Zapisz" : "Gotowe"; onActivated: page.renaming ? page.finish(true) : page.close() }
        }
    }
}
