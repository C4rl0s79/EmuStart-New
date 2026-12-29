import QtQuick

// Logowanie do RetroAchievements (7-16). Góra/dół między pozycjami, B wraca; po udanym logowaniu okno się zamyka.
FocusScope {
    id: page
    readonly property bool tabFence: true  // Input.tab

    property real size: 18
    readonly property var state_: AppState.achievements
    readonly property bool checking: state_.checking === true
    signal closed()

    readonly property var order: [user, password, login, site, back]
    function send() {
        if (checking) return
        AppState.raLogin(user.text.trim(), password.text)
        password.text = ""
    }
    onState_Changed: if ((state_.user || "") !== "") page.closed()
    Component.onCompleted: Qt.callLater(function () { user.forceActiveFocus() })

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        var from = Input.focused(order)
        switch (a) {
        case "up": case "down":
            var next = from ? Input.vertical(order, from, a === "down") : user
            if (next) next.forceActiveFocus()
            break
        case "left": case "right":
            var i = order.indexOf(from) + (a === "right" ? 1 : -1)
            if (i >= 0 && i < order.length) order[i].forceActiveFocus()
            break
        case "accept": if (from === user) password.forceActiveFocus(); else if (from === password) send(); break
        case "back": page.closed(); break
        default: return
        }
        event.accepted = true
    }

    Rectangle { anchors.fill: parent; color: Theme.background }
    MouseArea { anchors.fill: parent }

    Column {
        anchors.fill: parent
        anchors.margins: AppState.tv ? parent.height * 0.05 : 40
        spacing: page.size
        Text {
            text: "RETROACHIEVEMENTS"
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: page.size * 1.8
            textFormat: Text.PlainText
        }
        Text {
            width: parent.width
            wrapMode: Text.WordWrap
            text: "Zaloguj się kontem z retroachievements.org. Hasło idzie tylko do tego serwisu i nie jest nigdzie zapisywane."
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
        FormField {
            id: user
            objectName: "raUser"
            width: Math.min(parent.width, 40 * page.size)
            size: page.size
            label: "Nazwa gracza"
        }
        FormField {
            id: password
            objectName: "raPassword"
            width: user.width
            size: page.size
            password: true
            label: "Hasło"
        }
        ButtonRow {
            width: parent.width
            spacing: page.size
            ActionButton {
                id: login
                objectName: "raLogin"
                text: page.checking ? "SPRAWDZAM…" : "ZALOGUJ"
                size: page.size
                onActivated: page.send()
            }
            ActionButton {
                id: site
                primary: false
                text: "ZAŁÓŻ KONTO W PRZEGLĄDARCE"
                size: page.size
                onActivated: Qt.openUrlExternally("https://retroachievements.org/createaccount.php")
            }
            ActionButton {
                id: back
                objectName: "raBack"
                primary: false
                text: "WRÓĆ"
                size: page.size
                onActivated: page.closed()
            }
        }
        Text {
            objectName: "raMessage"
            width: parent.width
            wrapMode: Text.WordWrap
            visible: text.length > 0
            text: page.state_.message || ""
            color: page.state_.failed ? Theme.warning : Theme.text
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
    }
}
