import QtQuick

// Pasek podpowiedzi pada dla bieżącego kontekstu: [{button: "A", label: "Szczegóły"}, ...]. Nazwy przycisków jak na
// padzie Xbox; `Input.padName` zamienia je na nazwy używanego pada.
Row {
    id: bar

    property var hints: []
    property real textSize: 26

    readonly property real s: textSize * 0.88  // podpowiedzi ciszej niż treść

    spacing: s * 1.4

    Repeater {
        model: bar.hints
        Row {
            spacing: bar.s * 0.4
            Rectangle {
                width: Math.max(height, glyph.implicitWidth + bar.s * 0.6)
                height: bar.s * 1.3
                radius: height / 2
                color: Theme.surfaceRaised
                border.color: Theme.primary
                Text {
                    id: glyph
                    anchors.centerIn: parent
                    text: Input.padName(modelData.button)
                    color: Theme.accentPixel
                    // Symbole (✕, ↕, +) w czcionce pikselowej byłyby za małe na telewizor.
                    readonly property bool symbol: !/[A-Z]/.test(text)
                    font.family: symbol ? Theme.bodyFont : Theme.pixelFont
                    font.weight: symbol ? Font.Bold : Font.Normal
                    font.pixelSize: bar.s * (symbol ? 1.05 : 0.55)
                    textFormat: Text.PlainText
                }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: modelData.label
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: bar.s
                textFormat: Text.PlainText
            }
        }
    }
}
