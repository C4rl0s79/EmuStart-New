import QtQuick

// Biblioteka w TV (decyzja 2026-12-02): Cover Flow, systemy przełączane LB/RB, sterowanie tylko padem. Rozmiary
// z wysokości ekranu (u = 1 przy 1080p, bez górnego limitu na 4K), marginesy 5% na overscan. Animacje tylko
// transformacji i przezroczystości.
FocusScope {
    id: page

    property var restoreGameId: null
    signal opened(var game)

    readonly property real u: height / 1080
    readonly property real bodySize: 28 * u
    readonly property alias flow: flow
    property int systemIndex: 0

    function open() {
        if (flow.currentIndex >= 0 && AppState.library.count > 0)
            page.opened(AppState.library.get(flow.currentIndex))
    }
    function selectSystem(i) {
        if (i < 0 || i >= AppState.sources.count)
            return
        systemIndex = i
        AppState.library.filter = AppState.sources.keyAt(i)
        flow.currentIndex = 0
    }

    // Klawisze na poziomie strony: fokus bywa na delegacie karuzeli, a zdarzenie i tak dochodzi tutaj.
    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        // Karuzela zawija się (widać koniec listy po lewej stronie początku), więc nawigacja też.
        case "left": flow.decrementCurrentIndex(); break
        case "right": flow.incrementCurrentIndex(); break
        case "accept": page.open(); break
        case "prev": page.selectSystem(page.systemIndex - 1); break
        case "next": page.selectSystem(page.systemIndex + 1); break
        default: return
        }
        event.accepted = true
    }

    Component.onCompleted: {
        for (var i = 0; i < AppState.sources.count; ++i) {
            if (AppState.sources.keyAt(i) === AppState.library.filter)
                systemIndex = i
        }
        if (restoreGameId !== null) {
            var row = AppState.library.rowOf(restoreGameId)
            if (row >= 0)
                flow.currentIndex = row
        }
        flow.forceActiveFocus()
    }

    Item {
        id: safe
        anchors.fill: parent
        anchors.leftMargin: parent.width * 0.05
        anchors.rightMargin: parent.width * 0.05
        anchors.topMargin: parent.height * 0.05
        anchors.bottomMargin: parent.height * 0.05

        Row {
            id: systems
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 36 * page.u
            Repeater {
                model: AppState.sources
                Text {
                    required property int index
                    required property string label
                    text: label.toUpperCase()
                    color: index === page.systemIndex ? Theme.primary : Theme.textMuted
                    font.family: Theme.displayFont
                    font.pixelSize: 30 * page.u
                    textFormat: Text.PlainText
                }
            }
        }

        PathView {
            id: flow
            anchors.top: systems.bottom
            anchors.topMargin: 40 * page.u
            width: parent.width
            height: parent.height * 0.52
            model: AppState.library
            pathItemCount: 7
            preferredHighlightBegin: 0.5
            preferredHighlightEnd: 0.5
            highlightRangeMode: PathView.StrictlyEnforceRange
            highlightMoveDuration: 180
            interactive: !AppState.tv

            path: Path {
                startX: 0; startY: flow.height / 2
                PathAttribute { name: "itemScale"; value: 0.6 }
                PathAttribute { name: "itemAngle"; value: 55 }
                PathAttribute { name: "itemZ"; value: 0 }
                PathLine { x: flow.width * 0.42; y: flow.height / 2 }
                PathAttribute { name: "itemScale"; value: 0.85 }
                PathAttribute { name: "itemAngle"; value: 40 }
                PathAttribute { name: "itemZ"; value: 50 }
                PathLine { x: flow.width * 0.5; y: flow.height / 2 }
                PathAttribute { name: "itemScale"; value: 1.0 }
                PathAttribute { name: "itemAngle"; value: 0 }
                PathAttribute { name: "itemZ"; value: 100 }
                PathLine { x: flow.width * 0.58; y: flow.height / 2 }
                PathAttribute { name: "itemScale"; value: 0.85 }
                PathAttribute { name: "itemAngle"; value: -40 }
                PathAttribute { name: "itemZ"; value: 50 }
                PathLine { x: flow.width; y: flow.height / 2 }
                PathAttribute { name: "itemScale"; value: 0.6 }
                PathAttribute { name: "itemAngle"; value: -55 }
                PathAttribute { name: "itemZ"; value: 0 }
            }

            delegate: Item {
                id: slot
                required property string title
                required property string system
                required property string cover
                readonly property real itemAngle: PathView.itemAngle ?? 0  // delegat usuwany: bez atrybutów ścieżki
                width: flow.height * 0.75
                height: flow.height
                z: PathView.itemZ ?? 0
                scale: PathView.itemScale ?? 0
                opacity: PathView.isCurrentItem ? 1.0 : 0.7
                transform: Rotation {
                    origin.x: slot.width / 2
                    origin.y: slot.height / 2
                    axis { x: 0; y: 1; z: 0 }
                    angle: slot.itemAngle
                }
                CoverTile {
                    anchors.fill: parent
                    title: slot.title
                    system: slot.system
                    cover: slot.cover
                    textSize: 30 * page.u
                    focused: slot.PathView.isCurrentItem && flow.activeFocus
                }
            }
        }

        Column {
            anchors.top: flow.bottom
            anchors.topMargin: 32 * page.u
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 10 * page.u
            readonly property var game: {
                var g = AppState.library.count > 0 ? AppState.library.get(flow.currentIndex) : null
                return g && g.title !== undefined ? g : null  // wiersz chwilowo pusty przy zmianie filtra
            }
            Text {
                id: focusedTitle
                objectName: "focusedTitle"
                anchors.horizontalCenter: parent.horizontalCenter
                width: safe.width
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                text: parent.game ? parent.game.title.toUpperCase() : AppState.notice
                color: Theme.text
                font.family: parent.game ? Theme.displayFont : Theme.bodyFont
                font.pixelSize: 46 * page.u
                textFormat: Text.PlainText
            }
            Text {
                id: focusedMeta
                objectName: "focusedMeta"
                anchors.horizontalCenter: parent.horizontalCenter
                visible: parent.game !== null
                text: parent.game ? parent.game.system + (parent.game.year ? "  ·  " + parent.game.year : "") : ""
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
        }

        HintsBar {
            anchors.bottom: parent.bottom
            anchors.horizontalCenter: parent.horizontalCenter
            textSize: page.bodySize
            hints: [{button: "A", label: "Szczegóły"}, {button: "LB", label: "Poprzedni system"},
                    {button: "RB", label: "Następny system"}, {button: "START", label: "Ustawienia"}]
        }
    }
}
