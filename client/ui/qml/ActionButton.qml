import QtQuick

// Przycisk akcji (GRAJ, ZAINSTALUJ…): główny na Świetliku, drugorzędny na Mchu (kontrast z brand-guidelines §2).
// Fokus = obrys Mgły i lekkie powiększenie; Enter / A wywołuje `activated`.
Rectangle {
    id: button

    property string text
    property bool primary: true
    property real size: 24
    signal activated()

    width: label.implicitWidth + size * 2.4
    height: label.implicitHeight + size * 1.1
    radius: size * 0.4
    color: primary ? Theme.primary : Theme.secondary
    border.color: activeFocus ? Theme.text : "transparent"
    border.width: Math.max(3, size * 0.15)
    scale: activeFocus ? 1.05 : 1
    Behavior on scale { NumberAnimation { duration: 120 } }
    activeFocusOnTab: true

    Keys.onPressed: (event) => {
        if (Input.action(event) === "accept") {
            button.activated()
            event.accepted = true
        }
    }

    Text {
        id: label
        anchors.centerIn: parent
        text: button.text
        color: Theme.primaryInk
        font.family: Theme.displayFont
        font.pixelSize: button.size
        textFormat: Text.PlainText
    }

    MouseArea {
        anchors.fill: parent
        enabled: !AppState.tv
        onClicked: { button.forceActiveFocus(); button.activated() }
    }
}
