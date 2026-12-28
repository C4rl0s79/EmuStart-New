import QtQuick

// Pusta lista gier: jeden powód i jedno działanie, wspólne dla pulpitu i TV (8-37). W TV fokus ma rodzic i woła `act`.
Column {
    id: empty

    property real size: 18
    readonly property var library: AppState.library
    readonly property bool offline: AppState.phase === "offline"
    readonly property bool narrowed: library.activeFilters > 0 || library.search !== "" || (AppState.settings.show || "all") !== "all"
    readonly property string reason: narrowed ? "filters"
                                   : library.games === 0 ? (offline ? "offline" : "server")
                                   : library.filter !== "" ? "place" : "hidden"
    readonly property var texts: ({
        filters: ["Żadna gra nie pasuje do wyszukiwania i filtrów.", "RESETUJ WIDOK"],
        offline: [(AppState.notice !== "" ? AppState.notice + "\n" : "") + "Na tym komputerze nie ma jeszcze zainstalowanych gier. Program sam ponawia połączenie z serwerem.", "POŁĄCZ TERAZ"],
        server: ["Administrator serwera nie udostępnił jeszcze żadnych gier.", ""],
        place: ["Nic tu jeszcze nie ma.", "POKAŻ WSZYSTKIE GRY"],
        hidden: ["Wszystkie gry są ukryte. Zmienisz to w Ustawieniach, w dziale „Gry”.", ""]})
    readonly property string action: texts[reason][1]

    function act() {
        if (reason === "filters") AppState.resetView()
        else if (reason === "offline") AppState.connectNow()
        else if (reason === "place") AppState.navigation.showAll()
    }

    visible: library.count === 0
    spacing: size
    Text {
        objectName: "emptyText"
        width: parent.width
        text: empty.texts[empty.reason][0]
        wrapMode: Text.WordWrap
        horizontalAlignment: Text.AlignHCenter
        color: Theme.text
        font.family: Theme.bodyFont
        font.pixelSize: empty.size * 1.1
        textFormat: Text.PlainText
    }
    ActionButton {
        objectName: "emptyAction"
        anchors.horizontalCenter: parent.horizontalCenter
        visible: empty.action !== ""
        text: empty.action
        size: empty.size
        marked: AppState.tv
        onActivated: empty.act()
    }
}
