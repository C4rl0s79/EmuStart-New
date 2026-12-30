import QtQuick

// Klawiatura ekranowa dla pada w TV (7-34). A wpisuje, X usuwa, Y spacja, LT wielkie litery, START gotowe, B zamyka bez
// zmian. Na telefonie i tablecie pisze klawiatura systemowa, a tu jest tylko pole u góry. Prawdziwa klawiatura pisze tu bezpośrednio: jej klawisze mają kod sprzętowy, a te z pada nie.
FocusScope {
    id: board

    property string title
    property string text
    property bool password: false
    property real size: 24
    property bool shift: false
    property int row: 1
    property int col: 0
    signal done(string text)
    signal canceled()

    readonly property var rows: [Array.from("1234567890"), Array.from("qwertyuiop"), Array.from("asdfghjkl"), Array.from("zxcvbnm"),
                                 Array.from("ąćęłńóśźż"), Array.from("-_.,:/@!?"), Array.from("#&+='()%*"), ["shift", "space", "delete", "done"]]
    readonly property var names: ({shift: "ABC", space: "Spacja", "delete": "Usuń", done: "Gotowe"})
    readonly property real keySize: Math.min(size * 1.9, height * 0.066)

    function widthOf(r) { return r === rows.length - 1 ? 10 / rows[r].length : 1 }  // w szerokościach klawisza
    function center(r, c) { return (c + 0.5 - rows[r].length / 2) * widthOf(r) }
    function moveRow(step) {
        var next = (row + step + rows.length) % rows.length
        var at = center(row, col) / widthOf(next) + rows[next].length / 2 - 0.5
        col = Math.max(0, Math.min(rows[next].length - 1, Math.round(at)))
        row = next
    }
    function press(key) {
        if (key === "shift") shift = !shift
        else if (key === "space") text += " "
        else if (key === "delete") text = text.slice(0, -1)
        else if (key === "done") done(text)
        else text += shift ? key.toUpperCase() : key
    }

    Component.onCompleted: { ++Input.keyboards; forceActiveFocus() }
    Component.onDestruction: --Input.keyboards
    Keys.onPressed: (event) => {
        event.accepted = true  // nic nie wychodzi pod klawiaturę
        if (AppState.touch) { if (Input.action(event) === "back") canceled(); return }
        if (event.nativeScanCode !== 0) {
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) { done(text); return }
            if (event.key === Qt.Key_Backspace) { press("delete"); return }
            if (event.text.length > 0 && event.text >= " " && event.key !== Qt.Key_Escape && event.key !== Qt.Key_Delete) { text += event.text; return }
        }
        switch (Input.action(event)) {
        case "up": moveRow(-1); break
        case "down": moveRow(1); break
        case "left": col = (col - 1 + rows[row].length) % rows[row].length; break
        case "right": col = (col + 1) % rows[row].length; break
        case "accept": press(rows[row][col]); break
        case "options": press("delete"); break
        case "preview": press("space"); break
        case "zoomOut": press("shift"); break
        case "menu": press("done"); break
        case "back": canceled(); break
        }
    }

    Rectangle { anchors.fill: parent; color: Theme.background; opacity: 0.6 }
    MouseArea { anchors.fill: parent }
    Loader {
        focus: active
        active: AppState.touch
        width: parent.width
        sourceComponent: Rectangle {
            height: 80
            color: Theme.surface
            TouchBar.IconButton { id: close; x: 20; y: 16; icon: "close"; label: "Anuluj"; onPressed: board.canceled() }
            Rectangle {
                anchors.left: close.right
                anchors.right: ok.left
                anchors.margins: 12
                y: 14
                height: 52
                radius: 8
                color: Theme.background
                border.color: Theme.focusRing
                border.width: 2
                TextInput {
                    id: line
                    objectName: "typedText"
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    focus: true
                    verticalAlignment: TextInput.AlignVCenter
                    clip: true
                    text: board.text
                    onTextEdited: board.text = text
                    onAccepted: board.done(text)
                    echoMode: board.password ? TextInput.Password : TextInput.Normal
                    inputMethodHints: Qt.ImhNoPredictiveText | (board.password ? Qt.ImhSensitiveData : 0)
                    EnterKey.type: Qt.EnterKeyDone
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: 20
                    Accessible.role: Accessible.EditableText
                    Accessible.name: board.title
                }
                Text {
                    anchors.fill: line
                    visible: line.text === "" && line.preeditText === ""
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                    text: board.title
                    color: Theme.textMuted
                    font: line.font
                    textFormat: Text.PlainText
                }
            }
            ActionButton { id: ok; objectName: "typedDone"; anchors.right: parent.right; anchors.rightMargin: 20; y: 16; height: 48; size: 18; text: "GOTOWE"; onActivated: board.done(line.text) }
        }
    }
    Rectangle {
        visible: !AppState.touch
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: panel.height + board.height * 0.05 + board.size
        color: Theme.surface
        Column {
            id: panel
            anchors.horizontalCenter: parent.horizontalCenter
            y: board.size
            width: board.keySize * 13
            spacing: board.keySize * 0.12
            Text {
                visible: text !== ""
                text: board.title
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: board.size
                textFormat: Text.PlainText
            }
            Rectangle {
                width: parent.width
                height: board.size * 2
                radius: 8
                color: Theme.background
                border.color: Theme.focusRing
                border.width: 2
                Text {
                    objectName: "keyboardText"
                    anchors.fill: parent
                    anchors.leftMargin: board.size * 0.7
                    anchors.rightMargin: board.size * 0.7
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideLeft  // widać koniec, czyli to, co się właśnie pisze
                    text: (board.password ? "●".repeat(board.text.length) : board.text) + "|"
                    color: Theme.text
                    font.family: Theme.bodyFont
                    font.pixelSize: board.size
                    textFormat: Text.PlainText
                }
            }
            Repeater {
                model: board.rows
                Row {
                    id: line
                    required property int index
                    required property var modelData
                    anchors.horizontalCenter: parent.horizontalCenter
                    Repeater {
                        model: line.modelData
                        Item {
                            id: cell
                            required property int index
                            required property string modelData
                            readonly property bool focused: board.row === line.index && board.col === index
                            objectName: "key_" + modelData
                            width: board.keySize * board.widthOf(line.index)
                            height: board.keySize
                            Rectangle {
                                anchors.fill: parent
                                anchors.margins: board.keySize * 0.06
                                radius: 6
                                color: cell.focused || (cell.modelData === "shift" && board.shift) ? Theme.surfaceRaised : Theme.background
                                border.width: cell.focused ? 3 : 0
                                border.color: Theme.focusRing
                                Text {
                                    anchors.centerIn: parent
                                    text: board.names[cell.modelData] || (board.shift ? cell.modelData.toUpperCase() : cell.modelData)
                                    color: Theme.text
                                    font.family: Theme.bodyFont
                                    font.pixelSize: board.size
                                    textFormat: Text.PlainText
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: { board.row = line.index; board.col = cell.index; board.press(cell.modelData) }
                            }
                        }
                    }
                }
            }
            HintsBar {
                anchors.horizontalCenter: parent.horizontalCenter
                textSize: board.size
                hints: [{button: "A", label: "Wpisz"}, {button: "X", label: "Usuń"}, {button: "Y", label: "Spacja"}, {button: "LT", label: "Wielkie litery"},
                        {button: "START", label: "Gotowe"}, {button: "B", label: "Anuluj"}]
            }
        }
    }
}
