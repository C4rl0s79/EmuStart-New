import QtQuick

// Panel Decka: gry otwartej zakładki. Kafle wypełniają szerokość, odstęp jest stały, podpis zawija się cały.
Window {
    id: panel

    required property var host
    readonly property int gap: 8
    readonly property int inset: 14
    readonly property int naturalHeight: header.height + list.contentHeight + grip.height + gap
    readonly property real tileWidth: (list.width - gap * (host.columns - 1)) / host.columns
    property real sharpWidth: tileWidth  // rozmiar obrazów: dopiero po zakończeniu zmiany kolumn
    property var pointedGame: null       // gra pod kursorem
    readonly property string pointed: pointedGame ? pointedGame.title : ""
    property real shown: 0
    readonly property real target: host.open ? 1 : 0

    transientParent: null
    flags: host.windowFlags
    color: "transparent"
    title: "EmuStart Deck"
    visible: false

    onTargetChanged: {
        sliding.duration = host.open ? 210 : 160
        sliding.easing.type = host.open ? Easing.OutCubic : Easing.InCubic
        sliding.to = target
        sliding.restart()
    }
    NumberAnimation {
        id: sliding
        target: panel
        property: "shown"
        onFinished: if (!panel.host.open) panel.visible = false
    }
    onTileWidthChanged: sharpen.restart()
    Timer { id: sharpen; interval: 220; onTriggered: panel.sharpWidth = panel.tileWidth }

    // Zmiana kolumn nie gubi miejsca: pierwsza widoczna gra zostaje u góry.
    function zoom(by) {
        var first = Math.max(0, list.indexAt(1, list.contentY + 1)) * host.columns
        host.zoom(by)
        wheel.stop()
        list.forceLayout()
        list.positionViewAtIndex(Math.floor(first / host.columns), ListView.Beginning)
    }

    Rectangle {
        width: parent.width
        height: parent.height
        y: (panel.shown - 1) * height
        opacity: panel.shown
        radius: 14
        color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, panel.host.cover)
        border.color: Qt.rgba(1, 1, 1, 0.13)
        clip: true

        Image {
            objectName: "deckPicture"
            anchors.fill: parent
            anchors.margins: 5  // zaokrąglone rogi panelu
            source: panel.host.pictures && panel.host.tab ? panel.host.tab.picture : ""
            sourceSize.width: Math.ceil(width)
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
            opacity: 0.3
        }
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.RightButton
            onPressed: Qt.callLater(panel.host.menu)
        }

        Item {
            id: header
            x: panel.inset
            width: parent.width - 2 * panel.inset
            height: 38
            Text {
                objectName: "deckTitle"
                anchors.left: parent.left
                anchors.right: hint.left
                anchors.rightMargin: 16
                height: parent.height
                text: panel.pointed !== "" ? panel.pointed
                      : panel.host.tab ? panel.host.tab.label + "  ·  gier: " + AppState.deck.count : ""
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: 16
                font.bold: true
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
                textFormat: Text.PlainText
            }
            Text {
                id: hint
                anchors.right: parent.right
                height: parent.height
                text: "Dwuklik uruchamia  ·  Ctrl + kółko zmienia wielkość  ·  prawy przycisk: menu"
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: 13
                verticalAlignment: Text.AlignVCenter
            }
        }

        ListView {
            id: list
            objectName: "deckGames"
            x: panel.inset
            y: header.height
            width: parent.width - 2 * panel.inset
            // Od największej wysokości panelu, nie od bieżącej: ta zależy od długości listy.
            height: panel.host.panelMax - header.height - grip.height - panel.gap
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: false
            cacheBuffer: 400
            property int revision: 0
            Connections {
                target: AppState.deck
                function onModelReset() { ++list.revision; panel.pointedGame = null }
                function onDataChanged() { ++list.revision }
            }
            Connections {
                target: panel.host
                function onKeyChanged() { wheel.stop(); list.positionViewAtBeginning() }
            }
            SmoothWheel {
                id: wheel
                target: list
                acceptedModifiers: Qt.NoModifier
                stepPx: Math.max(48, panel.host.scroll * list.height)
            }
            WheelHandler {
                acceptedModifiers: Qt.ControlModifier
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: (event) => { if (event.angleDelta.y !== 0) panel.zoom(event.angleDelta.y > 0 ? -1 : 1) }
            }
            model: Math.ceil(AppState.deck.count / panel.host.columns)
            delegate: Item {
                id: line
                required property int index
                readonly property int first: index * panel.host.columns
                width: ListView.view.width
                height: tiles.height + panel.gap
                readonly property bool seen: y + height > list.contentY && y < list.contentY + list.height
                Row {
                    id: tiles
                    spacing: panel.gap
                    Repeater {
                        model: Math.max(0, Math.min(panel.host.columns, AppState.deck.count - line.first))
                        delegate: Column {
                            id: cell
                            required property int index
                            readonly property var game: { list.revision; return AppState.deck.get(line.first + index) }
                            objectName: "deckGame_" + (game.gameId || "")
                            width: panel.tileWidth
                            spacing: 4
                            Accessible.role: Accessible.ListItem
                            Accessible.name: game.title || ""
                            Rectangle {
                                id: tile
                                width: parent.width
                                height: Math.round(width * (panel.host.square ? 1 : 1.5))
                                color: cover.status === Image.Ready ? "transparent" : Theme.surface
                                Image {
                                    id: cover
                                    anchors.fill: parent
                                    visible: motion.opacity < 1
                                    source: cell.game.cover || ""
                                    sourceSize.width: Math.ceil(panel.sharpWidth)
                                    retainWhileLoading: true
                                    asynchronous: true
                                    fillMode: panel.host.fit === "cover" ? Image.PreserveAspectCrop
                                              : panel.host.fit === "contain" ? Image.PreserveAspectFit : Image.Stretch
                                }
                                MotionImage {
                                    id: motion
                                    objectName: "deckMotion"
                                    anchors.fill: parent
                                    gameId: panel.host.fit === "cover" ? "" : cell.game.gameId || ""
                                    title: cell.game.title || ""
                                    live: AppState.motion.deck
                                    still: !line.seen || wheel.animating
                                    visible: ready
                                }
                                Text {
                                    visible: cover.status !== Image.Ready && !motion.ready
                                    anchors.fill: parent
                                    anchors.margins: parent.width * 0.08
                                    text: cell.game.title || ""
                                    color: Theme.text
                                    font: caption.font
                                    wrapMode: Text.Wrap
                                    elide: Text.ElideRight
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    textFormat: Text.PlainText
                                }
                                Rectangle {
                                    anchors.fill: parent
                                    visible: mouse.containsMouse
                                    color: "transparent"
                                    border.color: Theme.focusRing
                                    border.width: 2
                                }
                                MouseArea {
                                    id: mouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    onContainsMouseChanged: panel.pointedGame = containsMouse ? cell.game : null
                                    onDoubleClicked: panel.host.play(cell.game, tile)
                                }
                            }
                            Text {
                                id: caption
                                visible: panel.host.labels
                                width: parent.width
                                text: cell.game.title || ""
                                color: Theme.text
                                font.family: Theme.bodyFont
                                font.pixelSize: Math.max(9, Math.min(15, 0.11 * panel.tileWidth))
                                wrapMode: Text.Wrap
                                horizontalAlignment: Text.AlignHCenter
                                textFormat: Text.PlainText
                            }
                        }
                    }
                }
            }
        }

        MouseArea {  // dolna krawędź: wysokość panelu
            id: grip
            objectName: "deckGrip"
            anchors.bottom: parent.bottom
            width: parent.width
            height: 12
            cursorShape: Qt.SizeVerCursor
            hoverEnabled: true
            preventStealing: true
            property real start: 0
            onPressed: (event) => { start = panel.height - mapToGlobal(0, event.y).y; panel.host.hold = true }
            onPositionChanged: (event) => {
                if (!pressed) return
                var height = start + mapToGlobal(0, event.y).y
                panel.host.change("screens", panel.host.screenKey, "height",
                                  Math.max(0.15, Math.min(1, height / panel.host.area.height)))
            }
            onReleased: panel.host.hold = false
            onCanceled: panel.host.hold = false
            Rectangle {
                anchors.centerIn: parent
                width: 60
                height: 4
                radius: 2
                color: grip.containsMouse || grip.pressed ? Theme.accentPixel : Theme.surfaceRaised
            }
        }
    }
}
