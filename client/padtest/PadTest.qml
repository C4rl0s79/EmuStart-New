import QtQuick

// Kolory z docs/brand-guidelines.md; program stoi sam, więc bez modułu klienta.
Window {
    id: root
    required property var probe
    width: 1000
    height: 760
    visible: true
    title: "EmuStart — sprawdzanie pada"
    color: "#0E1712"

    component Button: Rectangle {
        id: button
        property string label
        signal clicked()
        width: caption.implicitWidth + 28
        height: 36
        radius: 8
        color: area.pressed || activeFocus ? "#24402E" : "#17261C"
        border.color: activeFocus ? "#F2C14E" : "#24402E"
        activeFocusOnTab: true
        Keys.onReturnPressed: clicked()
        Keys.onSpacePressed: clicked()
        Text { id: caption; anchors.centerIn: parent; text: button.label; color: "#E9EFE4"; font.pixelSize: 15; textFormat: Text.PlainText }
        MouseArea { id: area; anchors.fill: parent; onClicked: button.clicked() }
    }

    Column {
        id: top
        x: 28; y: 24
        width: parent.width - 56
        spacing: 12
        Text {
            width: parent.width
            text: root.probe.verdict
            color: "#E9EFE4"
            font.pixelSize: 20
            font.bold: true
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
        Text {
            width: parent.width
            text: "Naciskaj przyciski i ruszaj gałkami. Puszczone gałki powinny stać na środku (blisko 0,00)."
            color: "#A9BCA3"
            font.pixelSize: 15
            wrapMode: Text.Wrap
        }
        Row {
            spacing: 14
            Button { label: "Zapisz raport"; onClicked: root.probe.save() }
            Text { anchors.verticalCenter: parent.verticalCenter; text: root.probe.saved; color: "#A9BCA3"; font.pixelSize: 14; textFormat: Text.PlainText }
        }
    }

    Flickable {
        anchors { top: top.bottom; topMargin: 18; left: parent.left; right: parent.right; bottom: parent.bottom }
        contentHeight: list.height + 28
        clip: true
        Column {
            id: list
            x: 28
            width: parent.width - 56
            spacing: 14
            Repeater {
                model: root.probe.pads
                delegate: Rectangle {
                    id: card
                    required property var modelData
                    required property int index
                    readonly property var now: root.probe.live[index] || {buttons: "", axes: []}
                    width: list.width
                    height: body.height + 28
                    radius: 12
                    color: "#17261C"
                    border.color: modelData.problem !== "" ? "#F2C14E" : "#24402E"
                    Column {
                        id: body
                        x: 16; y: 14
                        width: parent.width - 32
                        spacing: 6
                        Text { text: "[" + card.modelData.api + "]  " + card.modelData.name; color: "#9CC26A"; font.pixelSize: 18; font.bold: true; textFormat: Text.PlainText }
                        Text { text: card.modelData.kind; color: "#A9BCA3"; font.pixelSize: 14; textFormat: Text.PlainText }
                        Text { visible: text !== ""; width: parent.width; elide: Text.ElideMiddle; text: card.modelData.id; color: "#A9BCA3"; font.pixelSize: 12; textFormat: Text.PlainText }
                        Text { visible: text !== ""; width: parent.width; wrapMode: Text.Wrap; text: card.modelData.problem; color: "#F2C14E"; font.pixelSize: 15; textFormat: Text.PlainText }
                        Text { visible: card.modelData.problem === ""; text: "Wciśnięte: " + (card.now.buttons || "nic"); color: "#E9EFE4"; font.pixelSize: 16; textFormat: Text.PlainText }
                        Flow {
                            width: parent.width
                            spacing: 14
                            Repeater {
                                model: card.now.axes.length
                                delegate: Column {
                                    id: axisItem
                                    required property int index
                                    readonly property var a: card.now.axes[index] || {name: "", value: 0}
                                    spacing: 3
                                    Text { text: axisItem.a.name + "  " + axisItem.a.value.toFixed(2); color: "#A9BCA3"; font.pixelSize: 13; textFormat: Text.PlainText }
                                    Rectangle {
                                        width: 130; height: 8; radius: 4; color: "#24402E"
                                        Rectangle {
                                            x: parent.width / 2 + Math.min(0, axisItem.a.value) * parent.width / 2
                                            width: Math.max(2, Math.abs(axisItem.a.value) * parent.width / 2)
                                            height: parent.height; radius: 4; color: "#9CC26A"
                                        }
                                    }
                                }
                            }
                        }
                        Button { visible: card.modelData.api === "XInput"; label: "Wibracje"; onClicked: root.probe.rumble(card.index) }
                    }
                }
            }
        }
    }
}
