import QtQuick

// Okno klienta: jedno drzewo widoków, dwa profile (SPECIFICATION §11). Biblioteka na pulpicie albo w TV, szczegóły
// jako osobny ekran; powrót przywraca fokus na tę samą grę.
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
        sourceComponent: root.details !== null ? detailsPage : (AppState.tv ? tvPage : desktopPage)
    }

    Component {
        id: desktopPage
        LibraryDesktop {
            restoreGameId: root.lastGameId
            onOpened: (game) => { root.lastGameId = game.gameId; root.details = game }
        }
    }
    Component {
        id: tvPage
        LibraryTv {
            restoreGameId: root.lastGameId
            onOpened: (game) => { root.lastGameId = game.gameId; root.details = game }
        }
    }
    Component {
        id: detailsPage
        GameDetails {
            game: root.details
            onClosed: root.details = null
        }
    }
}
