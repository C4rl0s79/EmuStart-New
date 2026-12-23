import QtQuick
import QtQuick.Effects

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
    // Skok bez animacji (5c-36): przy przywróceniu gry i zmianie systemu karuzela nie przejeżdża przez listę.
    function jumpTo(row) {
        var d = flow.highlightMoveDuration
        flow.highlightMoveDuration = 0
        flow.currentIndex = row
        flow.highlightMoveDuration = d
    }
    function selectSystem(i) {
        if (i < 0 || i >= AppState.sources.count)
            return
        systemIndex = i
        AppState.library.filter = AppState.sources.keyAt(i)
        page.jumpTo(0)
    }

    // Jak na pulpicie: nowa lista źródeł, zaznaczenie idzie za filtrem albo wraca do „Wszystkie”.
    Connections {
        target: AppState.sources
        function onCountChanged() {
            page.systemIndex = Math.max(0, AppState.sources.rowOf(AppState.library.filter))
            AppState.library.filter = AppState.sources.keyAt(page.systemIndex)
        }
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
                page.jumpTo(row)
        }
        flow.forceActiveFocus()
    }

    // Bieżąca gra (wiersz chwilowo pusty przy zmianie filtra = null).
    readonly property var current: {
        var g = AppState.library.count > 0 ? AppState.library.get(flow.currentIndex) : null
        return g && g.title !== undefined ? g : null
    }
    readonly property string heroUrl: current && current.hero ? current.hero : ""

    // Tło hero (5c-19): grafika tła bieżącej gry, poprzednia zostaje pod spodem, nowa pojawia się po wczytaniu.
    onHeroUrlChanged: {
        heroPrev.source = heroCur.status === Image.Ready ? heroCur.source : heroPrev.source
        heroCur.opacity = 0
        heroCur.source = heroUrl
    }
    Image {
        id: heroPrev
        anchors.fill: parent
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        sourceSize.width: Math.ceil(page.width)
        visible: page.heroUrl !== ""
    }
    Image {
        id: heroCur
        objectName: "hero"
        anchors.fill: parent
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        sourceSize.width: Math.ceil(page.width)
        opacity: 0
        onStatusChanged: if (status === Image.Ready) heroFade.restart()
        NumberAnimation on opacity { id: heroFade; running: false; to: 1; duration: 250 }
    }
    // Przyciemnienie ku dołowi: tytuł, okładki i podpowiedzi czytelne na każdym tle.
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, 0.45) }
            GradientStop { position: 0.45; color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, 0.7) }
            GradientStop { position: 0.75; color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, 0.92) }
            GradientStop { position: 1.0; color: Theme.background }
        }
    }

    Item {
        id: safe
        anchors.fill: parent
        anchors.leftMargin: parent.width * 0.05
        anchors.rightMargin: parent.width * 0.05
        anchors.topMargin: parent.height * 0.05
        anchors.bottomMargin: parent.height * 0.05

        Image {
            id: logo
            objectName: "gameLogo"
            anchors.left: parent.left
            anchors.top: parent.top
            // Rozmiar do wyboru w Ustawieniach (tymczasowo, 5c-21): małe / średnie / duże.
            readonly property real factor: AppState.settings.logoSize === "small" ? 0.8
                                           : AppState.settings.logoSize === "large" ? 1.5 : 1.15
            width: parent.width * 0.26 * factor
            height: parent.height * 0.2 * factor
            source: page.current && page.current.logo ? page.current.logo : ""
            visible: status === Image.Ready
            fillMode: Image.PreserveAspectFit
            horizontalAlignment: Image.AlignLeft
            verticalAlignment: Image.AlignTop
            asynchronous: true
            sourceSize.width: Math.ceil(width)
            sourceSize.height: Math.ceil(height)
        }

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

        Text {
            objectName: "offlineNote"
            anchors.top: systems.bottom
            anchors.topMargin: 16 * page.u
            anchors.horizontalCenter: parent.horizontalCenter
            visible: AppState.phase === "offline"
            text: "Brak połączenia z serwerem. Widać tylko zainstalowane gry." + (AppState.notice.length > 0 ? " " + AppState.notice : "")
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.bodySize
            textFormat: Text.PlainText
        }

        PathView {
            id: flow
            // Cover flow nisko, tuż nad tytułem i podpowiedziami (5c-19); góra ekranu dla tła i logo.
            anchors.bottom: info.top
            anchors.bottomMargin: 8 * page.u
            width: parent.width
            height: parent.height * 0.56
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
                readonly property real itemScale: PathView.itemScale ?? 0
                readonly property real coverHeight: flow.height * 0.68
                width: coverHeight * 0.75
                height: flow.height
                z: PathView.itemZ ?? 0
                opacity: PathView.isCurrentItem ? 1.0 : 0.7
                // Skala od dolnej krawędzi okładki: okładki stoją na jednej „podłodze”, odbicia pod nimi.
                transform: [
                    Scale {
                        origin.x: slot.width / 2
                        origin.y: slot.coverHeight
                        xScale: slot.itemScale
                        yScale: slot.itemScale
                    },
                    Rotation {
                        origin.x: slot.width / 2
                        origin.y: slot.coverHeight / 2
                        axis { x: 0; y: 1; z: 0 }
                        angle: slot.itemAngle
                    }
                ]
                // Odbicie (5c-21): żywa kopia kafelka okładki (animacje też), lustrzana, zanikająca maską
                // przezroczystości — bez zamalowywania kolorem, więc pasuje do każdego tła hero. Przy przewijaniu
                // kopia stoi (wydajność). Bez GPU (renderowanie programowe) odbicia nie ma.
                ShaderEffectSource {
                    id: mirror
                    sourceItem: tile
                    live: !flow.moving
                    hideSource: false
                    visible: false
                }
                Item {
                    id: fade
                    width: slot.width
                    height: slot.coverHeight
                    visible: false
                    layer.enabled: true
                    // Maska w układzie okładki przed odbiciem: dół okładki (po odbiciu tuż pod nią) najmocniej.
                    Rectangle {
                        anchors.fill: parent
                        gradient: Gradient {
                            GradientStop { position: 0.5; color: "transparent" }
                            GradientStop { position: 1.0; color: "white" }
                        }
                    }
                }
                MultiEffect {
                    id: reflection
                    objectName: "reflection"
                    y: slot.coverHeight + 6 * page.u
                    width: slot.width
                    height: slot.coverHeight
                    visible: slot.cover !== "" && GraphicsInfo.api !== GraphicsInfo.Software
                    source: mirror
                    maskEnabled: true
                    maskSource: fade
                    // Bez tego maska Qt jest progowa (widać / nie widać) i odbicie urywa się linią; tu płynnie wg alfy.
                    maskThresholdMin: 0.0
                    maskSpreadAtMin: 1.0
                    opacity: 0.4
                    // Lustro: dolna krawędź okładki u góry odbicia; zanika w 45% wysokości, więc mieści się nad tytułem.
                    transform: Scale { origin.y: slot.coverHeight / 2; yScale: -1 }
                }
                CoverTile {
                    id: tile
                    width: parent.width
                    height: slot.coverHeight
                    title: slot.title
                    system: slot.system
                    cover: slot.cover
                    textSize: 30 * page.u
                    focused: slot.PathView.isCurrentItem && flow.activeFocus
                }
            }
        }

        Column {
            id: info
            anchors.bottom: hints.top
            anchors.bottomMargin: 28 * page.u
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 10 * page.u
            readonly property var game: page.current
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
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: page.bodySize
                textFormat: Text.PlainText
            }
        }

        HintsBar {
            id: hints
            anchors.bottom: parent.bottom
            anchors.horizontalCenter: parent.horizontalCenter
            textSize: page.bodySize
            hints: [{button: "A", label: "Szczegóły"}, {button: "LB", label: "Poprzedni system"},
                    {button: "RB", label: "Następny system"}, {button: "START", label: "Ustawienia"}]
        }
    }
}
