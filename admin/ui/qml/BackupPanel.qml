import QtQuick
import QtQuick.Dialogs
import EmuStart

// Kopie zapasowe bazy serwera (6b-17): stan, folder i kopia na żądanie.
Column {
    id: panel
    spacing: 10
    readonly property var info: AdminState.backupInfo
    readonly property bool hasFolder: !!info.folder

    // Folder na dysku serwera; ścieżkę sprawdza serwer.
    FolderDialog {
        id: picker
        title: "Wybierz folder na kopie zapasowe"
        onAccepted: AdminState.setBackupFolder(
            decodeURIComponent(selectedFolder.toString().replace(/^file:\/{2,3}/, "")).replace(/\//g, "\\"))
    }
    Timer {
        interval: 3000
        repeat: true
        running: panel.visible && panel.info.running === true
        onTriggered: AdminState.showSection("backup")
    }

    Text {
        objectName: "backupStatus"
        width: parent.width
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        color: panel.info.error ? Theme.text : Theme.textMuted
        font.family: Theme.bodyFont; font.pixelSize: 15
        text: panel.info.running ? "Robię kopię bazy. Serwer działa normalnie."
              : panel.info.error ? "UWAGA: " + panel.info.error
              : AdminState.backup.length > 0 ? "Ostatnia kopia: " + AdminState.backup[0].when + ". Następne powstają same, raz na dobę."
              : "Nie ma jeszcze kopii. Pierwsza powstanie sama kilka minut po starcie serwera."
    }
    Text {
        objectName: "backupFolder"
        width: parent.width
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        color: Theme.text
        font.family: Theme.bodyFont; font.pixelSize: 15
        text: panel.hasFolder
              ? "Folder: " + panel.info.folder + ". Zostaje 7 ostatnich kopii."
              : "Kopie są tylko na dysku serwera. Wybierz folder na innym dysku albo synchronizowany z chmurą."
    }
    Text {
        width: parent.width
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        color: Theme.textMuted
        font.family: Theme.bodyFont; font.pixelSize: 15
        objectName: "backupContent"
        text: (panel.hasFolder
               ? "W kopii są konta, biblioteka i zapisy gier. Zapisy leżą w podfolderze „zapisy-…”: po awarii skopiuj jego zawartość do folderu „saves” w danych serwera."
               : "W kopii są konta i biblioteka. Zapisy gier trafią do kopii dopiero po wybraniu folderu.")
              + " Nie ma w niej gier ani haseł do GOG i Google. Nie udostępniaj jej innym."
    }
    ButtonRow {
        width: parent.width
        spacing: 8
        ActionButton {
            objectName: "backupPick"
            text: "WYBIERZ FOLDER NA KOPIE…"; size: 13
            primary: !panel.hasFolder
            onActivated: picker.open()
        }
        ActionButton {
            objectName: "backupRun"
            visible: panel.info.running !== true
            text: "ZRÓB KOPIĘ TERAZ"; size: 13
            primary: panel.hasFolder
            onActivated: AdminState.runBackup()
        }
    }
}
