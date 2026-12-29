import QtQuick
import EmuStart

// Adres i port serwera (7-15): wybór z adresów tego komputera. Zmiana wymaga potwierdzenia. Zwinięty to jeden
// wiersz, żeby nie zabierał miejsca tabeli ustawień.
Column {
    id: panel
    spacing: 10

    readonly property var now: AdminState.listen
    property bool open: false
    property string picked
    readonly property int portNumber: /^[0-9]{1,5}$/.test(port.text) ? parseInt(port.text) : 0
    readonly property bool changed: !!now.address && portNumber > 0 && portNumber < 65536
                                    && (picked !== now.address || portNumber !== now.port)

    function reset() {
        picked = now.address || ""
        port.text = now.port ? String(now.port) : ""
    }
    onOpenChanged: reset()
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
        visible: panel.open
        width: parent.width
        Repeater {
            model: panel.now.addresses || []
            ActionButton {
                required property string modelData
                objectName: "listen_" + modelData
                text: modelData === "127.0.0.1" ? "TYLKO TEN KOMPUTER" : modelData
                size: 13
                primary: modelData === panel.picked
                onActivated: panel.picked = modelData
            }
        }
    }
    FormField {
        id: port
        objectName: "listenPort"
        visible: panel.open
        width: 160
        size: 14
        label: "Port"
    }
    ActionButton {
        objectName: "listenSave"
        visible: panel.open && panel.changed
        text: "ZAPISZ ADRES"
        size: 13
        onActivated: {
            var address = panel.picked, number = panel.portNumber  // zwinięcie przywraca pola
            Window.window.ask({title: "Zmienić adres serwera?", button: "ZMIEŃ ADRES",
                note: "Urządzenia połączone wcześniej znają stary adres i trzeba je połączyć ponownie. Trwające pobierania zostaną przerwane.",
                run: function () { panel.open = false; AdminState.saveListen(address, number) }})
        }
    }
}
