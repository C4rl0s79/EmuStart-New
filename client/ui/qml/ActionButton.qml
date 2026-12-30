import QtQuick

// Przycisk akcji (GRAJ, ZAINSTALUJ…): główny na Liściu, drugorzędny na Wrzosie (kontrast z brand-guidelines §2).
// Fokus = ramka na zewnątrz i lekkie powiększenie; Enter / A wywołuje `activated`. Jedyny przycisk klienta i panelu
// (es-admin); rzędy przycisków tylko w `ButtonRow` (zawija, nic nie jest ucinane).
Rectangle {
    id: button

    property string text
    property bool primary: true
    property bool danger: false     // usuwa albo odbiera dostęp: ciemne tło i czerwona ramka, zamiast koloru `primary`
    property bool quiet: false      // opcja na pasku: ciemne tło, żeby nie zagłuszała treści
    property real size: 24
    property bool alignLeft: false  // pozycja listy (okno wyboru): tekst od lewej
    property bool marked: false     // zaznaczenie z nawigacji rodzica (tabela, pasek akcji), gdy fokus ma rodzic
    property bool takesFocus: true  // przycisk ekranowy pada nie zabiera zaznaczenia temu, czym steruje
    property string icon: ""        // kafelek dotykowy: ikona nad nazwą
    property bool iconFilled: false
    signal activated()

    implicitWidth: icon !== "" ? Math.max(70, Math.ceil(label.implicitWidth + size)) : Math.ceil(label.implicitWidth + size * 1.4) + 2
    implicitHeight: icon !== "" ? 64 : Math.max(AppState.tv && AppState.pointer ? 44 : 0, Math.ceil(label.implicitHeight + size * 0.6))
    radius: size * 0.3
    opacity: press.pressed && Theme.finger ? 0.75 : 1  // palec nie widzi najechania, tylko naciśnięcie
    color: danger ? Theme.background : primary ? Theme.primary : quiet ? Theme.surfaceRaised : Theme.secondary
    border.color: Theme.warning
    border.width: danger ? 2 : 0
    scale: activeFocus && !Theme.finger ? 1.05 : 1
    Behavior on scale { NumberAnimation { duration: 120 } }
    activeFocusOnTab: true
    Keys.onTabPressed: (event) => Input.tab(button, event, true)
    Keys.onBacktabPressed: (event) => Input.tab(button, event, false)
    Accessible.role: Accessible.Button
    Accessible.name: text
    Accessible.focusable: true
    Accessible.onPressAction: button.activated()

    Keys.onPressed: (event) => {
        if (Input.action(event) === "accept") {
            button.activated()
            event.accepted = true
        }
    }

    Text {
        id: label
        x: button.alignLeft ? button.size * 0.7 : (button.width - width) / 2
        y: button.icon !== "" ? button.height - height - 8 : (button.height - height) / 2
        width: Math.min(implicitWidth, button.width - button.size * (button.icon !== "" ? 0.6 : 1.4))
        elide: Text.ElideRight
        text: button.text
        color: button.primary && !button.danger ? Theme.primaryInk : Theme.text
        // Bungee tylko na głównej akcji: jest szeroki i na wszystkich przyciskach zabierał miejsce (§3).
        readonly property bool loud: button.primary && !button.quiet && !button.danger
        font.family: loud ? Theme.displayFont : Theme.bodyFont
        font.weight: loud ? Font.Normal : Font.DemiBold
        font.pixelSize: Math.max(13, button.size * (loud ? 0.9 : 0.95))
        textFormat: Text.PlainText
    }

    Loader {
        active: button.icon !== ""
        x: (button.width - width) / 2
        y: 9
        sourceComponent: TouchIcon { width: 22; height: 22; name: button.icon; color: label.color; filled: button.iconFilled }
    }
    Rectangle {  // odstęp od przycisku: pomarańczowy wprost na zielonym miałby kontrast 1,3:1
        objectName: "focusFrame"
        visible: (button.activeFocus || button.marked) && !Theme.finger
        anchors.fill: parent
        anchors.margins: -2 * border.width
        radius: button.radius + 2 * border.width
        color: "transparent"
        border.color: Theme.focusRing
        border.width: Math.max(2, button.size * 0.12)
    }

    MouseArea {
        id: press
        anchors.fill: parent
        enabled: AppState.pointer
        onClicked: { if (button.takesFocus) button.forceActiveFocus(); button.activated() }
    }
}
