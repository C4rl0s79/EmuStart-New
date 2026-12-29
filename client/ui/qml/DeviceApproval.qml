import QtQuick

// Nakładka zatwierdzania nowego urządzenia (konto admin, ARCHITECTURE §6.8 pkt 3): pierwsze zgłoszenie z listy,
// ZEZWÓL / ODRZUĆ. Fokus uwięziony w nakładce, dopóki są zgłoszenia; lewo/prawo między przyciskami.
FocusScope {
    id: overlay
    readonly property bool tabFence: true  // Input.tab

    readonly property var request: AppState.pendingDevices.length > 0 ? AppState.pendingDevices[0] : null
    readonly property real u: AppState.tv ? Theme.tvScale(width, height) : 1
    readonly property real size: AppState.tv ? Theme.tvText * u : 18
    visible: request !== null

    onVisibleChanged: if (visible) allow.forceActiveFocus()
    Component.onCompleted: if (visible) allow.forceActiveFocus()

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
        MouseArea { anchors.fill: parent; enabled: !AppState.tv }  // klik poza oknem nic nie robi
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
                    onActivated: AppState.decideDevice(overlay.request.id, true)
                }
                ActionButton {
                    id: deny
                    objectName: "deny"
                    text: "ODRZUĆ"
                    primary: false
                    size: overlay.size
                    onActivated: AppState.decideDevice(overlay.request.id, false)
                }
            }
        }
    }
}
