import QtQuick
import EmuStart

// Adres i port serwera (7-15): wybór z adresów tego komputera. Zmiana wymaga drugiego naciśnięcia.
Column {
    id: panel
    spacing: 10

    readonly property var now: AdminState.listen
    property string picked
    property bool confirming: false
    readonly property int portNumber: /^[0-9]{1,5}$/.test(port.text) ? parseInt(port.text) : 0
    readonly property bool changed: !!now.address && portNumber > 0 && portNumber < 65536
                                    && (picked !== now.address || portNumber !== now.port)

    function reset() {
        picked = now.address || ""
        port.text = now.port ? String(now.port) : ""
        confirming = false
    }
    onNowChanged: reset()
    Component.onCompleted: reset()

    Text {
        objectName: "listenNow"
        width: parent.width
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        color: panel.now.localOnly ? Theme.text : Theme.textMuted
        font.family: Theme.bodyFont; font.pixelSize: 15
        text: !panel.now.address ? "" : "Adres serwera: " + panel.now.address + ", port " + panel.now.port
              + (panel.now.localOnly ? ". Działa tylko na tym komputerze: wybierz adres sieciowy, żeby połączyć inne urządzenia." : "")
    }
    ButtonRow {
        width: parent.width
        Repeater {
            model: panel.now.addresses || []
            ActionButton {
                required property string modelData
                objectName: "listen_" + modelData
                text: modelData === "127.0.0.1" ? "TYLKO TEN KOMPUTER" : modelData
                size: 13
                primary: modelData === panel.picked
                onActivated: { panel.picked = modelData; panel.confirming = false }
            }
        }
    }
    FormField {
        id: port
        objectName: "listenPort"
        width: 160
        size: 14
        label: "Port"
        activeFocusOnTab: true
        onTextChanged: panel.confirming = false
    }
    Text {
        objectName: "listenWarning"
        visible: panel.confirming
        width: parent.width
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        color: Theme.text
        font.family: Theme.bodyFont; font.pixelSize: 15
        text: "Urządzenia połączone wcześniej znają stary adres i trzeba je zarejestrować ponownie. Trwające pobierania zostaną przerwane."
    }
    ActionButton {
        objectName: "listenSave"
        visible: panel.changed
        text: panel.confirming ? "POTWIERDŹ ZMIANĘ ADRESU" : "ZMIEŃ ADRES"
        size: 13
        onActivated: {
            if (!panel.confirming) { panel.confirming = true; return }
            panel.confirming = false
            AdminState.saveListen(panel.picked, panel.portNumber)
        }
    }
}
