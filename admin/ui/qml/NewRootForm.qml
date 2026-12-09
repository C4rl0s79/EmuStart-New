import QtQuick
import EmuStart

// Nowy korzeń biblioteki: rodzaj (GOG albo ROM-y) i ścieżka na dysku serwera. Reguły ścieżki sprawdza serwer.
Row {
    id: form
    spacing: 12
    height: 44
    property string kind: "roms"

    function submit() {
        if (path.text.length > 0)
            AdminState.addRoot(form.kind, path.text)
    }

    Rectangle {
        id: kindButton
        objectName: "rootKind"
        width: kindLabel.implicitWidth + 24; height: 40; radius: 6; color: Theme.surface
        border.color: activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
        activeFocusOnTab: true
        Keys.onSpacePressed: form.kind = form.kind === "roms" ? "gog" : "roms"
        Text { id: kindLabel; anchors.centerIn: parent; text: form.kind === "gog" ? "GOG" : "ROM-y"; color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15; textFormat: Text.PlainText }
        MouseArea { anchors.fill: parent; onClicked: form.kind = form.kind === "roms" ? "gog" : "roms" }
    }
    Rectangle {
        width: 520; height: 40; radius: 6; color: Theme.surface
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
