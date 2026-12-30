import QtQuick

// Pasek podpowiedzi pada dla bieżącego kontekstu: [{button: "A", label: "Szczegóły"}, ...]. Nazwy przycisków jak na
// padzie Xbox; `Input.padName` zamienia je na nazwy używanego pada. Na telefonie i tablecie te same pozycje są
// przyciskami pod palec; „A” znika, bo wybiera się dotknięciem pozycji.
Flow {
    id: bar

    property var hints: []
    property real textSize: 26

    readonly property real s: textSize * 0.88  // podpowiedzi ciszej niż treść
    readonly property bool touch: AppState.touch && !AppState.padActive
    // Dotyk: para (LB RB) to dwa przyciski, „‹ Dział” i „Dział ›”.
    readonly property var buttons: {
        var out = []
        for (const h of bar.touch ? bar.hints : []) {
            var pair = h.button.split(" ")
            if (h.button === "A" || h.button === "PRAWA GAŁKA") continue
            if (pair.length === 2) out.push({button: pair[0], label: "‹ " + h.label}, {button: pair[1], label: h.label + " ›"})
            else out.push(h)
        }
        return out
    }
    // Suma szerokości, nie `implicitWidth`: ta zmienia się po zawinięciu.
    readonly property real line: {
        var sum = -spacing
        for (var i = 0; i < children.length; ++i) if (children[i].visible && children[i].width > 0) sum += children[i].width + spacing
        return Math.max(0, sum)
    }
    width: Math.min(line, bar.touch && parent ? parent.width * 0.96 : line)
    spacing: bar.touch ? s * 0.7 : s * 1.4

    Repeater {
        model: bar.buttons
        ActionButton {
            required property var modelData
            objectName: "touch_" + modelData.button
            text: modelData.label
            primary: false
            quiet: true
            size: bar.textSize
            activeFocusOnTab: false
            takesFocus: false
            onActivated: Input.press(modelData.button)
        }
    }
    Repeater {
        model: bar.touch ? [] : bar.hints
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
