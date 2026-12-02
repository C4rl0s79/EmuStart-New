import QtQuick
import EmuStart

// Nowe konto: login, hasło (maskowane, nie trafia do logów ani komunikatów), rola. Walidację robi serwer.
Row {
    id: form
    spacing: 12
    height: 44

    function submit() {
        AdminState.createUser(login.text, password.text, admin.checked)
        password.text = ""
    }

    Rectangle {
        width: 200; height: 40; radius: 6; color: Theme.surface
        border.color: login.activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
        TextInput {
            id: login
            objectName: "newLogin"
            anchors.fill: parent; anchors.margins: 10
            verticalAlignment: TextInput.AlignVCenter
            color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
            activeFocusOnTab: true
            Text { visible: parent.text.length === 0; text: "Nowy login"; color: Theme.textMuted; font: parent.font }
        }
    }
    Rectangle {
        width: 240; height: 40; radius: 6; color: Theme.surface
        border.color: password.activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
        TextInput {
            id: password
            objectName: "newPassword"
            anchors.fill: parent; anchors.margins: 10
            verticalAlignment: TextInput.AlignVCenter
            echoMode: TextInput.Password
            color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
            activeFocusOnTab: true
            Keys.onReturnPressed: form.submit()
            Text { visible: parent.text.length === 0; text: "Hasło (min. 12 znaków)"; color: Theme.textMuted; font: parent.font }
        }
    }
    Rectangle {
        id: admin
        property bool checked: false
        width: adminLabel.implicitWidth + 24; height: 40; radius: 6
        color: checked ? Theme.secondary : Theme.surface
        border.color: activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
        activeFocusOnTab: true
        Keys.onSpacePressed: checked = !checked
        Text { id: adminLabel; anchors.centerIn: parent; text: (admin.checked ? "☑ " : "☐ ") + "administrator"; color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15; textFormat: Text.PlainText }
        MouseArea { anchors.fill: parent; onClicked: admin.checked = !admin.checked }
    }
    Rectangle {
        objectName: "createUser"
        width: addLabel.implicitWidth + 24; height: 40; radius: 6; color: Theme.primary
        border.color: activeFocus ? Theme.text : "transparent"; border.width: 2
        activeFocusOnTab: true
        Keys.onReturnPressed: form.submit()
        Text { id: addLabel; anchors.centerIn: parent; text: "DODAJ KONTO"; color: Theme.primaryInk; font.family: Theme.displayFont; font.pixelSize: 13 }
        MouseArea { anchors.fill: parent; onClicked: form.submit() }
    }
}
