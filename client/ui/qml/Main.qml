import QtQuick

// Okno klienta: jedno drzewo widoków, dwa profile (SPECIFICATION §11). Rejestracja, biblioteka na pulpicie albo
// w TV, szczegóły jako osobny ekran; powrót przywraca fokus na tę samą grę.
Window {
    id: root

    property var details: null
    property var lastGameId: null
    property bool settingsOpen: false
    property bool exitOpen: false
    property bool platformsOpen: false
    // Tylko w programie (client/main): w testach okno nie zajmuje ekranu.
    property bool manageFullscreen: false
    property bool fullscreen: AppState.tv
    property int windowedVisibility: Window.Windowed

    width: 1280
    height: 720
    visible: true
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
        function onTvChanged() { root.fullscreen = AppState.tv }
    }
    Shortcut { sequence: "F11"; onActivated: root.fullscreen = !root.fullscreen }

    Loader {
        id: screen
        objectName: "screen"
        anchors.fill: parent
        focus: true
        enabled: !approval.visible && !root.exitOpen
        sourceComponent: AppState.phase === "loading" ? loadingPage
                       : AppState.phase === "enroll" ? enrollPage
                       : root.settingsOpen ? settingsPage
                       : root.details !== null ? detailsPage
                       : !AppState.tv ? desktopPage
                       : root.platformsOpen ? platformsPage : tvPage
        // Start / F10 z biblioteki otwiera ustawienia (klawisz, którego ekran nie obsłużył).
        Keys.onPressed: (event) => {
            if (Input.action(event) === "menu" && root.details === null && AppState.phase !== "enroll") {
                root.settingsOpen = true
                event.accepted = true
            }
        }
    }

    Loader {
        id: exitDialog
        objectName: "exitDialog"
        anchors.fill: parent
        active: root.exitOpen
        sourceComponent: OptionsDialog {
            size: AppState.tv ? 28 * root.height / 1080 : 18
            title: "Wyjść z EmuStart?"
            note: AppState.jobActive ? "Trwające zadanie zostanie przerwane. Pobieranie gry można potem wznowić." : ""
            allowEmpty: true
            confirmText: "WYJDŹ"
            onConfirmed: Qt.quit()
            onCanceled: root.exitOpen = false
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
        onActiveChanged: if (!active) screen.forceActiveFocus()
    }

    // Nad wszystkim: zgłoszenia nowych urządzeń dla konta admin.
    DeviceApproval {
        id: approval
        objectName: "approval"
        anchors.fill: parent
        z: 10
        onVisibleChanged: if (!visible) screen.forceActiveFocus()
    }

    Component {
        id: loadingPage
        Text {
            text: "ŁĄCZĘ Z SERWEREM…"
            color: Theme.primary
            font.family: Theme.displayFont
            font.pixelSize: 32
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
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
            onClosed: root.settingsOpen = false
            onExitRequested: root.exitOpen = true
        }
    }
    Component {
        id: desktopPage
        LibraryDesktop {
            restoreGameId: root.lastGameId
            onSettingsRequested: root.settingsOpen = true
            onOpened: (game) => { root.lastGameId = game.gameId; root.details = game; AppState.openGame(game.gameId) }
        }
    }
    Component {
        id: tvPage
        LibraryTv {
            restoreGameId: root.lastGameId
            onPlatformsRequested: root.platformsOpen = true
            onOpened: (game) => { root.lastGameId = game.gameId; root.details = game; AppState.openGame(game.gameId) }
        }
    }
    Component {
        id: platformsPage
        PlatformsTv {
            onExitRequested: root.exitOpen = true
            onChosen: (key) => {
                if (key !== AppState.library.filter)
                    root.lastGameId = null
                AppState.library.filter = key
                root.platformsOpen = false
            }
        }
    }
    Component {
        id: detailsPage
        GameDetails {
            game: root.details
            view: AppState.game
            jobActive: AppState.jobActive && !AppState.jobBackground
            onClosed: root.details = null
            onInstall: (languages, withExtras, extrasSkipped, dlcs) => AppState.install(game.gameId, languages, withExtras, extrasSkipped, dlcs)
            onAdopt: AppState.adopt(game.gameId)
            onInstallExtras: (skipped) => AppState.installExtras(game.gameId, skipped)
            onChooseExtras: (skipped) => AppState.chooseExtras(game.gameId, skipped)
            onChooseDlcs: (dlcs) => AppState.chooseDlcs(game.gameId, dlcs)
            onChooseTask: (key) => AppState.chooseTask(game.gameId, key)
            onRepair: AppState.repair(game.gameId)
            onPlay: AppState.play(game.gameId)
            onRemove: (removeGame, extrasRemove) => AppState.remove(game.gameId, removeGame, extrasRemove)
            onCancel: AppState.cancelJob()
            onChooseArt: (kind, animated, ref) => AppState.chooseArt(game.gameId, kind, animated, ref)
            // Nowa okładka po wyborze: wiersz gry jest kopią z chwili otwarcia.
            Connections {
                target: AppState.library
                function onModelReset() {
                    var row = root.details ? AppState.library.rowOf(root.details.gameId) : -1
                    if (row >= 0) root.details = AppState.library.get(row)
                }
            }
        }
    }
}
