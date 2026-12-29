import QtQuick
import EmuStart

// Tabela sekcji panelu: nagłówek, wiersze z kolumnami i przyciskami akcji. `columns` = [{key, label, width, bar?,
// sortBy?}] (`bar`: pole z ułamkiem 0–1 → pasek postępu pod tekstem; `sortBy`: pole do sortowania zamiast tekstu,
// np. bajty). Wiersz z `onTop` (czeka na decyzję) jest zawsze przed resztą. Klik w nagłówek: rosnąco → malejąco → kolejność z `rows`; `shown` = wiersze w widocznej kolejności.
// `actions(row)` = [{label, primary, run: function}]. Góra/dół wybiera wiersz, lewo/prawo przycisk, Enter wywołuje.
FocusScope {
    id: table

    property var rows: []
    property var columns: []
    property string sortKey: ""  // klucz kolumny; "" = kolejność z `rows`
    property bool sortDesc: false
    readonly property var shown: sortRows(rows, sortKey, sortDesc)

    function sortRows(arr, key, desc) {
        if (!arr) return []
        if (key === "" && !arr.some(function (r) { return r.onTop })) return arr
        var col = columns.find(function (c) { return c.key === key })
        var f = col && col.sortBy ? col.sortBy : key
        var idx = arr.map(function (r, i) { return {r: r, i: i} })
        idx.sort(function (a, b) {
            if (!a.r.onTop !== !b.r.onTop) return a.r.onTop ? -1 : 1
            if (key === "") return a.i - b.i
            var x = a.r[f], y = b.r[f]
            var c = typeof x === "number" && typeof y === "number" ? x - y
                    : String(x === undefined ? "" : x).localeCompare(String(y === undefined ? "" : y))
            return c !== 0 ? (desc ? -c : c) : a.i - b.i  // równe: kolejność z `rows`
        })
        return idx.map(function (e) { return e.r })
    }

    function toggleSort(key) {
        if (sortKey !== key) { sortKey = key; sortDesc = false }
        else if (!sortDesc) sortDesc = true
        else { sortKey = ""; sortDesc = false }
    }
    // Gdy kolumny nie mieszczą się w oknie, wszystkie zwężają się tak samo: żadna nie wychodzi za krawędź.
    readonly property real fit: Math.min(1, (width - 48 - 16 * columns.length)
                                            / Math.max(1, columns.reduce(function (s, c) { return s + c.width }, 0)))
    // Wolne miejsce szerokiego okna dla pierwszej kolumny (tytuł, nazwa zadania), zamiast ucinać ją przy pustej
    // prawej części. 340 px zostaje na przyciski akcji wiersza (do dwóch), żeby nie zasłaniały ostatniej kolumny.
    readonly property real firstExtra: Math.max(0, width - 48 - 340 - columns.reduce(function (s, c) {
        return s + c.width + 16 }, 0))
    property var actions: function (row) { return [] }
    property string emptyText: "Brak pozycji."
    property bool actionsOnCurrentRow: false  // długa lista z kilkoma przyciskami: kolumny reszty wierszy widoczne
    property int currentRow: 0
    property int currentAction: 0
    readonly property alias list: view

    function activate() {
        if (shown.length === 0) return
        var acts = actions(shown[currentRow])
        if (currentAction < acts.length) acts[currentAction].run()
    }

    // Tożsamość wiersza: zaznaczenie trzyma się pozycji, nie numeru wiersza (nowe zadanie na górze listy nie
    // przesuwa zaznaczenia na inne — PAUZA/ANULUJ trafiają w wybrane).
    function keyOf(row) {
        if (row === undefined) return undefined
        if (row.id !== undefined) return "id:" + row.id + "/" + (row.kind || "")  // emulator i rdzeń mGBA: ten sam id
        if (row.extraId !== undefined) return "x:" + row.productId + "/" + row.extraId
        if (row.productId !== undefined) return "p:" + row.productId
        return row.key === undefined ? undefined : "k:" + row.key
    }
    property var currentKey: undefined
    property bool restoring: false

    ListModel {
        id: rowModel
    }

    function syncModel(arr) {
        if (!visible) return
        var n = arr ? arr.length : 0
        if (rowModel.count > n) {
            rowModel.remove(n, rowModel.count - n)
        }
        for (var i = 0; i < n; ++i) {
            var r = arr[i]
            var k = keyOf(r)
            var rk = k === undefined ? ("idx:" + i) : String(k)
            var sg = rk + "|" + (r.state || "") + "|" + (r.stateText || "") + "|" + (r.planState || "")
                     + "|" + (r.progressText || "") + "|" + (r.build || "") + "|" + (r.note || "")
                     + "|" + (r.title || "") + "|" + (r.game || "") + "|" + (r.name || "")
                     + "|" + (r.value === undefined ? "" : r.value)
                     + "|" + (r.fraction === undefined ? "" : r.fraction)
            if (i < rowModel.count) {
                var cur = rowModel.get(i)
                if (cur.rowKey !== rk || cur.sig !== sg) {
                    rowModel.set(i, {rowKey: rk, sig: sg})
                }
            } else {
                rowModel.append({rowKey: rk, sig: sg})
            }
        }
    }

    function resetScroll() {
        wheel.stop()
        view.contentY = view.originY
        currentRow = 0
        currentAction = 0
    }

    onVisibleChanged: if (visible) syncModel(shown)

    // Odświeżenie (widoczna sekcja co 2 s, 5c-25) aktualizuje ListModel w miejscu bez niszczenia delegatów
    // i nie przerywa aktywnego przewijania; miejsce przewinięcia zostaje zachowane.
    onShownChanged: {
        var y = view.contentY
        var found = -1
        for (var i = 0; currentKey !== undefined && i < shown.length; ++i) {
            if (keyOf(shown[i]) === currentKey) { found = i; break }
        }
        restoring = true
        if (visible) syncModel(shown)
        currentRow = found >= 0 ? found : Math.min(currentRow, Math.max(0, shown.length - 1))
        restoring = false
        currentKey = keyOf(shown[currentRow])
        var minY = view.originY
        var maxY = minY + Math.max(0, view.contentHeight - view.height)
        if (!wheel.animating && !view.dragging && !view.flicking) {
            view.contentY = Math.max(minY, Math.min(y, maxY))
        } else if (view.contentY > maxY) {
            view.contentY = maxY
        }
        if (found < 0) currentAction = 0
    }
    onCurrentRowChanged: {
        if (restoring) return
        currentKey = keyOf(shown[currentRow])
        view.positionViewAtIndex(currentRow, ListView.Contain)
    }

    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "up": currentRow = Math.max(0, currentRow - 1); currentAction = 0; break
        case "down": currentRow = Math.min(shown.length - 1, currentRow + 1); currentAction = 0; break
        case "left": currentAction = Math.max(0, currentAction - 1); break
        case "right":
            if (shown.length > 0) currentAction = Math.min(actions(shown[currentRow]).length - 1, currentAction + 1)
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
            Item {
                id: head
                objectName: "sort_" + modelData.key
                readonly property bool sorted: table.sortKey === modelData.key
                width: modelData.width * table.fit + (index === 0 ? table.firstExtra : 0)
                height: label.height
                Text {
                    id: label
                    width: Math.min(implicitWidth, head.width - (head.sorted ? arrow.width + 6 : 0))
                    text: modelData.label.toUpperCase()
                    color: head.sorted ? Theme.text : Theme.accentPixel
                    font.family: Theme.pixelFont
                    font.pixelSize: 11
                    elide: Text.ElideRight
                    textFormat: Text.PlainText
                }
                Text {  // strzałka czcionką treści: czcionka pikselowa nie ma ↑↓
                    id: arrow
                    visible: head.sorted
                    anchors.left: label.right; anchors.leftMargin: 6
                    anchors.verticalCenter: label.verticalCenter
                    text: table.sortDesc ? "↓" : "↑"
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: 14
                    textFormat: Text.PlainText
                }
                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -6
                    cursorShape: Qt.PointingHandCursor
                    onClicked: table.toggleSort(modelData.key)
                }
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
        boundsBehavior: Flickable.StopAtBounds
        cacheBuffer: 480
        model: rowModel
        Component.onCompleted: table.syncModel(table.shown)
        SmoothWheel {
            id: wheel
            target: view
        }
        delegate: Rectangle {
            id: rowItem
            required property string rowKey
            required property string sig
            required property int index
            readonly property var rowData: (index >= 0 && index < table.shown.length) ? table.shown[index] : ({})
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
                        width: modelData.width * table.fit + (index === 0 ? table.firstExtra : 0)
                        elide: Text.ElideRight
                        readonly property var cellVal: rowItem.sig.length >= 0 ? rowItem.rowData[modelData.key] : undefined
                        text: cellVal === undefined ? "" : String(cellVal)
                        color: Theme.text
                        font.family: Theme.bodyFont
                        font.pixelSize: 15
                        textFormat: Text.PlainText
                        // Kolumna z `bar`: pasek postępu pod tekstem (ułamek 0–1 z pola `bar`; < 0 = brak).
                        readonly property real fraction: modelData.bar === undefined || rowItem.sig.length < 0
                            || rowItem.rowData[modelData.bar] === undefined ? -1 : rowItem.rowData[modelData.bar]
                        Rectangle {
                            objectName: "cellBar"
                            visible: parent.fraction >= 0
                            anchors.top: parent.bottom; anchors.topMargin: 3
                            width: parent.width; height: 5; radius: 2
                            color: Theme.background; border.color: Theme.surfaceRaised
                            Rectangle {
                                height: parent.height; radius: 2
                                width: parent.width * Math.min(1, Math.max(0, parent.parent.fraction))
                                color: Theme.progress
                            }
                        }
                    }
                }
            }
            // Wyjątek od `ButtonRow`: akcje wiersza w jednej linii wiersza tabeli (stała wysokość), przy prawej krawędzi
            // tabeli — nie wychodzą za okno; 1–3 krótkie akcje.
            Row {
                anchors.verticalCenter: parent.verticalCenter
                anchors.right: parent.right
                anchors.rightMargin: 12
                spacing: 8
                visible: !table.actionsOnCurrentRow || rowItem.current
                Repeater {
                    model: rowItem.sig.length >= 0 && rowItem.index >= 0 && rowItem.index < table.shown.length
                           ? table.actions(rowItem.rowData) : []
                    ActionButton {
                        required property var modelData
                        required property int index
                        objectName: "action_" + modelData.label
                        readonly property bool selected: rowItem.current && table.currentAction === index
                        marked: selected && table.activeFocus
                        activeFocusOnTab: false
                        primary: modelData.primary === true
                        danger: modelData.danger === true
                        text: modelData.label
                        size: 13
                        onActivated: modelData.run()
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
                wheel.stop()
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
                onPressed: (mouse) => { wheel.stop(); grab = mouse.y }
                onPositionChanged: (mouse) => {
                    var room = scrollTrack.height - handle.height
                    if (room <= 0) return
                    wheel.stop()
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
