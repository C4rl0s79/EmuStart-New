import QtQuick

// Pasek Decka: zakładki z logo platformy albo nazwą. Przy starcie gry pokazuje, co się dzieje.
Window {
    id: strip

    required property var host
    readonly property bool busy: host.starting !== null && !(AppState.jobActive && AppState.jobTitle === "Gra uruchomiona")
    readonly property bool telling: busy || host.note !== "" || host.tabs.length === 0

    transientParent: null
    flags: host.windowFlags
    color: "transparent"
    title: "EmuStart Deck"
    visible: false

    Rectangle {
        anchors.fill: parent
        radius: Math.min(14, height / 3)
        color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, strip.host.cover)
        border.color: Qt.rgba(1, 1, 1, 0.13)

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.RightButton
            onPressed: Qt.callLater(strip.host.menu)
        }

        HoverHandler {
            onHoveredChanged: {
                if (!hovered) strip.host.dismissed = false
                else if (!strip.host.dismissed && !strip.telling) strip.host.show()
            }
        }
        WheelHandler {
            property real last: 0
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: (event) => {
                var now = Date.now()
                if (event.angleDelta.y === 0 || now - last < 120) return
                last = now
                strip.host.step(event.angleDelta.y < 0 ? 1 : -1)
            }
        }

        ListView {
            id: list
            objectName: "deckTabs"
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            visible: !strip.telling
            orientation: ListView.Horizontal
            interactive: false
            clip: true
            model: strip.host.tabs
            currentIndex: strip.host.current
            highlightFollowsCurrentItem: true
            highlightMoveDuration: 120
            readonly property real tabWidth: Math.max(64, width / Math.max(1, count))

            delegate: Item {
                id: tab
                required property var modelData
                required property int index
                readonly property bool chosen: index === strip.host.current
                objectName: "deckTab_" + modelData.key
                width: list.tabWidth
                height: list.height
                Accessible.role: Accessible.PageTab
                Accessible.name: modelData.label

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 3
                    radius: 8
                    color: Qt.rgba(1, 1, 1, tab.chosen ? 0.12 : mouse.containsMouse ? 0.06 : 0)
                }
                Image {
                    id: logo
                    anchors.centerIn: parent
                    width: parent.width - 16
                    height: parent.height * 0.62
                    source: tab.modelData.logo
                    sourceSize.height: Math.ceil(height * 2)
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    visible: strip.host.logos && status === Image.Ready && paintedHeight >= 11  // niższe jest nieczytelne
                }
                Text {
                    visible: !logo.visible
                    anchors.fill: parent
                    anchors.margins: 6
                    text: tab.modelData.label
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: 15
                    font.bold: true
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    textFormat: Text.PlainText
                }
                MouseArea {
                    id: mouse
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onPressed: (event) => {
                        if (event.button === Qt.LeftButton) { strip.host.press(tab.modelData.key); return }
                        strip.host.select(tab.modelData.key)  // menu dotyczy zakładki pod kursorem
                        Qt.callLater(strip.host.menu)
                    }
                }
            }
        }

        Row {
            objectName: "deckStatus"
            anchors.fill: parent
            anchors.leftMargin: 18
            anchors.rightMargin: 18
            spacing: 18
            visible: strip.telling
            Text {
                id: status
                objectName: "deckStatusText"
                width: bar.visible ? Math.min(implicitWidth, parent.width / 2) : parent.width
                height: parent.height
                text: strip.busy ? "Uruchamiam: " + (strip.host.starting ? strip.host.starting.title : "")
                      : strip.host.note !== "" ? strip.host.note
                      : strip.host.allTabs.length > 0 ? "Wszystkie zakładki są ukryte. Prawy przycisk → Grupy…"
                      : "Brak zainstalowanych gier. Zainstaluj grę w EmuStart, a pojawi się tutaj."
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: 15
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
                textFormat: Text.PlainText
            }
            JobBar {
                id: bar
                visible: strip.busy && AppState.jobActive && !AppState.jobBackground
                anchors.verticalCenter: parent.verticalCenter
                width: parent.width - status.width - parent.spacing
                size: 13
            }
        }
    }
}
