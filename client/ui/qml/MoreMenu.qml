import QtQuick

// „Więcej…” i wersje na karcie gry: lista wysuwana z prawej. Nowe czynności dochodzą jako wiersze, nie jako przyciski.
FocusScope {
    id: menu

    property var items: []
    property string title: "WIĘCEJ"
    property real size: 24
    property alias current: list.currentIndex
    signal chosen(string key)
    signal closed()

    Component.onCompleted: forceActiveFocus()
    Keys.onPressed: (event) => {
        switch (Input.action(event)) {
        case "up": list.currentIndex = Math.max(0, list.currentIndex - 1); break
        case "down": list.currentIndex = Math.min(list.count - 1, list.currentIndex + 1); break
        case "accept": if (list.count > 0) menu.chosen(items[list.currentIndex].key); break
        case "back": case "left": case "options": menu.closed(); break
        }
        event.accepted = true  // nic nie wychodzi pod panel
    }

    Rectangle { anchors.fill: parent; color: Theme.background; opacity: 0.6 }
    MouseArea { anchors.fill: parent; enabled: !AppState.tv; onClicked: menu.closed() }

    Item {
        anchors.right: parent.right
        width: Math.min(parent.width, menu.size * 27.5)
        height: parent.height
        Rectangle { anchors.fill: parent; color: Theme.surface }
        MouseArea { anchors.fill: parent }
        Rectangle { width: 1; height: parent.height; color: Theme.surfaceRaised }
        Text {
            id: heading
            x: menu.size * 2.25
            y: parent.height * 0.05
            text: menu.title
            color: Theme.primary
            font.family: Theme.displayFont
            font.pixelSize: menu.size * 1.35
            textFormat: Text.PlainText
        }
        MenuList {
            id: list
            objectName: "moreList"
            x: menu.size * 1.25
            width: parent.width - 2 * x
            anchors.top: heading.bottom
            anchors.topMargin: menu.size
            anchors.bottom: hints.top
            anchors.bottomMargin: menu.size
            size: menu.size
            items: menu.items
            onActivated: (index) => menu.chosen(menu.items[index].key)
        }
        HintsBar {
            id: hints
            x: heading.x
            anchors.bottom: parent.bottom
            anchors.bottomMargin: parent.height * 0.05
            textSize: menu.size
            hints: AppState.tv ? [{button: "A", label: "Wybierz"}, {button: "B", label: "Zamknij"}] : []
        }
    }
}
