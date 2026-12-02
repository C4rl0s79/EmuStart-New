import QtQuick

// Pole formularza z etykietą: obrys Świetlika przy fokusie, góra/dół przechodzą między polami (obsługuje rodzic).
FocusScope {
    id: field

    property string label
    property alias text: input.text
    property bool password: false
    property real size: 20

    implicitWidth: 520
    implicitHeight: caption.implicitHeight + box.height + 6

    Text {
        id: caption
        text: field.label
        color: Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: field.size * 0.8
        textFormat: Text.PlainText
    }

    Rectangle {
        id: box
        anchors.top: caption.bottom
        anchors.topMargin: 6
        width: parent.width
        height: field.size * 2.4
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
            color: Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: field.size
            echoMode: field.password ? TextInput.Password : TextInput.Normal
            selectByMouse: !AppState.tv
            clip: true
        }
    }
}
