import QtQuick
import EmuStart

// Przed pierwszą instalacją na telefonie i tablecie: gdzie trafią gry i gdzie są foldery emulatorów (A2-3).
FocusScope {
    id: setup
    property real size: 24
    property string picking: ""
    property var read: (path) => AppState.browseFolders(path)
    signal confirmed()
    signal canceled()

    function row(key, label) {
        var f = AppState.folders[key] || ({})
        return {key: key, label: label, value: f.path ? f.path.replace(/^\/storage\/emulated\/\d+\//, "") : "nie znaleziono", opens: true}
    }

    MoreMenu {
        id: menu
        objectName: "folderSetupMenu"
        anchors.fill: parent
        focus: true
        size: setup.size
        centered: true
        title: "FOLDERY"
        note: "Wybierz wiersz, aby zmienić folder. Brakujące pliki BIOS dopiszą się do folderu RetroArch, Twoje pliki zostaną bez zmian."
        items: [setup.row("dir.roms", "Gdzie instalować gry"), setup.row("dir.retroarch", "RetroArch"), setup.row("dir.ps2", "ArmSX2 (PS2)"),
                {key: "go", label: "Zapisz i zainstaluj grę"}]
        onChosen: (key) => { if (key === "go") setup.confirmed(); else setup.picking = key }
        onClosed: setup.canceled()
    }
    Loader {
        objectName: "folderBrowserLoader"
        anchors.fill: parent
        active: setup.picking !== ""
        sourceComponent: FolderBrowser {
            size: setup.size
            read: setup.read
            start: (AppState.folders[setup.picking] || ({})).path || ""
            onPicked: (path) => { var key = setup.picking; setup.picking = ""; AppState.setSetting(key, path) }
            onClosed: setup.picking = ""
        }
        onLoaded: item.forceActiveFocus()
        onActiveChanged: if (!active) menu.forceActiveFocus()
    }
}
