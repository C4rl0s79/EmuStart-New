import QtQuick

// Okno klienta: jedno drzewo widoków, dwa profile (SPECIFICATION §11). Rejestracja, biblioteka na pulpicie albo
// w TV, szczegóły jako osobny ekran; powrót przywraca fokus na tę samą grę.
Window {
    id: root

    property var details: null
    property var lastGameId: null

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
        sourceComponent: AppState.phase === "loading" ? loadingPage
                       : AppState.phase === "enroll" ? enrollPage
                       : root.details !== null ? detailsPage
                       : (AppState.tv ? tvPage : desktopPage)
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
        id: desktopPage
        LibraryDesktop {
            restoreGameId: root.lastGameId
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
            jobActive: AppState.jobActive
            onClosed: root.details = null
            onInstall: AppState.install(game.gameId)
            onPlay: AppState.play(game.gameId)
            onUninstall: AppState.uninstall(game.gameId)
            onCancel: AppState.cancelJob()
        }
    }
}
