import QtQuick

// Szczegóły gry: tytuł, system, rok, przycisk GRAJ (akcje instalacji i uruchamiania dochodzą w 4f-2). B wraca.
FocusScope {
    id: page

    property var game: null
    signal closed()

    readonly property real u: AppState.tv ? height / 1080 : 1
    readonly property real bodySize: AppState.tv ? 28 * u : 18

    Component.onCompleted: play.forceActiveFocus()

    Keys.onPressed: (event) => {
        if (Input.action(event) === "back") {
            page.closed()
            event.accepted = true
        }
    }

    Item {
        anchors.fill: parent
        anchors.margins: AppState.tv ? parent.height * 0.05 : 40

        CoverTile {
            id: cover
            width: height * 0.75
            height: parent.height * (AppState.tv ? 0.72 : 0.7)
            title: page.game ? page.game.title : ""
            system: page.game ? page.game.system : ""
            textSize: AppState.tv ? 34 * page.u : 22
        }

        Column {
            anchors.left: cover.right
            anchors.leftMargin: AppState.tv ? 60 * page.u : 40
            anchors.right: parent.right
            spacing: 18 * page.u
            Text {
                objectName: "detailsTitle"
                width: parent.width
                text: page.game ? page.game.title.toUpperCase() : ""
                color: Theme.text
                font.family: Theme.displayFont
                font.pixelSize: AppState.tv ? 56 * page.u : 36
                wrapMode: Text.WordWrap
                textFormat: Text.PlainText
            }
            Text {
                text: page.game ? page.game.system + (page.game.year ? "  ·  " + page.game.year : "") : ""
                color: Theme.accentPixel
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
            Rectangle {
                id: play
                objectName: "playButton"
                width: label.implicitWidth + 64 * page.u
                height: label.implicitHeight + 28 * page.u
                radius: 10 * page.u
                color: Theme.primary
                border.color: activeFocus ? Theme.text : Theme.primary
                border.width: activeFocus ? 4 : 0
                scale: activeFocus ? 1.04 : 1
                Behavior on scale { NumberAnimation { duration: 120 } }
                Text {
                    id: label
                    anchors.centerIn: parent
                    text: "GRAJ"
                    color: Theme.primaryInk
                    font.family: Theme.displayFont
                    font.pixelSize: AppState.tv ? 36 * page.u : 24
                }
            }
        }

        HintsBar {
            visible: AppState.tv
            anchors.bottom: parent.bottom
            textSize: page.bodySize
            hints: [{button: "A", label: "Graj"}, {button: "B", label: "Wróć"}]
        }

        Text {
            visible: !AppState.tv
            anchors.bottom: parent.bottom
            text: "Esc — wróć do biblioteki"
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: 15
        }
    }
}
