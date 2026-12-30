import QtQuick

// Okno klienta: jedno drzewo widoków, dwa profile (SPECIFICATION §11). Rejestracja, biblioteka na pulpicie albo
// w TV, szczegóły jako osobny ekran; powrót przywraca fokus na tę samą grę.
Window {
    id: root

    property var details: null
    property string lastKey  // zaznaczenie w bibliotece; ekrany powstają od nowa po każdym powrocie (8-5)
    property bool settingsOpen: false
    property string settingsSection: ""  // dział otwarty od razu
    onSettingsOpenChanged: if (!settingsOpen) settingsSection = ""
    property bool exitOpen: false
    property bool queueOpen: false  // kolejka pobierania w TV (Y); na pulpicie otwiera ją LibraryDesktop
    property bool updateOpen: false
    property string detailsOption: ""  // okno strony gry otwarte od razu (menu przytrzymanej gry)
    readonly property bool tablet: AppState.touch && Math.min(width, height) >= 600  // jak w ustawieniach Androida: krótszy bok
    Binding { target: AppState; property: "board"; value: root.tablet && AppState.settings.touchView !== "tv" }
    property string offeredVersion  // propozycja nowej wersji programu raz na uruchomienie, tylko w bibliotece
    readonly property bool offerUpdate: AppState.newVersion !== "" && AppState.newVersion !== offeredVersion && active
                                        && AppState.phase === "ready" && details === null && !settingsOpen && !exitOpen && !queueOpen
                                        && !approval.visible && (!AppState.jobActive || AppState.jobBackground)
    onOfferUpdateChanged: if (offerUpdate) updateOpen = true
    // Tylko w programie (client/main): w testach okno nie zajmuje ekranu.
    property bool manageFullscreen: false
    property bool fullscreen: AppState.tv
    property bool startHidden: false  // start razem z Windows (8-16)
    property int windowedVisibility: Window.Windowed

    width: 1280
    height: 720
    visible: !startHidden
    title: "EmuStart"
    color: Theme.background

    // TV = cały ekran; F11 przełącza w obu widokach (6b-18).
    onFullscreenChanged: applyFullscreen()
    Component.onCompleted: applyFullscreen()
    function applyFullscreen() {
        if (!manageFullscreen || fullscreen === (visibility === Window.FullScreen))
            return
        if (fullscreen) {
            windowedVisibility = visibility === Window.Maximized ? Window.Maximized : Window.Windowed
            visibility = Window.FullScreen
        } else {
            visibility = windowedVisibility
        }
    }
    Connections {
        target: AppState
        function onTvChanged() { root.fullscreen = AppState.tv; root.queueOpen = false }
        function onPlayerChanged() { root.lastKey = ""; root.details = null }
    }
    // Deck (8-14): zamknięte okno chowa się do ikony przy zegarze, a wraca przy pytaniu, błędzie albo z menu ikony.
    // W TV Deck jest tylko przy schowanym oknie (8-108).
    readonly property bool deckReady: AppState.settings.deck === "1" && AppState.phase !== "accounts" && AppState.phase !== "failed"
    readonly property bool deckOn: deckReady && (!AppState.tv || tucked)
    property bool tucked: startHidden
    property bool menuOnly: false  // pokazane tylko na czas menu nad grą
    onClosing: (close) => {
        if (deckReady) {
            close.accepted = false
            tuck()
        }
        else if (manageFullscreen) Qt.exit(0)
    }
    function tuck() {
        exitOpen = false
        tucked = true  // najpierw Deck z ikoną, potem znika okno
        visible = false
        if (AppState.settings.deckTold !== "1" && deckLoader.item) {
            deckLoader.item.notice("EmuStart działa dalej w tle. Otworzysz go albo zamkniesz ikoną obok zegara.")
            AppState.setSetting("deck.told", "1")
        }
    }
    onDeckOnChanged: if (!deckOn && !visible) reveal()
    function reveal() {
        menuOnly = false
        visible = true
        tucked = false
        if (visibility === Window.Minimized) visibility = windowedVisibility
        applyFullscreen()
        raise()
        requestActivate()
    }
    Connections {
        target: AppState
        // Schowane okno wraca, gdy bez niego nic się nie da zrobić: rejestracja albo wyłączony Deck.
        function onPhaseChanged() {
            if (!root.visible && (AppState.phase === "enroll" || AppState.phase === "accounts" || AppState.phase !== "loading" && !root.deckOn)) root.reveal()
        }
        function onGameMenuChanged() {
            if (AppState.gameMenu !== "" && !root.visible) { root.reveal(); root.menuOnly = true }
            else if (AppState.gameMenu === "" && root.menuOnly) { root.menuOnly = false; root.tucked = true; root.visible = false }
        }
    }
    Loader {
        id: deckLoader
        objectName: "deck"
        active: root.deckOn && root.manageFullscreen
        sourceComponent: Deck {
            onMainRequested: (game) => {
                root.reveal()
                if (!game) return
                root.settingsOpen = false
                root.details = game
                AppState.openGame(game.gameId)
            }
            onSettingsRequested: { root.reveal(); root.details = null; root.settingsOpen = true }
            onExitRequested: {
                if (!AppState.jobActive || AppState.jobBackground) Qt.exit(0)
                else { root.reveal(); root.exitOpen = true }
            }
        }
    }
    Shortcut { sequence: "F11"; onActivated: root.fullscreen = !root.fullscreen }

    // Okna od góry: zamknięcie jednego oddaje sterowanie następnemu otwartemu, na końcu ekranowi.
    function focusTop() {
        if (gameMenu.active && gameMenu.item) gameMenu.item.forceActiveFocus()
        else if (approval.visible) approval.forceActiveFocus()
        else {
            var open = [saveConflictDialog, storageDialog, folderSetup, updateDialog, exitDialog, queueDialog].filter(function (d) { return d.active && d.item })
            if (open.length > 0) open[0].item.forceActiveFocus()
            else screen.forceActiveFocus()
        }
    }
    function focusDialog(item) { if (item) { item.focusStart(); root.focusTop() } }

    Loader {
        id: screen
        objectName: "screen"
        anchors.fill: parent
        focus: true
        enabled: !approval.visible && !root.exitOpen && !root.updateOpen && !AppState.storageAsk && !AppState.foldersAsk && !root.queueOpen && AppState.gameMenu === ""
                 && !AppState.saveConflict.gameId
        sourceComponent: AppState.phase === "loading" ? loadingPage
                       : AppState.phase === "failed" ? failedPage
                       : AppState.phase === "accounts" ? playersPage
                       : AppState.phase === "enroll" ? enrollPage
                       : root.settingsOpen ? settingsPage
                       : root.details !== null ? detailsPage
                       : !AppState.tv ? desktopPage
                       : AppState.board ? tabletPage
                       : AppState.navigation.depth < 2 ? platformsPage : tvPage
        // Start / F10 z biblioteki otwiera ustawienia (klawisz, którego ekran nie obsłużył).
        Keys.onPressed: (event) => {
            if (Input.action(event) === "menu" && root.details === null && AppState.phase !== "enroll" && AppState.phase !== "accounts" && AppState.phase !== "failed") {
                root.settingsOpen = true
                event.accepted = true
            } else if (Input.action(event) === "preview" && AppState.tv && (AppState.phase === "ready" || AppState.phase === "offline")) {
                root.queueOpen = true
                event.accepted = true
            }
        }
    }

    // TV: co robi program (postęp albo wynik zadania) w prawym górnym rogu. Szczegóły gry mają własny pasek.
    Rectangle {
        id: tvJob
        objectName: "tvJob"
        readonly property real u: Theme.tvScale(root.width, root.height)
        readonly property bool onScreen: AppState.tv && (AppState.phase === "ready" || AppState.phase === "offline")
                                         && (root.settingsOpen || root.details === null && !AppState.board)  // tablet ma postęp w panelu
        visible: onScreen && (AppState.jobActive || tvJobBar.animating || (AppState.jobMessage.length > 0 && messageTime.running))
        anchors.right: parent.right
        // Dotyk: w górnym pasku obok przycisków, a na wąskim ekranie pod nim.
        readonly property bool inBar: AppState.touch && root.width >= 600
        anchors.rightMargin: inBar && !root.settingsOpen ? (root.tablet ? 312 : 256) : AppState.touch ? 20 : root.width * 0.05
        y: inBar ? 8 : AppState.touch ? 68 : root.height * 0.05 + (AppState.phase === "offline" ? 48 * u : 0)  // pod informacją o braku połączenia
        width: root.width * 0.33
        height: tvJobBar.implicitHeight + 28 * u
        radius: 12 * u
        color: Qt.rgba(Theme.surface.r, Theme.surface.g, Theme.surface.b, 0.9)
        JobBar {
            id: tvJobBar
            x: 18 * tvJob.u
            y: 14 * tvJob.u
            width: parent.width - 2 * x
            size: Theme.tvText * 0.88 * tvJob.u
            wrap: true
        }
        Timer { id: messageTime; interval: AppState.jobMessage.startsWith("Błąd:") ? 30000 : 15000 }
        Connections {
            target: AppState
            function onJobChanged() { if (AppState.jobMessage.length > 0) messageTime.restart() }
        }
    }

    Loader {
        id: queueDialog
        objectName: "queueDialog"
        anchors.fill: parent
        active: root.queueOpen
        sourceComponent: QueueMenu {
            size: Theme.tvText * Theme.tvScale(root.width, root.height)
            onDismissed: root.queueOpen = false
        }
        onLoaded: root.focusTop()
        onActiveChanged: if (!active) root.focusTop()
    }

    Loader {
        id: exitDialog
        objectName: "exitDialog"
        anchors.fill: parent
        active: root.exitOpen
        sourceComponent: OptionsDialog {
            size: AppState.tv ? Theme.tvText * Theme.tvScale(root.width, root.height) : 18
            title: "Wyjść z EmuStart?"
            note: AppState.jobActive ? (root.deckReady ? "Schowany program pracuje dalej. Zamknięcie przerwie trwające zadanie; pobieranie gry można potem wznowić."
                                                       : "Trwające zadanie zostanie przerwane. Pobieranie gry można potem wznowić.") : ""
            allowEmpty: true
            confirmText: root.deckReady ? "SCHOWAJ DO ZASOBNIKA" : "WYJDŹ"
            otherText: root.deckReady ? "ZAMKNIJ PROGRAM" : ""
            // `exit`, nie `quit`: ono pyta okna, a przy Decku to okno tylko się chowa
            onConfirmed: root.deckReady ? root.tuck() : Qt.exit(0)
            onOther: Qt.exit(0)
            onCanceled: root.exitOpen = false
        }
        onLoaded: Qt.callLater(function () { root.focusDialog(item) })
        onActiveChanged: if (!active) root.focusTop()
    }

    Loader {
        id: updateDialog
        objectName: "updateDialog"
        anchors.fill: parent
        active: root.updateOpen
        sourceComponent: OptionsDialog {
            size: AppState.tv ? Theme.tvText * Theme.tvScale(root.width, root.height) : 18
            title: "Nowa wersja EmuStart: " + AppState.newVersion
            note: "Do pobrania " + mb(AppState.newVersionBytes) + ". Potem program zamknie się i uruchomi w nowej wersji. "
                  + "Gry, zapisy i ustawienia zostają. Zainstalujesz ją też później w Ustawieniach → Aktualizacje."
            allowEmpty: true
            confirmText: "ZAINSTALUJ"
            onConfirmed: { root.updateOpen = false; AppState.installProgram() }
            onCanceled: root.updateOpen = false
        }
        onLoaded: { root.offeredVersion = AppState.newVersion; Qt.callLater(function () { root.focusDialog(item) }) }
        onActiveChanged: if (!active) root.focusTop()
    }

    // Telefon i tablet: pierwsza gra potrzebuje zgody systemu na wspólny folder.
    Loader {
        id: storageDialog
        objectName: "storageDialog"
        anchors.fill: parent
        active: AppState.storageAsk
        sourceComponent: OptionsDialog {
            size: AppState.tv ? Theme.tvText * Theme.tvScale(root.width, root.height) : 18
            title: "Zgoda na zapisywanie gier"
            note: "EmuStart zapisuje gry w folderze, z którego czytają je emulatory. System wymaga na to Twojej zgody. "
                  + "Na następnym ekranie włącz dostęp do plików dla EmuStart New i wróć tutaj. Gra zainstaluje się sama."
            allowEmpty: true
            confirmText: "PRZEJDŹ DO USTAWIEŃ"
            onConfirmed: AppState.answerStorage(true)
            onCanceled: AppState.answerStorage(false)
        }
        onLoaded: Qt.callLater(function () { root.focusDialog(item) })
        onActiveChanged: if (!active) root.focusTop()
    }

    Loader {
        id: folderSetup
        objectName: "folderSetup"
        anchors.fill: parent
        active: AppState.foldersAsk
        sourceComponent: FolderSetup {
            size: AppState.tv ? Theme.tvText * Theme.tvScale(root.width, root.height) : 18
            onConfirmed: AppState.answerFolders(true)
            onCanceled: AppState.answerFolders(false)
        }
        onLoaded: root.focusTop()
        onActiveChanged: if (!active) root.focusTop()
    }

    // Zapisy gry zmienione tutaj i na innym urządzeniu (6c-2): gra rusza po wyborze, druga wersja zostaje w kopii.
    Loader {
        id: saveConflictDialog
        objectName: "saveConflictDialog"
        anchors.fill: parent
        active: !!AppState.saveConflict.gameId
        sourceComponent: OptionsDialog {
            readonly property var conflict: AppState.saveConflict
            function when(ms) { return new Date(ms).toLocaleString(Qt.locale("pl_PL"), "d MMMM yyyy, HH:mm") }
            size: AppState.tv ? Theme.tvText * Theme.tvScale(root.width, root.height) : 18
            title: "Który zapis gry wczytać?"
            note: "Zapisy zmieniły się na tym komputerze i na innym urządzeniu. Zaznaczony jest nowszy według daty; jeśli dalej zaszła inna wersja, wybierz ją. Druga zostanie w kopii."
            sections: [{id: "saves", title: "Zapis", atLeastOne: true, single: true, items: [
                {key: "local", label: "Z tego komputera, " + when(conflict.localAt) + (conflict.localAt >= conflict.serverAt ? " · nowszy" : "")},
                {key: "remote", label: "Z serwera, " + when(conflict.serverAt)
                                       + (conflict.device ? " (" + conflict.device + ")" : "")
                                       + (conflict.serverAt > conflict.localAt ? " · nowszy" : "")}]}]
            chosen: ({saves: [conflict.localAt >= conflict.serverAt ? "local" : "remote"]})
            confirmText: "GRAJ"
            onConfirmed: (chosen) => AppState.play(conflict.gameId, chosen.saves[0], conflict.state || "")
            onCanceled: AppState.saveConflict = ({})
        }
        onLoaded: Qt.callLater(function () { root.focusDialog(item) })
        onActiveChanged: if (!active) root.focusTop()
    }

    // Home w grze, której emulator nie ma własnego menu (6b-21).
    Loader {
        id: gameMenu
        objectName: "gameMenu"
        anchors.fill: parent
        z: 20
        active: AppState.gameMenu !== ""
        sourceComponent: MoreMenu {
            title: "GRA"
            note: AppState.gameMenu.split(" ").indexOf("failed") >= 0 ? "Nie udało się zapisać stanu. Gra nie została zamknięta."
                  : AppState.gameMenu.split(" ").indexOf("save_exit") >= 0 ? "Po „Zapisz i wyjdź” następnym razem zaczniesz od tego miejsca." : ""
            size: AppState.tv ? Theme.tvText * Theme.tvScale(root.width, root.height) : 18
            items: [{key: "back", label: "Wróć do gry"}]
                .concat([{key: "save", label: "Zapisz stan"}, {key: "load", label: "Wczytaj stan"},
                         {key: "save_exit", label: "Zapisz i wyjdź"}]
                        .filter(function (e) { return AppState.gameMenu.split(" ").indexOf(e.key) >= 0 }))
                .concat([{key: "exit", label: "Wyjdź z gry"}])
            onChosen: (key) => AppState.chooseGameMenu(key)
            onClosed: AppState.chooseGameMenu("back")
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) root.focusTop()
    }

    // Wyjście awaryjne z widoku TV (8-37): mysz niczym nie steruje, ale dwa kliknięcia wracają do widoku komputerowego.
    MouseArea {
        id: tvEscape
        objectName: "tvEscape"
        property bool asked: false
        anchors.fill: parent
        z: 30
        enabled: !AppState.pointer && AppState.gameMenu === ""
        onEnabledChanged: asked = false
        onClicked: {
            if (asked) AppState.setSetting("profile", "desktop")
            else { asked = true; tvEscapeTime.restart() }
        }
        Timer { id: tvEscapeTime; interval: 10000; onTriggered: tvEscape.asked = false }
        Rectangle {
            readonly property real u: Theme.tvScale(root.width, root.height)
            visible: tvEscape.asked
            anchors.horizontalCenter: parent.horizontalCenter
            y: parent.height * 0.05
            width: escapeText.width + 48 * u
            height: escapeText.height + 32 * u
            radius: 12 * u
            color: Theme.surface
            border.color: Theme.focusRing
            border.width: 2
            Text {
                id: escapeText
                anchors.centerIn: parent
                text: "Kliknij jeszcze raz, aby wrócić do widoku komputerowego."
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: Theme.tvText * parent.u
                textFormat: Text.PlainText
            }
        }
    }

    // Dotknięcie ekranu chowa podpowiedzi pada; samo zdarzenie idzie dalej.
    Item {
        anchors.fill: parent
        z: 100
        PointHandler { enabled: AppState.touch; onActiveChanged: if (active) AppState.padActive = false }
    }

    // Nad wszystkim: zgłoszenia nowych urządzeń dla konta admin.
    DeviceApproval {
        id: approval
        objectName: "approval"
        anchors.fill: parent
        z: 10
        onVisibleChanged: if (!visible) root.focusTop()
    }

    Component {
        id: loadingPage
        Text {
            text: AppState.notice || "ŁĄCZĘ Z SERWEREM…"
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: 32
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }
    Component {  // program nie ma folderu albo bazy: nic poza tym ekranem nie zadziała
        id: failedPage
        FocusScope {
            objectName: "failedPage"
            focus: true
            Column {
                anchors.centerIn: parent
                width: Math.min(parent.width * 0.8, 900)
                spacing: 24
                Text {
                    width: parent.width
                    text: "NIE UDAŁO SIĘ URUCHOMIĆ PROGRAMU"
                    textFormat: Text.PlainText
                    wrapMode: Text.WordWrap
                    color: Theme.accentPixel
                    font.family: Theme.displayFont
                    font.pixelSize: 32
                }
                Text {
                    objectName: "failedReason"
                    width: parent.width
                    text: AppState.notice
                    textFormat: Text.PlainText
                    wrapMode: Text.WordWrap
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: 24
                }
                ButtonRow {
                    ActionButton {
                        id: failedRetry
                        objectName: "failedRetry"
                        focus: true
                        text: "SPRÓBUJ PONOWNIE"
                        KeyNavigation.right: failedClose
                        onActivated: AppState.changePlayer()  // uruchamia program od nowa
                    }
                    ActionButton {
                        id: failedClose
                        text: "ZAMKNIJ PROGRAM"
                        primary: false
                        KeyNavigation.left: failedRetry
                        onActivated: Qt.exit(0)
                    }
                }
            }
        }
    }
    Component {
        id: playersPage
        PlayersScreen {}
    }
    Component {
        id: enrollPage
        EnrollScreen {
            onSubmitted: (link, login, password, device) => AppState.enroll(link, login, password, device)
        }
    }
    Component {
        id: settingsPage
        SettingsScreen {
            startSection: root.settingsSection
            topCard: tvJob.visible ? tvJob.y + tvJob.height : 0
            onClosed: root.settingsOpen = false
            onExitRequested: root.exitOpen = true
            onProgramRequested: root.updateOpen = true
            onDeckGroupsRequested: if (deckLoader.item) deckLoader.item.openGroups()
        }
    }
    Component {
        id: desktopPage
        LibraryDesktop {
            restoreKey: root.lastKey
            onCurrentKeyChanged: if (ready && currentKey !== "") root.lastKey = currentKey
            onSettingsRequested: (section) => { root.settingsSection = section; root.settingsOpen = true }
            onOpened: (game) => { root.details = game; AppState.openGame(game.gameId) }
        }
    }
    Component {
        id: tabletPage
        LibraryTablet {
            restoreKey: root.lastKey
            onCurrentKeyChanged: if (ready && currentKey !== "") root.lastKey = currentKey
            onSettingsRequested: { root.settingsSection = ""; root.settingsOpen = true }
            onQueueRequested: root.queueOpen = true
            onExitRequested: root.exitOpen = true
            onOpened: (game, option) => { root.detailsOption = option; root.details = game; AppState.openGame(game.gameId) }
        }
    }
    Component {
        id: tvPage
        LibraryTv {
            restoreKey: root.lastKey
            onCurrentKeyChanged: if (ready && currentKey !== "") root.lastKey = currentKey
            onSettingsRequested: (section) => { root.settingsSection = section; root.settingsOpen = true }
            onPlatformsRequested: AppState.navigation.back()
            onOpened: (game) => { root.details = game; AppState.openGame(game.gameId) }
        }
    }
    Component {
        id: platformsPage
        PlatformsTv {
            onExitRequested: root.exitOpen = true
            onChosen: (key) => {
                if (key !== AppState.library.filter)
                    root.lastKey = ""
                AppState.navigation.choose(AppState.navigation.rowOf(key))
            }
        }
    }
    Component {
        id: detailsPage
        GameDetails {
            game: root.details
            view: AppState.game
            Component.onCompleted: if (root.detailsOption !== "") { var o = root.detailsOption; root.detailsOption = ""; Qt.callLater(runOption, o) }
            jobActive: AppState.jobActive && !AppState.jobBackground
                       && (AppState.jobGame === "" || AppState.jobGame === root.details.gameId)
            onClosed: root.details = null
            onInstall: (languages, withExtras, extrasSkipped, dlcs) => AppState.install(game.gameId, languages, withExtras, extrasSkipped, dlcs)
            onAdopt: AppState.adopt(game.gameId)
            onInstallExtras: (skipped) => AppState.installExtras(game.gameId, skipped)
            onChooseExtras: (skipped) => AppState.chooseExtras(game.gameId, skipped)
            onChooseDlcs: (dlcs) => AppState.chooseDlcs(game.gameId, dlcs)
            onChooseTask: (key) => AppState.chooseTask(game.gameId, key)
            onChooseVersion: (key) => AppState.chooseVersion(game.gameId, key)
            onChooseEmulator: (key) => AppState.chooseEmulator(game.gameId, key)
            onRepair: AppState.repair(game.gameId)
            onUpdate: AppState.update(game.gameId)
            onPlay: AppState.play(game.gameId)
            onRetry: AppState.openGame(game.gameId)
            onRemove: (removeGame, extrasRemove) => AppState.remove(game.gameId, removeGame, extrasRemove)
            onCancel: AppState.cancelJob()
            onChooseArt: (kind, animated, ref) => AppState.chooseArt(game.gameId, kind, animated, ref)
            // Nowa okładka po wyborze: wiersz gry jest kopią z chwili otwarcia.
            Connections {
                target: AppState.library
                function onModelReset() { renew() }
                function onDataChanged() { renew() }
                function renew() {
                    var row = root.details ? AppState.library.rowOf(root.details.gameId) : -1
                    var game = row >= 0 ? AppState.library.get(row) : null
                    if (game && JSON.stringify(game) !== JSON.stringify(root.details)) root.details = game
                }
            }
        }
    }
}
