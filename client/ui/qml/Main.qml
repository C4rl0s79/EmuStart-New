import QtQuick

// Okno klienta: jedno drzewo widoków, dwa profile (SPECIFICATION §11). Rejestracja, biblioteka na pulpicie albo
// w TV, szczegóły jako osobny ekran; powrót przywraca fokus na tę samą grę.
Window {
    id: root

    property var details: null
    property var lastGameId: null
    property bool settingsOpen: false

    width: 1280
    height: 720
    visible: true
    title: "EmuStart"
    color: Theme.background

    Loader {
        id: screen
        objectName: "screen"
        anchors.fill: parent
        focus: true
        enabled: !approval.visible
        sourceComponent: AppState.phase === "loading" ? loadingPage
                       : AppState.phase === "enroll" ? enrollPage
                       : root.settingsOpen ? settingsPage
                       : root.details !== null ? detailsPage
                       : (AppState.tv ? tvPage : desktopPage)
        // Start / F10 z biblioteki otwiera ustawienia (klawisz, którego ekran nie obsłużył).
        Keys.onPressed: (event) => {
            if (Input.action(event) === "menu" && root.details === null && AppState.phase !== "enroll") {
                root.settingsOpen = true
                event.accepted = true
            }
        }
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
        SettingsScreen { onClosed: root.settingsOpen = false }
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
            onOpened: (game) => { root.lastGameId = game.gameId; root.details = game; AppState.openGame(game.gameId) }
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
            onInstallExtras: (skipped) => AppState.installExtras(game.gameId, skipped)
            onChooseExtras: (skipped) => AppState.chooseExtras(game.gameId, skipped)
            onChooseDlcs: (dlcs) => AppState.chooseDlcs(game.gameId, dlcs)
            onChooseTask: (key) => AppState.chooseTask(game.gameId, key)
            onRepair: AppState.repair(game.gameId)
            onPlay: AppState.play(game.gameId)
            onRemove: (removeGame, extrasRemove) => AppState.remove(game.gameId, removeGame, extrasRemove)
            onCancel: AppState.cancelJob()
        }
    }
}
