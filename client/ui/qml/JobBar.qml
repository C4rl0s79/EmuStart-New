import QtQuick

// Postęp bieżącego zadania („Instalacja: 3,2 z 120,0 MB”) albo wynik ostatniego. Liczby konkretne
// (brand-guidelines §5); kolor nie jest jedynym nośnikiem informacji.
Item {
    id: bar

    property real size: 15
    implicitHeight: label.implicitHeight + (AppState.jobActive ? track.height + 6 : 0)

    function mb(bytes) {
        return (bytes / (1024 * 1024)).toLocaleString(Qt.locale("pl_PL"), "f", 1)
    }
    function left(seconds) {
        if (seconds < 0)
            return ""
        if (seconds < 60)
            return "  ·  zostało mniej niż minuta"
        var min = Math.round(seconds / 60)
        return min < 60 ? "  ·  zostało ok. " + min + " min"
                        : "  ·  zostało ok. " + Math.floor(min / 60) + " h " + (min % 60) + " min"
    }

    Text {
        id: label
        objectName: "jobLabel"
        width: parent.width
        elide: Text.ElideRight
        wrapMode: AppState.jobActive ? Text.NoWrap : Text.WordWrap  // komunikat po zadaniu: w całości
        maximumLineCount: 3
        text: AppState.jobActive
              ? AppState.jobTitle + (AppState.jobTotal > 0 ? ": " + bar.mb(AppState.jobDone) + " z " + bar.mb(AppState.jobTotal) + " MB" + bar.left(AppState.jobEta) : "…")
              : (AppState.jobMessage.length > 0 ? AppState.jobMessage : "Zadania: brak aktywnych  ·  Gier: " + AppState.library.count)
        color: !AppState.jobActive && AppState.jobMessage.length > 0 ? Theme.text : Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: bar.size
        textFormat: Text.PlainText
    }

    Rectangle {
        id: track
        visible: AppState.jobActive && AppState.jobTotal > 0
        anchors.top: label.bottom
        anchors.topMargin: 6
        width: parent.width
        height: Math.max(4, bar.size * 0.35)
        radius: height / 2
        color: Theme.surfaceRaised
        Rectangle {
            width: parent.width * (AppState.jobTotal > 0 ? AppState.jobDone / AppState.jobTotal : 0)
            height: parent.height
            radius: parent.radius
            color: Theme.accentPixel
        }
    }
}
