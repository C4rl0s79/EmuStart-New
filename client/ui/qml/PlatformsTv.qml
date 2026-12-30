import QtQuick

// Wybór platformy w TV (7-0): poziom nad biblioteką, karuzela jak przy grach. Same logo w swoich
// kolorach na ciemnym tle (decyzja użytkownika 2026-12-23), bez logo sama nazwa.
FocusScope {
    id: page

    signal chosen(string key)
    signal exitRequested()

    readonly property real u: Theme.tvScale(width, height)
    readonly property real bodySize: Theme.tvText * u
    readonly property alias systems: systems

    property int revision: 0
    readonly property string currentKey: { page.revision; return AppState.navigation.keyAt(systems.currentIndex) }
    readonly property bool hasOptions: currentKey.startsWith("sys:") || currentKey.startsWith("src:") || currentKey.startsWith("fav:")
    property bool optionsOpen: false
    function openOptions() { if (hasOptions) optionsOpen = true }

    // Bez animacji: powrót nie przejeżdża przez całą listę.
    function restore() {
        var d = systems.highlightMoveDuration
        systems.highlightMoveDuration = 0
        systems.currentIndex = AppState.navigation.position
        systems.highlightMoveDuration = d
    }

    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "left": case "up": systems.decrementCurrentIndex(); AppState.navigation.highlight(systems.currentIndex); break
        case "right": case "down": systems.incrementCurrentIndex(); AppState.navigation.highlight(systems.currentIndex); break
        case "accept":
            if (systems.currentIndex >= 0)
                page.chosen(AppState.navigation.keyAt(systems.currentIndex))
            break
        case "options": page.openOptions(); break
        case "back": if (!AppState.navigation.back()) page.exitRequested(); break
        default: return
        }
        event.accepted = true
    }
    Component.onCompleted: {
        page.restore()
        systems.forceActiveFocus()
    }
    // Lista wczytana od nowa: zaznaczenie zostaje na tej samej platformie.
    Connections {
        target: AppState.navigation
        function onMoved() { ++page.revision; page.restore() }
    }

    Backdrop { anchors.fill: parent }

    Text {
        id: heading
        anchors.top: parent.top
        anchors.topMargin: page.height * 0.05
        anchors.left: parent.left
        anchors.leftMargin: page.width * 0.05
        text: AppState.navigation.heading.toUpperCase()
        color: Theme.text
        font.family: Theme.displayFont
        font.pixelSize: 26 * page.u
        textFormat: Text.PlainText
    }

    PathView {
        id: systems
        anchors.top: heading.bottom
        anchors.topMargin: 40 * page.u
        anchors.bottom: info.top
        anchors.horizontalCenter: parent.horizontalCenter
        width: parent.width
        model: AppState.navigation
        pathItemCount: 5
        preferredHighlightBegin: 0.5
        preferredHighlightEnd: 0.5
        highlightRangeMode: PathView.StrictlyEnforceRange
        highlightMoveDuration: 180
        onMovementEnded: AppState.navigation.highlight(currentIndex)  // przesunięte palcem
        interactive: AppState.pointer
        dragMargin: height  // przesuwanie działa też w przerwach między logami
        path: FlowPath { w: systems.width; h: systems.height; gap: 0.3; before: 0.3; side: 0.45; far: 0.3 }

        delegate: FlowSlot {
            id: cell
            required property int index
            TapHandler { enabled: AppState.pointer; onTapped: page.chosen(AppState.navigation.keyAt(cell.index)) }
            required property string label
            required property string logo
            height: systems.height
            coverHeight: systems.height * 0.62
            width: systems.width * 0.36
            moving: systems.moving
            gap: 6 * page.u
            Accessible.role: Accessible.ListItem
            Accessible.name: label

            Image {
                id: art
                objectName: "platformLogo"
                anchors.fill: parent
                source: cell.logo
                sourceSize: Qt.size(Math.ceil(width), Math.ceil(height))
                fillMode: Image.PreserveAspectFit
                verticalAlignment: Image.AlignBottom  // wszystkie stoją na jednej „podłodze”
                asynchronous: true
            }
            Text {
                visible: art.status !== Image.Ready
                anchors.fill: parent
                text: cell.label
                color: Theme.text
                font.family: Theme.displayFont
                font.pixelSize: 80 * page.u
                fontSizeMode: Text.Fit
                minimumPixelSize: Theme.tvText * page.u
                wrapMode: Text.WordWrap
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignBottom
                textFormat: Text.PlainText
            }
        }
    }

    // Nazwa także przy logo: gry i dema WHDLoad mają to samo logo Amigi.
    Column {
        id: info
        anchors.bottom: hints.top
        anchors.bottomMargin: 36 * page.u
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: 10 * page.u
        Text {
            objectName: "platformName"
            anchors.horizontalCenter: parent.horizontalCenter
            width: page.width * 0.9
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            text: { page.revision; return AppState.navigation.labelAt(systems.currentIndex).toUpperCase() }
            color: Theme.text
            font.family: Theme.displayFont
            font.pixelSize: 26 * page.u
            textFormat: Text.PlainText
        }
        Text {
            objectName: "platformInfo"
            anchors.horizontalCenter: parent.horizontalCenter
            text: { AppState.navigation.count; page.revision;
                var key = AppState.navigation.keyAt(systems.currentIndex)
                return (key === "grp:series" ? "serie: " : key === "grp:collections" ? "kolekcje: " : "gry: ")
                       + AppState.navigation.gamesAt(systems.currentIndex)
            }
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.bodySize
            textFormat: Text.PlainText
        }
    }

    HintsBar {
        id: hints
        anchors.bottom: parent.bottom
        anchors.bottomMargin: page.height * 0.05
        anchors.horizontalCenter: parent.horizontalCenter
        textSize: page.bodySize
        hints: [{button: "A", label: "Otwórz"}].concat(page.hasOptions ? [{button: "X", label: "Opcje"}] : [], [Input.queueHint, {button: "START", label: "Ustawienia"}, {button: "B", label: AppState.navigation.depth === 0 ? "Wyjdź" : "Poziom wyżej"}])
    }

    Loader {
        anchors.fill: parent
        active: page.optionsOpen
        sourceComponent: PlatformMenu {
            size: page.bodySize
            onClosed: page.optionsOpen = false
            Component.onCompleted: label = AppState.navigation.labelAt(systems.currentIndex)
            platform: page.currentKey
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) systems.forceActiveFocus()
    }
}
