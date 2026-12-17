import QtQuick

// Ustawienia klienta: profil, interwał i polityka aktualizacji, „Sprawdź teraz”. Góra/dół między pozycjami,
// lewo/prawo albo A zmienia wartość, B wraca (sama klawiatura albo pad).
FocusScope {
    id: page

    signal closed()

    readonly property real u: AppState.tv ? height / 1080 : 1
    readonly property real size: AppState.tv ? 28 * u : 18
    property int current: 0
    readonly property alias rows: rowsRepeater

    // key = klucz w bazie, field = pole AppState.settings, values = [wartość, etykieta]...
    readonly property var options: [
        {key: "profile", field: "profile", label: "Widok",
         values: [["desktop", "Pulpit"], ["tv", "Telewizor (pad)"]]},
        {key: "updates.check_interval", field: "interval", label: "Sprawdzanie aktualizacji",
         values: [["daily", "Codziennie"], ["weekly", "Co tydzień"]]},
        {key: "updates.apply_policy", field: "policy", label: "Nowe wersje gier",
         values: [["ask", "Pytaj przed instalacją"], ["auto", "Instaluj automatycznie"]]},
        // Tymczasowo (5c-21): wybór rozmiaru logo w trybie TV do oceny; po decyzji zostaje jeden.
        {key: "tv.logo_size", field: "logoSize", label: "Logo gry (TV)",
         values: [["small", "Małe"], ["medium", "Średnie"], ["large", "Duże"]]}
    ]
    readonly property int count: options.length + 2  // + „Sprawdź teraz” + „Połącz z innym serwerem”

    function valueIndex(row) {
        var o = options[row]
        for (var i = 0; i < o.values.length; ++i) {
            if (o.values[i][0] === AppState.settings[o.field]) return i
        }
        return 0
    }
    function cycle(row, step) {
        var o = options[row]
        var i = (valueIndex(row) + step + o.values.length) % o.values.length
        AppState.setSetting(o.key, o.values[i][0])
    }

    Component.onCompleted: forceActiveFocus()

    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "up": current = Math.max(0, current - 1); break
        case "down": current = Math.min(count - 1, current + 1); break
        case "left": if (current < options.length) cycle(current, -1); break
        case "right": if (current < options.length) cycle(current, 1); break
        case "accept":
            if (current < options.length) cycle(current, 1)
            else if (current === options.length) AppState.checkUpdatesNow()
            else { AppState.openEnroll(); page.closed() }
            break
        case "back": case "menu": page.closed(); break
        default: return
        }
        event.accepted = true
    }

    Column {
        anchors.fill: parent
        anchors.margins: AppState.tv ? parent.height * 0.05 : 40
        spacing: page.size

        Text {
            text: "USTAWIENIA"
            color: Theme.primary
            font.family: Theme.displayFont
            font.pixelSize: page.size * 1.8
            textFormat: Text.PlainText
        }

        Repeater {
            id: rowsRepeater
            model: page.options.length
            Rectangle {
                required property int index
                objectName: "setting" + index
                readonly property string valueLabel: page.options[index].values[page.valueIndex(index)][1]
                width: Math.min(parent.width, 40 * page.size)
                height: page.size * 3
                radius: 8
                color: page.current === index ? Theme.surfaceRaised : Theme.surface
                border.color: page.current === index ? Theme.focusRing : "transparent"
                border.width: 3
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    x: page.size
                    text: page.options[index].label
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: page.size
                    textFormat: Text.PlainText
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.right: parent.right
                    anchors.rightMargin: page.size
                    text: "‹  " + parent.valueLabel + "  ›"
                    color: Theme.accentPixel
                    font.family: Theme.bodyFont
                    font.pixelSize: page.size
                    textFormat: Text.PlainText
                }
            }
        }

        Rectangle {
            objectName: "checkNow"
            width: checkLabel.implicitWidth + page.size * 2.4
            height: page.size * 3
            radius: 8
            color: Theme.secondary
            border.color: page.current === page.options.length ? Theme.text : "transparent"
            border.width: 3
            Text {
                id: checkLabel
                anchors.centerIn: parent
                text: "SPRAWDŹ AKTUALIZACJE TERAZ"
                color: Theme.primaryInk
                font.family: Theme.displayFont
                font.pixelSize: page.size
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: AppState.checkUpdatesNow()
            }
        }
        Rectangle {
            objectName: "connectServer"
            width: connectServerLabel.implicitWidth + page.size * 2.4
            height: page.size * 3
            radius: 8
            color: Theme.surfaceRaised
            border.color: page.current === page.options.length + 1 ? Theme.primary : "transparent"
            border.width: 3
            Text {
                id: connectServerLabel
                anchors.centerIn: parent
                text: "POŁĄCZ Z INNYM SERWEREM"
                color: Theme.text
                font.family: Theme.displayFont
                font.pixelSize: page.size
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onClicked: { AppState.openEnroll(); page.closed() }
            }
        }
        Text {
            objectName: "updatesSummary"
            text: AppState.updatesSummary
            visible: text.length > 0
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
    }

    HintsBar {
        visible: AppState.tv
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        anchors.margins: parent.height * 0.05
        textSize: page.size
        hints: [{button: "A", label: "Zmień"}, {button: "B", label: "Wróć"}]
    }
}
