import QtQuick

// Górny pasek telefonu i tabletu: wstecz, gdzie jestem, a po prawej zawsze te same przyciski w tych samych miejscach.
// Przycisk robi to samo co guzik pada o tej nazwie, więc ekran obsługuje jedno wejście.
Item {
    id: bar
    property string title
    property string note: ""
    property var buttons: []   // [{button, icon, label, badge}]
    property bool elsewhere: false  // ekran pokazuje tytuł niżej, gdy tu się nie mieści
    property string backIcon: "back"
    property string backLabel: "Wstecz"
    readonly property bool cramped: name.implicitWidth > name.room
    height: 64
    signal pressed(string icon)  // przycisk bez odpowiednika na padzie

    component IconButton: Rectangle {
        id: key
        property string button
        property string icon
        property string label
        property int badge: 0
        objectName: "bar_" + icon
        width: 48; height: 48
        radius: 12
        color: area.pressed ? Theme.surfaceRaised : Qt.rgba(Theme.surface.r, Theme.surface.g, Theme.surface.b, 0.87)
        Accessible.role: Accessible.Button
        Accessible.name: label + (badge > 0 ? " (" + badge + ")" : "")
        Accessible.onPressAction: act()
        function act() { if (button !== "") Input.press(button); else pressed() }
        signal pressed()
        TouchIcon { anchors.centerIn: parent; name: key.icon }
        Rectangle {
            visible: key.badge > 0
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 3
            width: Math.max(height, count.implicitWidth + 10)
            height: 18
            radius: 9
            color: Theme.accentPixel
            Text {
                id: count
                anchors.centerIn: parent
                text: key.badge
                color: Theme.background
                font.family: Theme.bodyFont
                font.pixelSize: 12
                font.bold: true
                textFormat: Text.PlainText
            }
        }
        MouseArea { id: area; anchors.fill: parent; onClicked: key.act() }
    }

    IconButton { id: back; x: 20; anchors.verticalCenter: parent.verticalCenter; button: "B"; icon: bar.backIcon; label: bar.backLabel }
    Text {
        id: name
        visible: !bar.cramped || !bar.elsewhere
        objectName: "barTitle"
        anchors.left: back.right
        anchors.leftMargin: 16
        anchors.verticalCenter: parent.verticalCenter
        // Karta postępu (Main.qml) stoi między tytułem a przyciskami.
        readonly property real room: Math.max(0, right.x - x - 12 - (AppState.jobActive && bar.width >= 600 ? bar.width * 0.33 : 0))
        width: Math.min(implicitWidth, room)
        elide: Text.ElideRight
        text: bar.title.toUpperCase()
        color: Theme.text
        font.family: Theme.displayFont
        font.pixelSize: 22
        textFormat: Text.PlainText
    }
    Text {
        objectName: "barNote"
        anchors.left: name.right
        anchors.leftMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        width: Math.max(0, name.room - name.width - 12)
        visible: width >= Math.min(implicitWidth, 80)  // sam wielokropek nic nie mówi
        elide: Text.ElideRight
        text: bar.note
        color: Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: 16
        textFormat: Text.PlainText
    }
    Row {
        id: right
        anchors.right: parent.right
        anchors.rightMargin: 20
        height: parent.height
        spacing: 8
        Repeater {
            model: bar.buttons
            IconButton {
                required property var modelData
                button: modelData.button
                icon: modelData.icon
                label: modelData.label
                badge: modelData.badge || 0
                anchors.verticalCenter: parent.verticalCenter
                onPressed: bar.pressed(icon)
            }
        }
    }
}
