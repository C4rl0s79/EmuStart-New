import QtQuick

// Pole formularza z etykietą: obrys Jesieni przy fokusie, góra/dół przechodzą między polami (obsługuje rodzic).
FocusScope {
    id: field

    property string label        // pusta = bez podpisu nad polem
    property string placeholder  // podpowiedź w pustym polu
    property alias text: input.text
    property bool password: false
    property real size: 20
    activeFocusOnTab: true  // całe pole; tekst w środku nie, bo Shift+Tab stałby w miejscu
    Keys.onTabPressed: (event) => Input.tab(field, event, true)
    Keys.onBacktabPressed: (event) => Input.tab(field, event, false)

    // A na padzie otwiera klawiaturę ekranową; po „Gotowe” pole dostaje Enter jak z prawdziwej klawiatury.
    property Item keyboard: null
    function openKeyboard() {
        if (keyboard) return
        keyboard = keyboardC.createObject(field.Window.contentItem, {title: caption.text || field.placeholder, text: field.text, password: field.password, size: field.size})
    }
    function closeKeyboard(typed) {
        keyboard.destroy()
        keyboard = null
        input.forceActiveFocus()
        if (typed === undefined) return
        field.text = typed
        if (typed !== "") Qt.callLater(AppState.sendEnter)
    }
    Component.onDestruction: if (keyboard) keyboard.destroy()
    Component {
        id: keyboardC
        ScreenKeyboard {
            objectName: "screenKeyboard"
            anchors.fill: parent
            z: 100
            onDone: (text) => field.closeKeyboard(text)
            onCanceled: field.closeKeyboard()
        }
    }

    implicitWidth: 520
    implicitHeight: box.y + box.height

    Text {
        id: caption
        visible: text !== ""
        text: field.label
        color: Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: field.size * 0.8
        textFormat: Text.PlainText
    }

    Rectangle {
        id: box
        y: caption.visible ? caption.height + 6 : 0
        width: parent.width
        height: field.size * 1.9
        radius: 8
        color: Theme.surface
        border.color: input.activeFocus ? Theme.focusRing : Theme.surfaceRaised
        border.width: 2

        TextInput {
            id: input
            anchors.fill: parent
            anchors.leftMargin: field.size * 0.7
            anchors.rightMargin: field.size * 0.7
            verticalAlignment: TextInput.AlignVCenter
            focus: true
            Accessible.role: Accessible.EditableText
            Accessible.name: field.label || field.placeholder
            Accessible.passwordEdit: field.password
            Keys.onPressed: (event) => {
                event.accepted = !AppState.pointer && event.nativeScanCode === 0 && (event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                if (event.accepted) field.openKeyboard()
            }
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: field.size
            echoMode: field.password ? TextInput.Password : TextInput.Normal
            selectByMouse: AppState.pointer
            clip: true
            readOnly: AppState.touch  // pisze się w polu u góry ekranu, nad klawiaturą systemową
            MouseArea { anchors.fill: parent; enabled: AppState.touch; onClicked: { input.forceActiveFocus(); field.openKeyboard() } }
        }
        Text {
            anchors.fill: input
            visible: input.text === ""
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            text: field.placeholder
            color: Theme.textMuted
            font: input.font
            textFormat: Text.PlainText
        }
    }
}
