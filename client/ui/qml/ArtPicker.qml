import QtQuick

// Przeglądarka grafik gry (7-6): okładka / tło / logo, statyczne albo animowane, kolejne strony, zmiana wielkości
// miniatur. A albo kliknięcie od razu wybiera grafikę; pełny ekran z powiększaniem tylko pod Y / prawym przyciskiem.
FocusScope {
    id: page
    readonly property bool tabFence: true  // Input.tab

    property var game: null
    property var art: AppState.art
    signal closed()
    signal chosen(string kind, bool animated, string ref)  // ref "" = domyślna
    // Wybór nie zamyka okna: od razu można zmienić tło i logo. Rodzaj grafiki → ref wybrany w tym oknie.
    property var picked: ({})
    property bool moving: false  // filtr zostaje po przejściu przez logo, które nie ma animacji
    readonly property string pickedKey: art.kind + (art.animated ? "+" : "")
    readonly property string pickedNote: picked[pickedKey] === undefined ? ""
        : AppState.jobMessage !== "" ? AppState.jobMessage
        : (picked[pickedKey] === "" ? "Przywrócono domyślną grafikę." : "Wybrano grafikę.")
          + (AppState.tv ? " " + Input.padName("LB / RB") + ": następny rodzaj." : " Możesz od razu zmienić pozostałe.")

    // Lista tytułów pod polem: przy pisaniu i po powrocie do pola; znika po wskazaniu tytułu.
    property bool suggesting: false
    readonly property bool titlesOpen: suggesting && term.text.trim() !== "" && art.games.length > 0
    // Czyje grafiki widać, gdy serwis nie rozpoznał gry na pewno, i co zrobić, gdy to nie ta.
    readonly property string gameNote: art.pickedTitle === "" ? ""
        : "Grafiki gry: " + art.pickedTitle + ". Jeśli to nie ta, wpisz tytuł w polu szukania."

    readonly property real u: AppState.tv ? Theme.tvScale(width, height) : 1
    readonly property real size: AppState.tv ? Theme.tvText * u : 18
    property real tile: Number(AppState.settings.artSize || 1)  // wielkość miniatur: 0.7…2.2
    property var pickedFile: ({})  // rodzaj → plik wybranej tu grafiki
    property int previewRow: -1
    property bool optionsOpen: false  // TV: pasek opcji tylko pod X; rodzaj grafiki zmieniają LB/RB
    readonly property var kinds: [{key: "cover", label: "OKŁADKA"}, {key: "hero", label: "TŁO"}, {key: "logo", label: "LOGO"}]

    function controls() {
        var out = [term, motion]
        for (var i = 0; i < tabs.count; ++i) out.push(tabs.itemAt(i))
        for (var s = 0; s < sourceTabs.count; ++s) out.push(sourceTabs.itemAt(s))
        out = out.concat([smaller, bigger, restoreButton, back])
        return out.filter(function (c) { return c && c.visible })
    }
    function move(step) {
        var all = controls()
        for (var i = 0; i < all.length; ++i) {
            if (all[i].activeFocus) {
                all[Math.max(0, Math.min(all.length - 1, i + step))].forceActiveFocus()
                return
            }
        }
        if (all.length > 0) all[0].forceActiveFocus()
    }
    function nextKind(step) {
        var i = kinds.findIndex(function (k) { return k.key === art.kind })
        var next = kinds[(i + step + kinds.length) % kinds.length].key
        if (next === "logo" && motion.activeFocus) grid.forceActiveFocus()  // przy logo filtr znika
        art.show(next, moving)
    }
    function searchNow(show) {
        typing.stop()
        if (term.text.trim() !== "") art.search(term.text, show)
        if (show) suggesting = false
    }
    function chooseGame(row) {
        var game = art.games[row]
        if (!game) return
        art.choose(game.id)
        suggesting = false
        grid.forceActiveFocus()
    }
    Timer { id: typing; interval: 300; onTriggered: page.searchNow(false) }
    function setOptions(on) {
        optionsOpen = on
        if (on) (sourceTabs.count > 0 ? sourceTabs.itemAt(0) : restoreButton).forceActiveFocus()
        else grid.forceActiveFocus()
    }
    function resize(f) {
        tile = Math.max(0.7, Math.min(2.2, tile * f))
        AppState.setSetting("look.art_size", tile.toFixed(3))
    }
    function choose(row) {
        if (row >= 0 && row < art.count) {
            var files = Object.assign({}, pickedFile)
            files[art.kind] = art.data(art.index(row, 0), 257)  // FileRole
            pickedFile = files
            pickRef(art.refAt(row))
        }
        if (previewRow >= 0) closePreview()
    }
    function pickRef(ref) {
        var next = Object.assign({}, picked)
        next[pickedKey] = ref
        if (!art.animated || ref === "") delete next[art.kind + (art.animated ? "" : "+")]  // ostatni wybór wygrywa
        picked = next
        page.chosen(art.kind, art.animated, ref)
    }
    function openPreview(row) {
        if (row < 0 || row >= art.count) return
        previewRow = row
        grid.currentIndex = row
        art.openPreview(row)
        preview.reset()
        preview.forceActiveFocus()
        if (row >= art.count - 3) art.loadMore()
    }
    function closePreview() {
        previewRow = -1
        art.openPreview(-1)
        grid.forceActiveFocus()
    }

    Component.onCompleted: {
        if (game) art.open(game.gameId, game.title, game.year || 0)
        Qt.callLater(function () { grid.forceActiveFocus() })
    }
    Component.onDestruction: art.close()

    // Klawisze, których nie obsłużył przycisk ani siatka.
    Keys.onPressed: (event) => {
        var a = Input.action(event)
        var from = a === "up" || a === "down" ? Input.focused(controls()) : null
        var next = from ? Input.vertical(controls(), from, a === "down") : null
        if (a === "back" && titlesOpen) { suggesting = false; term.forceActiveFocus() }
        else if (a === "down" && term.activeFocus && titlesOpen) { titles.currentIndex = 0; titles.forceActiveFocus() }
        else if (a === "back" && term.activeFocus && (event.key === Qt.Key_Backspace || art.count > 0)) {
            if (event.key !== Qt.Key_Backspace) grid.forceActiveFocus()  // Backspace w pustym polu nie zamyka okna
        } else if (a === "back" && optionsOpen) setOptions(false)
        else if (a === "back") page.closed()
        else if (a === "prev") nextKind(-1)
        else if (a === "next") nextKind(1)
        else if (a === "zoomOut") resize(1 / 1.25)
        else if (a === "zoomIn") resize(1.25)
        else if (a === "options" && AppState.tv) setOptions(!optionsOpen)
        else if (next) next.forceActiveFocus()
        else if (a === "down" && art.count > 0) { grid.currentIndex = Math.max(0, grid.currentIndex); grid.forceActiveFocus() }
        else if (a === "right") move(1)
        else if (a === "left") move(-1)
        else if (a === "up" || a === "down") { if (!from) move(1) }
        else if (a === "accept" && term.activeFocus) searchNow(!AppState.tv)  // w TV Enter to „Gotowe” klawiatury: najpierw lista
        else return
        event.accepted = true
    }

    Rectangle { anchors.fill: parent; color: Theme.background }
    MouseArea { anchors.fill: parent }

    Item {
        id: body
        anchors.fill: parent
        anchors.margins: AppState.tv ? parent.height * 0.05 : 32
        visible: page.previewRow < 0

        Column {
            id: top
            width: parent.width
            spacing: page.size * 0.5
            Item {
                width: parent.width
                height: Math.max(heading.height, back.visible ? back.height : 0)
                Text {
                    id: heading
                    anchors.verticalCenter: parent.verticalCenter
                    width: parent.width - page.size - (back.visible ? back.width : kindNames.width)
                    elide: Text.ElideRight
                    text: "GRAFIKI: " + (page.game ? page.game.title : "")
                    color: Theme.accentPixel
                    font.family: Theme.displayFont
                    font.pixelSize: page.size * 1.2
                    textFormat: Text.PlainText
                }
                Row {
                    id: kindNames
                    visible: AppState.tv
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: page.size
                    Repeater {
                        model: page.kinds
                        Text {
                            required property var modelData
                            text: modelData.label
                            color: page.art.kind === modelData.key ? Theme.primary : Theme.textMuted
                            font.family: Theme.displayFont
                            font.pixelSize: page.size * 0.9
                            textFormat: Text.PlainText
                        }
                    }
                }
                ActionButton {  // w TV wystarcza B z paska podpowiedzi
                    id: back
                    objectName: "artClose"
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    visible: !AppState.tv
                    text: "WRÓĆ"
                    primary: false
                    size: page.size
                    onActivated: page.closed()
                }
            }
            ButtonRow {
                id: searchRow
                width: parent.width - current.width - page.size
                spacing: page.size * 0.6
                FormField {
                    id: term
                    objectName: "artTerm"
                    width: Math.min(24 * page.size, top.width * 0.6)
                    size: page.size
                    placeholder: "Szukaj pod innym tytułem"
                    onTextChanged: {
                        page.suggesting = true
                        if (text.trim().length > 1) typing.restart(); else typing.stop()
                    }
                    onActiveFocusChanged: if (activeFocus) page.suggesting = true
                }
                ActionButton {
                    id: motion
                    objectName: "motion"
                    height: term.height
                    text: page.art.animated ? "FILTR: ANIMOWANE" : "FILTR: NIERUCHOME"
                    primary: page.art.animated
                    quiet: true
                    size: page.size
                    visible: page.art.kind !== "logo"
                    onActivated: {
                        page.moving = !page.art.animated
                        page.art.show(page.art.kind, page.moving)
                    }
                }
            }
            ButtonRow {
                width: parent.width - current.width - page.size
                visible: !AppState.tv || page.optionsOpen
                spacing: page.size * 0.4
                Repeater {
                    id: tabs
                    model: page.kinds
                    ActionButton {
                        required property var modelData
                        objectName: "kind_" + modelData.key
                        visible: !AppState.tv
                        text: modelData.label
                        primary: page.art.kind === modelData.key
                        quiet: true
                        size: page.size
                        onActivated: page.art.show(modelData.key, page.moving)
                    }
                }
                Repeater {
                    id: sourceTabs
                    model: page.art.sources.length > 1 ? page.art.sources : []
                    ActionButton {
                        required property var modelData
                        objectName: "source_" + modelData.id
                        text: modelData.label.toUpperCase()
                        primary: page.art.source === modelData.id
                        quiet: true
                        size: page.size
                        onActivated: {
                            page.art.useSource(modelData.id)
                            page.searchNow(false)  // lista tytułów z tego serwisu
                        }
                    }
                }
                ActionButton { id: smaller; objectName: "smaller"; text: "−"; visible: !AppState.tv; primary: false; quiet: true; size: page.size; onActivated: page.resize(1 / 1.25) }
                ActionButton { id: bigger; objectName: "bigger"; text: "+"; visible: !AppState.tv; primary: false; quiet: true; size: page.size; onActivated: page.resize(1.25) }
                ActionButton {
                    id: restoreButton
                    objectName: "restoreArt"
                    text: "DOMYŚLNA"
                    primary: false
                    quiet: true
                    size: page.size
                    onActivated: page.pickRef("")
                }
            }
            Text {
                objectName: "artStatus"
                width: parent.width
                wrapMode: Text.WordWrap
                visible: text.length > 0
                text: page.art.message.length > 0 ? page.art.message
                      : page.art.busy ? (page.art.count > 0 ? "Wczytuję kolejne…" : "Szukam grafik…") : page.pickedNote !== "" ? page.pickedNote : page.gameNote
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: page.size
                textFormat: Text.PlainText
            }
        }

        // Grafiki, których gra używa teraz; po wyborze od razu nowe.
        Row {
            id: current
            objectName: "artCurrent"
            anchors.right: parent.right
            y: top.y + searchRow.y
            height: page.size * 3.6
            spacing: page.size * 0.5
            Repeater {
                model: page.kinds
                Rectangle {
                    id: slot
                    required property var modelData
                    readonly property string hash: page.game ? page.game[modelData.key] || "" : ""
                    readonly property url file: page.pickedFile[modelData.key] || (hash ? "image://es/" + hash : "")
                    width: height * (modelData.key === "cover" ? 0.667 : 2)
                    height: current.height
                    color: Theme.surface
                    border.color: page.art.kind === modelData.key ? Theme.primary : Theme.surfaceRaised
                    border.width: 1
                    MotionView {
                        objectName: "current_" + slot.modelData.key
                        anchors.fill: parent
                        anchors.margins: 2
                        visible: !still.visible
                        source: still.visible ? "" : slot.file
                        paused: true
                    }
                    Image {
                        id: still
                        anchors.fill: parent
                        anchors.margins: 2
                        visible: slot.file.toString().indexOf("image:") === 0
                        source: visible ? slot.file : ""
                        sourceSize.height: height
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: slot.file.toString() === ""
                        text: "brak"
                        color: Theme.textMuted
                        font.family: Theme.bodyFont
                        font.pixelSize: page.size * 0.7
                        textFormat: Text.PlainText
                    }
                }
            }
        }

        Rectangle {
            objectName: "artTitles"
            z: 2
            x: 0
            y: top.y + searchRow.y + term.height + 4
            width: Math.min(body.width, 34 * page.size)
            height: titles.height + titlesHint.height + page.size
            visible: page.titlesOpen
            color: Theme.surface
            border.color: Theme.surfaceRaised
            border.width: 2
            radius: 8
            ListView {
                id: titles
                objectName: "artTitlesList"
                readonly property real edge: page.size * 0.3  // miejsce na ramkę zaznaczenia
                y: page.size * 0.2
                width: parent.width
                topMargin: edge
                bottomMargin: edge
                spacing: edge
                height: Math.min(contentHeight + 2 * edge, body.height * 0.6)
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                keyNavigationEnabled: false
                highlightFollowsCurrentItem: false
                onCurrentIndexChanged: titlesWheel.follow()
                SmoothWheel { id: titlesWheel; target: titles }
                model: page.art.games
                delegate: Item {  // lista sama ustawia `x` pozycji, więc odstęp z boku musi być w środku
                    id: found
                    required property var modelData
                    required property int index
                    width: titles.width
                    height: title.implicitHeight
                    ActionButton {
                        id: title
                        objectName: "artGame" + found.index
                        x: page.size * 0.5
                        width: parent.width - 2 * x
                        alignLeft: true
                        text: found.modelData.title
                        primary: page.art.picked === found.modelData.id
                        quiet: true
                        marked: titles.activeFocus && titles.currentIndex === found.index
                        size: page.size * 0.9
                        onActivated: page.chooseGame(found.index)
                    }
                }
                Keys.onPressed: (event) => {
                    switch (Input.action(event)) {
                    case "down": currentIndex = Math.min(count - 1, currentIndex + 1); break
                    case "up": if (currentIndex > 0) --currentIndex; else term.forceActiveFocus(); break
                    case "accept": page.chooseGame(currentIndex); break
                    case "left": case "right": break
                    default: return
                    }
                    event.accepted = true
                }
            }
            Text {
                id: titlesHint
                x: page.size
                y: titles.y + titles.height
                width: parent.width - 2 * page.size
                wrapMode: Text.WordWrap
                topPadding: page.size * 0.4
                text: "Nie ma tu Twojej gry? Serwis podaje tylko najbliższe tytuły. Wpisz dokładniejszy."
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: page.size * 0.85
                textFormat: Text.PlainText
            }
        }

        GridView {
            id: grid
            objectName: "artGrid"
            anchors.top: top.bottom
            anchors.topMargin: Math.max(0, current.y + current.height - top.y - top.height) + page.size * 0.5
            anchors.bottom: footer.top
            anchors.bottomMargin: page.size * 0.6
            width: parent.width
            clip: true
            model: page.art
            keyNavigationEnabled: false
            highlightFollowsCurrentItem: false
            onCurrentIndexChanged: gridWheel.follow()
            SmoothWheel { id: gridWheel; target: grid }
            readonly property real ratio: page.art.kind === "cover" ? 1.5 : page.art.kind === "hero" ? 0.33 : 0.5
            readonly property real wanted: (page.art.kind === "cover" ? 190 : 380) * page.tile * Math.max(1, page.u)
            readonly property int columns: Math.max(1, Math.floor(width / wanted))
            cellWidth: Math.floor(width / columns)
            cellHeight: Math.floor((cellWidth - page.size) * ratio + page.size * 2.4)
            // Koniec listy w zasięgu wzroku = następna strona.
            onAtYEndChanged: if (atYEnd && count > 0) page.art.loadMore()

            Keys.onPressed: (event) => {
                if (count === 0) return
                var i = currentIndex
                switch (Input.action(event)) {
                case "left": if (i > 0) --currentIndex; break
                case "right": if (i < count - 1) ++currentIndex; break
                case "up":
                    if (i >= columns) currentIndex = i - columns
                    else page.move(0)
                    break
                case "down":
                    if (i + columns < count) currentIndex = i + columns
                    else if (Math.floor(i / columns) < Math.floor((count - 1) / columns)) currentIndex = count - 1
                    else if (page.art.more) page.art.loadMore()
                    break
                case "accept": page.choose(i); break
                case "preview": page.openPreview(i); break
                default: return
                }
                event.accepted = true
            }

            delegate: Item {
                id: cell
                required property int index
                required property url file
                required property bool failed
                required property string info
                readonly property bool current: GridView.isCurrentItem && grid.activeFocus
                readonly property bool isPicked: page.picked[page.pickedKey] !== undefined && page.picked[page.pickedKey] === page.art.refAt(index)
                width: grid.cellWidth
                height: grid.cellHeight
                Component.onCompleted: page.art.loadThumb(index)
                Rectangle {
                    id: frame
                    anchors.fill: parent
                    anchors.margins: page.size * 0.3
                    anchors.bottomMargin: page.size * 1.6
                    color: Theme.surface
                    border.color: cell.current ? Theme.focusRing : cell.isPicked ? Theme.primary : Theme.surfaceRaised
                    border.width: cell.current || cell.isPicked ? Math.max(3, page.size * 0.15) : 1
                    MotionView {
                        objectName: "tile" + cell.index
                        anchors.fill: parent
                        anchors.margins: frame.border.width
                        source: cell.file
                        // Ruszają się wszystkie widoczne kafelki; przy przewijaniu, poza ekranem, w trakcie gry i w nieaktywnym oknie stoją.
                        paused: !AppState.motion.active || grid.moving || cell.y + cell.height <= grid.contentY || cell.y >= grid.contentY + grid.height
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: cell.file.toString() === ""
                        text: cell.failed ? "nie da się\notworzyć" : "wczytuję…"
                        horizontalAlignment: Text.AlignHCenter
                        color: Theme.textMuted
                        font.family: Theme.bodyFont
                        font.pixelSize: page.size * 0.85
                        textFormat: Text.PlainText
                    }
                }
                Text {
                    anchors.top: frame.bottom
                    anchors.topMargin: page.size * 0.2
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    elide: Text.ElideRight
                    text: cell.isPicked ? "WYBRANA" : cell.info
                    color: cell.isPicked ? Theme.primary : Theme.textMuted
                    font.family: Theme.bodyFont
                    font.pixelSize: page.size * 0.85
                    textFormat: Text.PlainText
                }
                MouseArea {
                    anchors.fill: parent
                    enabled: AppState.pointer
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    onClicked: (mouse) => mouse.button === Qt.RightButton ? page.openPreview(cell.index) : page.choose(cell.index)
                }
            }
        }

        Item {
            id: footer
            anchors.bottom: parent.bottom
            width: parent.width
            height: hints.visible ? hints.height : 0
            HintsBar {
                id: hints
                visible: AppState.tv
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                textSize: page.size
                hints: [{button: "A", label: "Wybierz"}, {button: "Y", label: "Powiększ"}, {button: "LB RB", label: "Rodzaj"}, {button: "LT RT", label: "Wielkość"},
                        {button: "X", label: "Opcje"}, {button: "B", label: "Wróć"}]
            }
        }
    }

    // Podgląd na cały ekran. Strzałki: poprzednia / następna, a po powiększeniu przesuwanie; LB/RB: poprzednia / następna, LT/RT albo kółko: skala.
    FocusScope {
        id: preview
        objectName: "artPreview"
        anchors.fill: parent
        visible: page.previewRow >= 0
        property real zoom: 1
        function reset() { zoom = 1; area.contentX = 0; area.contentY = 0 }
        function zoomTo(z) {
            z = Math.max(1, Math.min(8, z))
            // Środek widoku zostaje w miejscu.
            var cx = (area.contentX + area.width / 2) / area.contentWidth
            var cy = (area.contentY + area.height / 2) / area.contentHeight
            zoom = z
            area.contentX = Math.max(0, Math.min(area.contentWidth - area.width, cx * area.contentWidth - area.width / 2))
            area.contentY = Math.max(0, Math.min(area.contentHeight - area.height, cy * area.contentHeight - area.height / 2))
        }
        function pan(dx, dy) {
            area.contentX = Math.max(0, Math.min(area.contentWidth - area.width, area.contentX + dx * area.width / 5))
            area.contentY = Math.max(0, Math.min(area.contentHeight - area.height, area.contentY + dy * area.height / 5))
        }

        Keys.onPressed: (event) => {
            var a = Input.action(event)
            switch (a) {
            case "accept": page.choose(page.previewRow); break
            case "back": if (zoom > 1) zoomTo(1); else page.closePreview(); break
            case "zoomIn": zoomTo(zoom * 1.5); break
            case "zoomOut": zoomTo(zoom / 1.5); break
            case "next": page.openPreview(page.previewRow + 1); break
            case "prev": page.openPreview(page.previewRow - 1); break
            case "left": if (zoom > 1) pan(-1, 0); else page.openPreview(page.previewRow - 1); break
            case "right": if (zoom > 1) pan(1, 0); else page.openPreview(page.previewRow + 1); break
            case "up": pan(0, -1); break
            case "down": pan(0, 1); break
            default: return
            }
            event.accepted = true
        }

        Rectangle { anchors.fill: parent; color: Theme.background }
        MouseArea { anchors.fill: parent }

        Flickable {
            id: area
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: bar.top
            anchors.margins: page.size
            contentWidth: width * preview.zoom
            contentHeight: height * preview.zoom
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            interactive: AppState.pointer && preview.zoom > 1
            MotionView {
                objectName: "artFull"
                width: area.contentWidth
                height: area.contentHeight
                source: page.art.preview
                paused: !AppState.motion.active
            }
        }
        WheelHandler {
            enabled: AppState.pointer
            onWheel: (event) => preview.zoomTo(preview.zoom * (event.angleDelta.y > 0 ? 1.25 : 0.8))
        }
        Text {
            anchors.centerIn: area
            visible: page.art.preview.toString() === ""
            text: page.art.previewFailed ? "Tej grafiki nie da się otworzyć."
                  : page.art.animated ? "Wczytuję animację. Duża może potrwać do 2 minut." : "Wczytuję…"
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
        Column {
            id: bar
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: AppState.tv ? page.height * 0.05 : 24
            spacing: page.size * 0.6
            Text {
                objectName: "artPreviewInfo"
                text: (page.previewRow + 1) + " z " + page.art.count + (page.art.more ? "+" : "") + "    "
                      + page.art.infoAt(page.previewRow) + "    " + Math.round(preview.zoom * 100) + "%"
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: page.size
                textFormat: Text.PlainText
            }
            HintsBar {
                visible: AppState.tv
                textSize: page.size
                hints: preview.zoom > 1
                       ? [{button: "A", label: "Wybierz"}, {button: "✥", label: "Przesuń"}, {button: "LT RT", label: "Wielkość"},
                          {button: "B", label: "Cała grafika"}]
                       : [{button: "A", label: "Wybierz"}, {button: "↔", label: "Następna"}, {button: "RT", label: "Powiększ"},
                          {button: "B", label: "Wróć"}]
            }
            ButtonRow {
                visible: !AppState.tv
                spacing: page.size * 0.6
                ActionButton { objectName: "artChoose"; text: "WYBIERZ"; size: page.size; onActivated: page.choose(page.previewRow) }
                ActionButton { text: "‹"; primary: false; size: page.size; onActivated: page.openPreview(page.previewRow - 1) }
                ActionButton { text: "›"; primary: false; size: page.size; onActivated: page.openPreview(page.previewRow + 1) }
                ActionButton { text: "−"; primary: false; size: page.size; onActivated: preview.zoomTo(preview.zoom / 1.5) }
                ActionButton { text: "+"; primary: false; size: page.size; onActivated: preview.zoomTo(preview.zoom * 1.5) }
                ActionButton { text: "WRÓĆ"; primary: false; size: page.size; onActivated: page.closePreview() }
            }
        }
    }
}
