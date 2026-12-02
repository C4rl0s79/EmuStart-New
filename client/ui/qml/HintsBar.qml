import QtQuick

// Pasek podpowiedzi pada dla bieżącego kontekstu: [{button: "A", label: "Szczegóły"}, ...].
Row {
    id: bar

    property var hints: []
    property real textSize: 26

    spacing: textSize * 1.2

    Repeater {
        model: bar.hints
        Row {
            spacing: bar.textSize * 0.4
            Rectangle {
                width: Math.max(height, glyph.implicitWidth + bar.textSize * 0.6)
                height: bar.textSize * 1.3
                radius: height / 2
                color: Theme.surfaceRaised
                border.color: Theme.secondary
                Text {
                    id: glyph
                    anchors.centerIn: parent
                    text: modelData.button
                    color: Theme.primary
                    font.family: Theme.pixelFont
                    font.pixelSize: bar.textSize * 0.55
                    textFormat: Text.PlainText
                }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: modelData.label
                color: Theme.text
                font.family: Theme.bodyFont
                font.pixelSize: bar.textSize
                textFormat: Text.PlainText
            }
        }
    }
}
