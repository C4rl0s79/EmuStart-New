import QtQuick

// Nakładka zatwierdzania nowego urządzenia (konto admin, ARCHITECTURE §6.8 pkt 3): pierwsze zgłoszenie z listy,
// ZEZWÓL / ODRZUĆ. Fokus uwięziony w nakładce, dopóki są zgłoszenia; lewo/prawo między przyciskami.
// Okno pojawia się samo: zaczyna na ODRZUĆ, a klawisz wciśnięty przed chwilą na co innego niczego nie rozstrzyga.
FocusScope {
    id: overlay
    readonly property bool tabFence: true  // Input.tab

    readonly property var request: AppState.pendingDevices.length > 0 ? AppState.pendingDevices[0] : null
    readonly property real u: AppState.tv ? Theme.tvScale(width, height) : 1
    readonly property real size: AppState.tv ? Theme.tvText * u : 18
    readonly property int requestId: request ? request.id : 0
    readonly property alias settling: settle.running
    visible: request !== null && Input.keyboards === 0

    function present() { if (visible) { settle.restart(); deny.forceActiveFocus() } }
    function decide(allowed) { if (!settling) AppState.decideDevice(request.id, allowed) }
    onVisibleChanged: present()
    onRequestIdChanged: present()  // numer, nie obiekt: odświeżenie listy nie przestawia wyboru
    Component.onCompleted: present()
    // Strzałka albo kliknięcie z tej chwili mogły przestawić wybór: decyzja zawsze zaczyna się od ODRZUĆ.
    Timer { id: settle; interval: 800; onTriggered: if (overlay.visible) deny.forceActiveFocus() }

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        if (a === "left") allow.forceActiveFocus()
        else if (a === "right") deny.forceActiveFocus()
        // Pozostałe klawisze nie wychodzą z nakładki.
        event.accepted = a !== "accept"
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.background
        opacity: 0.85
        MouseArea { anchors.fill: parent; enabled: AppState.pointer }  // klik poza oknem nic nie robi
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(parent.width * 0.8, 34 * overlay.size)
        height: box.implicitHeight + overlay.size * 2.4
        radius: 12
        color: Theme.surface
        border.color: Theme.surfaceRaised
        border.width: 2

        Column {
            id: box
            anchors.centerIn: parent
            width: parent.width - overlay.size * 2.4
            spacing: overlay.size
            Text {
                text: "NOWE URZĄDZENIE"
                color: Theme.accentPixel
                font.family: Theme.displayFont
                font.pixelSize: overlay.size * 1.4
                textFormat: Text.PlainText
            }
            Text {
                objectName: "requestText"
                width: parent.width
                wrapMode: Text.WordWrap
                text: overlay.request ? "Konto „" + overlay.request.login + "” chce dodać urządzenie „"
                                        + overlay.request.deviceName + "”." : ""
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: overlay.size
                textFormat: Text.PlainText
            }
            ButtonRow {
                spacing: overlay.size
                ActionButton {
                    id: allow
                    objectName: "allow"
                    text: "ZEZWÓL"
                    size: overlay.size
                    onActivated: overlay.decide(true)
                }
                ActionButton {
                    id: deny
                    objectName: "deny"
                    text: "ODRZUĆ"
                    primary: false
                    size: overlay.size
                    onActivated: overlay.decide(false)
                }
            }
        }
    }
}
