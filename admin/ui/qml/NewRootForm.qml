import QtQuick
import QtQuick.Dialogs
import EmuStart

// Nowy korzeń biblioteki: rodzaj (GOG albo ROM-y) i ścieżka na dysku serwera. Reguły ścieżki sprawdza serwer.
ButtonRow {
    id: form
    spacing: 12
    property string kind: "roms"
    property int rootsBefore: -1  // liczba korzeni przy DODAJ; pole czyszczone, gdy lista urośnie

    function submit() {
        if (path.text.length > 0) {
            form.rootsBefore = AdminState.roots.length
            AdminState.addRoot(form.kind, path.text)
        }
    }

    // Udane dodanie = lista korzeni urosła; przy błędzie ścieżka zostaje do poprawy.
    Connections {
        target: AdminState
        function onRootsChanged() {
            if (form.rootsBefore >= 0 && AdminState.roots.length > form.rootsBefore) {
                path.text = ""
                form.rootsBefore = -1
            }
        }
    }

    Text {
        height: 40; verticalAlignment: Text.AlignVCenter
        text: "Rodzaj:"; color: Theme.textMuted; font.family: Theme.bodyFont; font.pixelSize: 15
    }
    // Dwa przyciski wyboru: zaznaczony wypełniony kolorem i z ●.
    Repeater {
        model: [{key: "roms", label: "ROM-y"}, {key: "gog", label: "GOG"}]
        ActionButton {
            required property var modelData
            readonly property bool selected: form.kind === modelData.key
            objectName: "rootKind_" + modelData.key
            primary: selected
            text: (selected ? "● " : "○ ") + modelData.label
            size: 13
            onActivated: form.kind = modelData.key
        }
    }
    Rectangle {
        width: 440; height: 40; radius: 6; color: Theme.surface
        border.color: path.activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
        TextInput {
            id: path
            objectName: "rootPath"
            anchors.fill: parent; anchors.margins: 10
            verticalAlignment: TextInput.AlignVCenter
            clip: true
            color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
            activeFocusOnTab: true
            Keys.onReturnPressed: form.submit()
            Text { visible: parent.text.length === 0; text: "Ścieżka na dysku serwera, np. D:\\ROMS"; color: Theme.textMuted; font: parent.font }
        }
    }
    // Panel działa na komputerze serwera (pipe lokalny), więc folder wybrany tutaj leży na dysku serwera.
    FolderDialog {
        id: picker
        title: "Wybierz katalog biblioteki"
        onAccepted: path.text = decodeURIComponent(selectedFolder.toString().replace(/^file:\/{2,3}/, "")).replace(/\//g, "\\")
    }
    ActionButton {
        objectName: "pickRoot"
        text: "WYBIERZ…"; primary: false; size: 13
        onActivated: picker.open()
    }
    ActionButton {
        objectName: "addRoot"
        text: "DODAJ"; size: 13
        onActivated: form.submit()
    }
}
