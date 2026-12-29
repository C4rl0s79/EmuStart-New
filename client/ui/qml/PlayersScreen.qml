import QtQuick

// Wybór gracza przy starcie (6d-1). Góra/dół i A albo mysz; gracz z PIN-em pyta o niego.
FocusScope {
    id: page

    readonly property real u: AppState.tv ? Theme.tvScale(width, height) : 1
    readonly property real size: AppState.tv ? Theme.tvText * u : 18
    readonly property var rows: AppState.players.map(function (p) {
        return {key: "player" + p.id, id: p.id, pin: p.pin, label: nameOf(p), value: p.pin ? "PIN" : ""} })
        .concat([{key: "new", label: "Nowy gracz", opens: true}])
    property var forgotten: null  // gracz do usunięcia, bo zapomniał PIN-u
    property var asked: null  // gracz, którego PIN jest wpisywany

    function nameOf(p) { return p.name !== "" ? p.name : "Gracz " + p.id }
    function choose(row) {
        if (row.key === "new") AppState.newPlayer()
        else if (row.pin) asked = row
        else AppState.choosePlayer(row.id, "")
    }
    Component.onCompleted: {
        list.currentIndex = Math.max(0, AppState.players.findIndex(function (p) { return p.last }))
        forceActiveFocus()
    }
    onAskedChanged: if (!asked && !forgotten) forceActiveFocus()
    onForgottenChanged: if (!forgotten) forceActiveFocus()

    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "down": list.currentIndex = Math.min(rows.length - 1, list.currentIndex + 1); break
        case "up": list.currentIndex = Math.max(0, list.currentIndex - 1); break
        case "accept": choose(rows[list.currentIndex]); break
        default: return
        }
        event.accepted = true
    }

    Backdrop { anchors.fill: parent }
    Column {
        anchors.centerIn: parent
        width: Math.min(parent.width * 0.8, 30 * page.size)
        spacing: page.size
        Text {
            text: "KTO GRA?"
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: page.size * 1.8
            textFormat: Text.PlainText
        }
        MenuList {
            id: list
            objectName: "playersList"
            width: parent.width
            height: Math.min(contentHeight, page.height * 0.6)
            size: page.size
            items: page.rows
            onActivated: (index) => page.choose(page.rows[index])
        }
        Text {
            objectName: "playersMessage"
            width: parent.width
            visible: text !== ""
            wrapMode: Text.WordWrap
            text: AppState.playersMessage
            color: Theme.warning
            font.family: Theme.bodyFont
            font.pixelSize: page.size
            textFormat: Text.PlainText
        }
    }

    Loader {
        id: pinLoader
        objectName: "pinLoader"
        anchors.fill: parent
        active: page.asked !== null
        focus: active
        sourceComponent: PinDialog {
            size: page.size
            title: page.asked ? page.asked.label : ""
            message: AppState.playersMessage
            onEntered: (pin) => AppState.choosePlayer(page.asked.id, pin)
            canForget: true
            onForgotten: { page.forgotten = page.asked; page.asked = null }
            onCanceled: page.asked = null
        }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        objectName: "forgottenLoader"
        anchors.fill: parent
        active: page.forgotten !== null
        sourceComponent: OptionsDialog {
            size: page.size
            title: "Usunąć gracza " + (page.forgotten ? page.forgotten.label : "") + " z tego komputera?"
            note: "PIN-u nie da się odczytać. Po usunięciu dodaj gracza od nowa linkiem z serwera. Znikną jego ustawienia i klucze na tym komputerze; konto, gry i zapisy zostają."
            allowEmpty: true
            careful: true
            confirmText: "USUŃ"
            onConfirmed: { var id = page.forgotten.id; page.forgotten = null; AppState.removePlayer(id) }
            onCanceled: page.forgotten = null
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
    }
}
