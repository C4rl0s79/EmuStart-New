import QtQuick

// Lista wysuwana z prawej: wersje, emulatory, kolekcje, seria i zapisy na stronie gry. `centered` = okno na środku (filtry).
FocusScope {
    id: menu
    readonly property bool tabFence: true  // Input.tab

    property var items: []
    property string title: "WIĘCEJ"
    property string note: ""  // wyjaśnienie pod tytułem
    property real size: 24
    property bool centered: false
    property alias current: list.currentIndex
    property var hints: [{button: "A", label: "Wybierz"}, {button: "B", label: "Zamknij"}]
    property string placeholder: ""  // niepusty = na dole pole na własną nazwę
    signal chosen(string key)
    signal typed(string text)
    signal closed()

    // LT/RT: początek następnej albo poprzedniej grupy (w długich listach grupa = litera).
    function jumpGroup(step) {
        function group(k) { return items[k].group || "" }
        function start(k) { while (k > 0 && group(k - 1) === group(k)) --k; return k }
        var i = list.currentIndex
        if (step > 0) {
            var next = i + 1
            while (next < items.length && group(next) === group(i)) ++next
            list.currentIndex = next < items.length ? next : i
        } else {
            list.currentIndex = start(i) < i ? start(i) : start(Math.max(0, i - 1))
        }
    }
    // Zakres pamięta fokus pola, więc samo `forceActiveFocus` wróciłoby do pisania.
    function toList() { field.focus = false; forceActiveFocus() }
    function toField() { if (placeholder !== "") field.forceActiveFocus() }
    Component.onCompleted: forceActiveFocus()
    Keys.onTabPressed: toField()
    Keys.onPressed: (event) => {
        if (field.activeFocus) {
            switch (Input.action(event)) {
            case "up": if (list.count > 0) menu.toList(); break
            case "accept":
                if (field.text.trim() !== "") { menu.typed(field.text.trim()); field.text = "" }
                break
            case "back": if (event.key === Qt.Key_Escape) menu.closed(); break
            }
            event.accepted = true
            return
        }
        switch (Input.action(event)) {
        case "up": list.currentIndex = Math.max(0, list.currentIndex - 1); break
        case "down":
            if (list.currentIndex >= list.count - 1) menu.toField()
            else list.currentIndex += 1
            break
        case "prev": list.currentIndex = Math.max(0, list.currentIndex - 10); break
        case "next": list.currentIndex = Math.min(list.count - 1, list.currentIndex + 10); break
        case "zoomOut": menu.jumpGroup(-1); break
        case "zoomIn": menu.jumpGroup(1); break
        case "accept": if (list.count > 0) menu.chosen(items[list.currentIndex].key); break
        case "back": case "left": case "options": menu.closed(); break
        }
        event.accepted = true  // nic nie wychodzi pod panel
    }

    Rectangle { anchors.fill: parent; color: Theme.background; opacity: 0.6 }
    MouseArea { anchors.fill: parent; enabled: AppState.pointer; onClicked: menu.closed() }

    Item {
        id: panel
        objectName: "morePanel"
        x: menu.centered ? (parent.width - width) / 2 : parent.width - width
        y: (parent.height - height) / 2
        width: Math.min(parent.width * (menu.centered ? 0.9 : 1), menu.size * (menu.centered ? 36 : 27.5))
        // Najmniejsza wysokość wierszy na start; `contentHeight` dolicza zawinięte nazwy, gdy wiersze powstaną.
        height: menu.centered ? Math.min(parent.height * (AppState.touch ? 0.96 : 0.86),
                                         list.y + Math.max(list.contentHeight, menu.items.length * (Theme.rowHeight(menu.size) + list.spacing)) + menu.size * 2 + hints.height)
                              : parent.height
        Rectangle { anchors.fill: parent; color: Theme.surface; radius: menu.centered ? menu.size * 0.6 : 0; border.color: Theme.surfaceRaised; border.width: menu.centered ? 2 : 0 }
        MouseArea { anchors.fill: parent }
        Rectangle { visible: !menu.centered; width: 1; height: parent.height; color: Theme.surfaceRaised }
        Text {
            id: heading
            x: menu.size * 2.25 + (AppState.touch ? 40 : 0)
            y: AppState.touch ? 12 + (48 - height) / 2 : menu.centered ? menu.size * 1.4 : parent.height * 0.05
            width: Math.min(implicitWidth, parent.width - x - menu.size)
            elide: Text.ElideRight
            text: menu.title
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: menu.size * 1.35
            textFormat: Text.PlainText
        }
        Text {
            id: about
            objectName: "moreNote"
            x: menu.size * 2.25
            width: parent.width - 2 * x
            anchors.top: heading.bottom
            anchors.topMargin: visible ? menu.size * (AppState.touch ? 0.5 : 0.7) : 0
            height: visible ? implicitHeight : 0
            visible: menu.note !== ""
            text: menu.note
            wrapMode: Text.WordWrap
            color: Theme.textMuted
            font.family: Theme.bodyFont
            font.pixelSize: menu.size * 0.92
            textFormat: Text.PlainText
        }
        MenuList {
            id: list
            objectName: "moreList"
            x: menu.size * 1.25
            width: parent.width - 2 * x
            anchors.top: about.bottom
            anchors.topMargin: menu.size * (AppState.touch ? 0.6 : 1)
            anchors.bottom: field.visible ? field.top : hints.top
            anchors.bottomMargin: menu.size * (hints.height > 0 || field.visible ? 1 : 0)
            size: menu.size
            active: !field.activeFocus
            items: menu.items
            onActivated: (index) => menu.chosen(menu.items[index].key)
        }
        FormField {
            id: field
            objectName: "moreField"
            visible: menu.placeholder !== ""
            x: menu.size * 2.25
            width: parent.width - 2 * x
            anchors.bottom: hints.top
            anchors.bottomMargin: menu.size
            size: menu.size
            placeholder: menu.placeholder
        }
        HintsBar {
            id: hints
            x: menu.size * 2.25
            anchors.bottom: parent.bottom
            anchors.bottomMargin: AppState.touch ? menu.size * 0.6 : menu.centered ? menu.size : parent.height * 0.05
            textSize: menu.size
            hints: !AppState.tv ? [] : AppState.touch && !AppState.padActive ? menu.hints.filter(function (h) { return h.button !== "B" }) : menu.hints
        }
        TouchBar.IconButton { visible: AppState.touch; x: 12; y: 12; icon: "close"; label: "Zamknij"; onPressed: menu.closed() }
    }
}
