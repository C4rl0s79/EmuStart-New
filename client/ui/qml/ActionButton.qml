import QtQuick

// Przycisk akcji (GRAJ, ZAINSTALUJ…): główny na Świetliku, drugorzędny na Mchu (kontrast z brand-guidelines §2).
// Fokus = obrys Mgły i lekkie powiększenie; Enter / A wywołuje `activated`. Jedyny przycisk klienta i panelu
// (es-admin); rzędy przycisków tylko w `ButtonRow` (zawija, nic nie jest ucinane).
Rectangle {
    id: button

    property string text
    property bool primary: true
    property real size: 24
    property bool alignLeft: false  // pozycja listy (okno wyboru): tekst od lewej
    property bool marked: false     // zaznaczenie z nawigacji rodzica (tabela, pasek akcji), gdy fokus ma rodzic
    signal activated()

    implicitWidth: Math.ceil(label.implicitWidth + size * 2.4) + 2
    implicitHeight: label.implicitHeight + size * 1.1
    radius: size * 0.4
    color: primary ? Theme.primary : Theme.secondary
    border.color: activeFocus || marked ? Theme.text : "transparent"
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
        x: button.alignLeft ? button.size * 1.2 : (button.width - width) / 2
        y: (button.height - height) / 2
        width: Math.min(implicitWidth, button.width - button.size * 2.4)
        elide: Text.ElideRight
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
