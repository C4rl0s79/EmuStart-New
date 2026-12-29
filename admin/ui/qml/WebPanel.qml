import QtQuick
import EmuStart

// Strona serwera (6b-16): zaproszenie na adres Google, link do skopiowania, adres powrotu dla Google Cloud.
Column {
    id: panel
    spacing: 10

    function submit() {
        if (email.text.trim().length > 0)
            AdminState.createInvite(email.text, account.text)
    }

    component Field: Rectangle {
        property alias text: input.text
        property alias field: input
        property string hint
        height: 40; radius: 6; color: Theme.surface
        border.color: input.activeFocus ? Theme.focusRing : Theme.surfaceRaised; border.width: 2
        TextInput {
            id: input
            anchors.fill: parent; anchors.margins: 10
            verticalAlignment: TextInput.AlignVCenter
            clip: true
            color: Theme.text; font.family: Theme.bodyFont; font.pixelSize: 15
            activeFocusOnTab: true
            Keys.onReturnPressed: panel.submit()
            Text { textFormat: Text.PlainText; visible: parent.text.length === 0; text: parent.parent.hint; color: Theme.textMuted; font: parent.font }
        }
    }

    Text {
        objectName: "webStatus"
        width: parent.width
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        color: AdminState.webInfo.googleReady ? Theme.textMuted : Theme.text
        font.family: Theme.bodyFont; font.pixelSize: 15
        text: !AdminState.webInfo.redirectUri ? "Strona jest wyłączona: w es-server.json brakuje public.tunnel_host."
              : AdminState.webInfo.googleReady ? "Logowanie Google jest gotowe. Zaproszenie działa 30 dni i jeden raz."
              : "Najpierw wczytaj dane Google w dziale „Ustawienia”, zakładka „Logowanie Google”."
    }
    TextEdit {
        objectName: "webRedirect"
        visible: !!AdminState.webInfo.redirectUri
        width: parent.width
        readOnly: true
        selectByMouse: true
        wrapMode: TextEdit.WrapAnywhere
        textFormat: TextEdit.PlainText
        text: visible ? "Autoryzowany adres przekierowania w Google Cloud: " + AdminState.webInfo.redirectUri : ""
        color: Theme.textMuted
        selectionColor: Theme.primary
        selectedTextColor: Theme.primaryInk
        font.family: Theme.bodyFont; font.pixelSize: 15
    }
    ButtonRow {
        width: parent.width
        spacing: 12
        Field { id: email; width: 280; hint: "Adres Google zapraszanego"; field.objectName: "inviteEmail" }
        Field { id: account; width: 260; hint: "Istniejące konto (puste = nowe)"; field.objectName: "inviteLogin" }
        ActionButton {
            objectName: "createInvite"
            text: "ZAPROŚ"; size: 13
            onActivated: panel.submit()
        }
    }
    TextEdit {
        id: link
        objectName: "inviteLink"
        visible: AdminState.newInvite.url !== undefined
        width: parent.width
        readOnly: true
        selectByMouse: true
        wrapMode: TextEdit.WrapAnywhere
        textFormat: TextEdit.PlainText
        text: visible ? "Wyślij ten link do " + AdminState.newInvite.email + ": " + AdminState.newInvite.url : ""
        color: Theme.text
        selectionColor: Theme.primary
        selectedTextColor: Theme.primaryInk
        font.family: Theme.bodyFont; font.pixelSize: 15
    }
    TextEdit { id: clip; visible: false; text: link.visible ? AdminState.newInvite.url : "" }  // nośnik schowka
    ActionButton {
        id: copyInvite
        objectName: "copyInvite"
        property bool copied: false
        visible: link.visible
        text: copied ? "SKOPIOWANO" : "KOPIUJ LINK"; size: 13
        onActivated: { clip.selectAll(); clip.copy(); copied = true }
        Connections {
            target: AdminState
            function onNewInviteChanged() { copyInvite.copied = false; email.text = ""; account.text = "" }
        }
    }
}
