import QtQuick

// PIN gracza (6d-1): 4–8 cyfr z klawiatury albo z klawiatury ekranowej na padzie. B wraca.
FocusScope {
    id: page
    readonly property bool tabFence: true  // Input.tab

    property real size: 18
    property string title
    property string note
    property string message        // błąd z rdzenia, np. zły PIN
    property string confirmText: "DALEJ"
    property bool creating: false  // ustawianie nowego: sprawdza długość
    signal entered(string pin)
    property bool canForget: false
    signal canceled()
    signal forgotten()

    readonly property bool valid: /^[0-9]{4,8}$/.test(pin.text)
    readonly property var order: canForget ? [pin, ok, back, forgot] : [pin, ok, back]
    function send() {
        if (!valid) { hint.text = "PIN to 4–8 cyfr."; return }
        var typed = pin.text
        pin.text = ""
        hint.text = Qt.binding(function () { return page.message })
        page.entered(typed)
    }
    Component.onCompleted: Qt.callLater(function () { pin.forceActiveFocus() })

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        var i = order.indexOf(Input.focused(order))
        switch (a) {
        case "down": case "right": order[Math.min(order.length - 1, i + 1)].forceActiveFocus(); break
        case "up": case "left": order[Math.max(0, i - 1)].forceActiveFocus(); break
        case "accept": if (order[i] === pin) send(); break
        case "back": page.canceled(); break
        default: return
        }
        event.accepted = true
    }

    Rectangle { anchors.fill: parent; color: Theme.background }
    MouseArea { anchors.fill: parent }
    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width * 0.8, 32 * page.size)
        spacing: page.size
        Text {
            width: parent.width
            elide: Text.ElideRight
            text: page.title
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: page.size * 1.6
            textFormat: Text.PlainText
        }
        Text {
            width: parent.width
            visible: text !== ""
            wrapMode: Text.WordWrap
            text: page.note
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
        FormField { id: pin; objectName: "pinField"; width: parent.width; size: page.size; label: "PIN"; password: true }
        ButtonRow {
            width: parent.width
            spacing: page.size
            ActionButton { id: ok; objectName: "pinOk"; text: page.confirmText; size: page.size; onActivated: page.send() }
            ActionButton { id: back; objectName: "pinBack"; primary: false; text: "WRÓĆ"; size: page.size; onActivated: page.canceled() }
            ActionButton { id: forgot; objectName: "pinForgot"; visible: page.canForget; primary: false; text: "NIE PAMIĘTAM PIN-U"; size: page.size; onActivated: page.forgotten() }
        }
        Text {
            id: hint
            objectName: "pinMessage"
            width: parent.width
            wrapMode: Text.WordWrap
            text: page.message
            color: Theme.warning
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
    }
}
