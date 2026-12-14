import QtQuick
import EmuStart

// Tabela sekcji panelu: nagłówek, wiersze z kolumnami i przyciskami akcji. `columns` = [{key, label, width, bar?}]
// (`bar`: pole z ułamkiem 0–1 → pasek postępu pod tekstem),
// `actions(row)` = [{label, primary, run: function}]. Góra/dół wybiera wiersz, lewo/prawo przycisk, Enter wywołuje.
FocusScope {
    id: table

    property var rows: []
    property var columns: []
    property var actions: function (row) { return [] }
    property string emptyText: "Brak pozycji."
    property bool actionsOnCurrentRow: false  // długa lista z kilkoma przyciskami: kolumny reszty wierszy widoczne
    property int currentRow: 0
    property int currentAction: 0
    readonly property alias list: view

    function activate() {
        if (rows.length === 0) return
        var acts = actions(rows[currentRow])
        if (currentAction < acts.length) acts[currentAction].run()
    }

    // Nowa lista (odświeżenie) zeruje pozycję ListView: wiersz zostaje wybrany i widoczny.
    onRowsChanged: {
        currentRow = Math.min(currentRow, Math.max(0, rows.length - 1))
        currentAction = 0
        Qt.callLater(function () { view.currentIndex = currentRow; view.positionViewAtIndex(currentRow, ListView.Contain) })
    }
    onCurrentRowChanged: view.currentIndex = currentRow

    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "up": currentRow = Math.max(0, currentRow - 1); currentAction = 0; break
        case "down": currentRow = Math.min(rows.length - 1, currentRow + 1); currentAction = 0; break
        case "left": currentAction = Math.max(0, currentAction - 1); break
        case "right":
            if (rows.length > 0) currentAction = Math.min(actions(rows[currentRow]).length - 1, currentAction + 1)
            break
        case "accept": activate(); break
        default: return
        }
        event.accepted = true
    }

    Row {
        id: header
        x: 16
        spacing: 16
        Repeater {
            model: table.columns
            Text {
                width: modelData.width
                text: modelData.label.toUpperCase()
                color: Theme.accentPixel
                font.family: Theme.pixelFont
                font.pixelSize: 11
                textFormat: Text.PlainText
            }
        }
    }

    ListView {
        id: view
        anchors.top: header.bottom
        anchors.topMargin: 10
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        clip: true
        model: table.rows
        highlightMoveVelocity: -1  // stały krótki czas zamiast 400 px/s: skok o setki wierszy bez czekania
        highlightMoveDuration: 120
        delegate: Rectangle {
            id: rowItem
            required property var modelData
            required property int index
            readonly property bool current: index === table.currentRow
            width: ListView.view.width - 16  // miejsce na pasek przewijania
            height: 48
            color: current ? Theme.surfaceRaised : (index % 2 === 0 ? Theme.surface : Theme.background)
            border.color: current && table.activeFocus ? Theme.focusRing : "transparent"
            border.width: 2
            MouseArea {
                anchors.fill: parent
                onClicked: { table.currentRow = rowItem.index; table.forceActiveFocus() }
            }
            Row {
                anchors.verticalCenter: parent.verticalCenter
                x: 16
                spacing: 16
                Repeater {
                    model: table.columns
                    Text {
                        width: modelData.width
                        elide: Text.ElideRight
                        text: rowItem.modelData[modelData.key] === undefined ? "" : String(rowItem.modelData[modelData.key])
                        color: Theme.text
                        font.family: Theme.bodyFont
                        font.pixelSize: 15
                        textFormat: Text.PlainText
                        // Kolumna z `bar`: pasek postępu pod tekstem (ułamek 0–1 z pola `bar`; < 0 = brak).
                        readonly property real fraction: modelData.bar === undefined
                            || rowItem.modelData[modelData.bar] === undefined ? -1 : rowItem.modelData[modelData.bar]
                        Rectangle {
                            objectName: "cellBar"
                            visible: parent.fraction >= 0
                            anchors.top: parent.bottom; anchors.topMargin: 3
                            width: parent.width; height: 5; radius: 2
                            color: Theme.surfaceRaised
                            Rectangle {
                                height: parent.height; radius: 2
                                width: parent.width * Math.min(1, Math.max(0, parent.parent.fraction))
                                color: Theme.primary
                            }
                        }
                    }
                }
            }
            Row {
                anchors.verticalCenter: parent.verticalCenter
                anchors.right: parent.right
                anchors.rightMargin: 12
                spacing: 8
                visible: !table.actionsOnCurrentRow || rowItem.current
                Repeater {
                    model: table.actions(rowItem.modelData)
                    Rectangle {
                        required property var modelData
                        required property int index
                        objectName: "action_" + modelData.label
                        readonly property bool selected: rowItem.current && table.currentAction === index
                        width: actionLabel.implicitWidth + 24
                        height: 30
                        radius: 6
                        color: modelData.primary ? Theme.primary : Theme.secondary
                        border.color: selected && table.activeFocus ? Theme.text : "transparent"
                        border.width: 2
                        Text {
                            textFormat: Text.PlainText
                            id: actionLabel
                            anchors.centerIn: parent
                            text: modelData.label
                            color: Theme.primaryInk
                            font.family: Theme.displayFont
                            font.pixelSize: 13
                        }
                        MouseArea { anchors.fill: parent; onClicked: modelData.run() }
                    }
                }
            }
        }
    }

    // Pasek przewijania (prośba użytkownika 2026-12-14): widoczny, gdy lista nie mieści się; uchwyt przeciągany,
    // klik w tor przewija o stronę.
    Rectangle {
        id: scrollTrack
        objectName: "scrollBar"
        visible: view.contentHeight > view.height
        anchors.top: view.top
        anchors.bottom: view.bottom
        anchors.right: view.right
        width: 12; radius: 6
        color: Theme.surface
        MouseArea {
            anchors.fill: parent
            onClicked: (mouse) => {
                var page = mouse.y < handle.y ? -view.height : mouse.y > handle.y + handle.height ? view.height : 0
                view.contentY = Math.max(view.originY, Math.min(view.contentY + page,
                                         view.originY + view.contentHeight - view.height))
            }
        }
        Rectangle {
            id: handle
            x: 2; width: parent.width - 4; radius: 4
            height: Math.max(32, parent.height * view.visibleArea.heightRatio)
            y: (parent.height - height) * (view.visibleArea.yPosition / Math.max(0.0001, 1 - view.visibleArea.heightRatio))
            color: drag.pressed ? Theme.primary : Theme.textMuted
            MouseArea {
                id: drag
                anchors.fill: parent
                property real grab: 0
                onPressed: (mouse) => { grab = mouse.y }
                onPositionChanged: (mouse) => {
                    var room = scrollTrack.height - handle.height
                    if (room <= 0) return
                    var y = Math.max(0, Math.min(room, handle.y + mouse.y - grab))
                    view.contentY = view.originY + (view.contentHeight - view.height) * y / room
                }
            }
        }
    }

    Text {
        anchors.centerIn: view
        visible: table.rows.length === 0
        text: table.emptyText
        color: Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: 16
        textFormat: Text.PlainText
    }
}
