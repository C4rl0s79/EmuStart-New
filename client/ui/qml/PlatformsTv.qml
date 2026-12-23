import QtQuick

// Wybór platformy w TV (7-0): poziom nad biblioteką. Logo z lokalnej kopii, bez logo sama nazwa.
FocusScope {
    id: page

    signal chosen(string key)
    signal exitRequested()

    readonly property real u: height / 1080
    readonly property real bodySize: 28 * u
    readonly property alias grid: grid

    function restore() {
        grid.currentIndex = Math.max(0, AppState.sources.rowOf(AppState.library.filter))
        grid.positionViewAtIndex(grid.currentIndex, GridView.Center)
    }

    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "left": grid.moveCurrentIndexLeft(); break
        case "right": grid.moveCurrentIndexRight(); break
        case "up": grid.moveCurrentIndexUp(); break
        case "down": grid.moveCurrentIndexDown(); break
        case "accept":
            if (grid.currentIndex >= 0)
                page.chosen(AppState.sources.keyAt(grid.currentIndex))
            break
        case "back": page.exitRequested(); break
        default: return
        }
        event.accepted = true
    }
    Component.onCompleted: {
        page.restore()
        grid.forceActiveFocus()
    }
    // Lista wczytana od nowa: zaznaczenie wraca na wybraną platformę.
    Connections {
        target: AppState.sources
        function onCountChanged() { page.restore() }
    }

    Text {
        id: heading
        anchors.top: parent.top
        anchors.topMargin: page.height * 0.05
        anchors.left: grid.left
        text: "PLATFORMY"
        color: Theme.text
        font.family: Theme.displayFont
        font.pixelSize: 46 * page.u
        textFormat: Text.PlainText
    }

    GridView {
        id: grid
        readonly property int columns: 4
        anchors.top: heading.bottom
        anchors.topMargin: 24 * page.u
        anchors.bottom: hints.top
        anchors.bottomMargin: 24 * page.u
        anchors.horizontalCenter: parent.horizontalCenter
        width: parent.width * 0.9
        cellWidth: Math.floor(width / columns)
        cellHeight: 250 * page.u
        clip: true
        model: AppState.sources
        highlightMoveDuration: 120
        keyNavigationEnabled: false
        interactive: !AppState.tv

        delegate: Item {
            id: cell
            required property string label
            required property int games
            required property string logo
            readonly property bool current: GridView.isCurrentItem
            width: grid.cellWidth
            height: grid.cellHeight
            Accessible.role: Accessible.ListItem
            Accessible.name: label

            Rectangle {
                anchors.fill: parent
                anchors.margins: 12 * page.u
                radius: 12 * page.u
                color: cell.current ? Theme.surfaceRaised : Theme.surface
                border.width: cell.current ? 6 * page.u : 0
                border.color: Theme.focusRing

                Image {
                    id: art
                    objectName: "platformLogo"
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    anchors.topMargin: 28 * page.u
                    width: parent.width * 0.74
                    height: 104 * page.u
                    source: cell.logo
                    sourceSize: Qt.size(Math.ceil(width), Math.ceil(height))
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                }
                Text {
                    visible: art.status !== Image.Ready
                    anchors.fill: art
                    text: cell.label
                    color: Theme.text
                    font.family: Theme.displayFont
                    font.pixelSize: 40 * page.u
                    fontSizeMode: Text.Fit
                    minimumPixelSize: 24 * page.u
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    textFormat: Text.PlainText
                }
                // Nazwa także przy logo: gry i dema WHDLoad mają to samo logo Amigi.
                Text {
                    objectName: "platformInfo"
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: 18 * page.u
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: parent.width - 24 * page.u
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideMiddle
                    text: (art.status === Image.Ready ? cell.label + "  ·  " : "") + "gry: " + cell.games
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: page.bodySize
                    textFormat: Text.PlainText
                }
            }
        }
    }

    HintsBar {
        id: hints
        anchors.bottom: parent.bottom
        anchors.bottomMargin: page.height * 0.05
        anchors.horizontalCenter: parent.horizontalCenter
        textSize: page.bodySize
        hints: [{button: "A", label: "Pokaż gry"}, {button: "START", label: "Ustawienia"}, {button: "B", label: "Wyjdź"}]
    }
}
