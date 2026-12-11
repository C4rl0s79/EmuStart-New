import QtQuick
import QtQuick.Dialogs
import EmuStart

// Nowy korzeń biblioteki: rodzaj (GOG albo ROM-y) i ścieżka na dysku serwera. Reguły ścieżki sprawdza serwer.
Row {
    id: form
    spacing: 12
    height: 44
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
        anchors.verticalCenter: parent.verticalCenter
        text: "Rodzaj:"; color: Theme.textMuted; font.family: Theme.bodyFont; font.pixelSize: 15
    }
    // Dwa przyciski wyboru: zaznaczony wypełniony kolorem i z ●.
    Repeater {
        model: [{key: "roms", label: "ROM-y"}, {key: "gog", label: "GOG"}]
        Rectangle {
            required property var modelData
            readonly property bool selected: form.kind === modelData.key
            objectName: "rootKind_" + modelData.key
            width: kindLabel.implicitWidth + 24; height: 40; radius: 6
            color: selected ? Theme.secondary : Theme.surface
            border.color: activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
            activeFocusOnTab: true
            Keys.onSpacePressed: form.kind = modelData.key
            Keys.onReturnPressed: form.kind = modelData.key
            Text { id: kindLabel; anchors.centerIn: parent; text: (parent.selected ? "● " : "○ ") + modelData.label; color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15; textFormat: Text.PlainText }
            MouseArea { anchors.fill: parent; onClicked: form.kind = modelData.key }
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
    Rectangle {
        objectName: "pickRoot"
        width: pickLabel.implicitWidth + 24; height: 40; radius: 6; color: Theme.surface
        border.color: activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
        activeFocusOnTab: true
        Keys.onReturnPressed: picker.open()
        Keys.onSpacePressed: picker.open()
        Text { id: pickLabel; anchors.centerIn: parent; text: "WYBIERZ…"; color: Theme.text; font.family: Theme.displayFont; font.pixelSize: 13 }
        MouseArea { anchors.fill: parent; onClicked: picker.open() }
    }
    Rectangle {
        objectName: "addRoot"
        width: addLabel.implicitWidth + 24; height: 40; radius: 6; color: Theme.primary
        border.color: activeFocus ? Theme.text : "transparent"; border.width: 2
        activeFocusOnTab: true
        Keys.onReturnPressed: form.submit()
        Text { id: addLabel; anchors.centerIn: parent; text: "DODAJ"; color: Theme.primaryInk; font.family: Theme.displayFont; font.pixelSize: 13 }
        MouseArea { anchors.fill: parent; onClicked: form.submit() }
    }
}
