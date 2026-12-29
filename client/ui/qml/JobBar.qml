import QtQuick

// Postęp bieżącego zadania („Instalacja: 3,2 z 120,0 MB”) albo wynik ostatniego. Liczby konkretne
// (brand-guidelines §5); kolor nie jest jedynym nośnikiem informacji.
Item {
    id: bar

    property real size: 15
    property bool wrap: false  // wąskie miejsce: tekst postępu w kilku liniach, żeby czas do końca nie był ucięty
    // Przygotowanie animacji dłuższe niż chwila; samo szukanie przy przeglądaniu listy nie miga komunikatem.
    readonly property bool preparing: AppState.motion.preparing > 0
    property bool animating: false
    onPreparingChanged: { animating = false; if (preparing) motionLong.restart(); else motionLong.stop() }
    Timer { id: motionLong; interval: 2000; onTriggered: bar.animating = true }
    implicitHeight: label.implicitHeight + (AppState.jobActive ? track.height + 6 : 0)

    function amount() {
        if (AppState.jobUnit === "items")
            return AppState.jobDone + " z " + AppState.jobTotal
        return bar.mb(AppState.jobDone) + " z " + bar.mb(AppState.jobTotal) + " MB"
    }
    function mb(bytes) {
        return (bytes / 1e6).toLocaleString(Qt.locale("pl_PL"), "f", 1)
    }
    // Nie `left`: to stała (FINAL) właściwość Item, funkcja o tej nazwie jest ignorowana.
    function etaText(seconds) {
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
        wrapMode: AppState.jobActive && !bar.wrap && AppState.jobMessage === "" ? Text.NoWrap : Text.WordWrap  // komunikat po zadaniu: w całości
        maximumLineCount: 3
        text: AppState.jobActive
              ? (AppState.jobMessage !== "" ? AppState.jobMessage + "\n" : "") + AppState.jobTitle + (AppState.jobTotal > 0 ? ": " + bar.amount() + bar.etaText(AppState.jobEta) : "…")
                + (AppState.jobGameTitle !== "" && !AppState.jobBackground ? "  ·  " + AppState.jobGameTitle : "")
              : (AppState.jobMessage.length > 0 ? AppState.jobMessage
                 : bar.animating ? "Przygotowuję animacje: " + AppState.motion.preparing + "…" : "Zadania: brak aktywnych  ·  Gier: " + AppState.library.count)
        color: !AppState.jobActive && AppState.jobMessage.length > 0 ? Theme.text : Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: bar.size
        textFormat: Text.PlainText
    }

    Rectangle {
        id: track
        visible: AppState.jobActive
        clip: true
        anchors.top: label.bottom
        anchors.topMargin: 6
        width: parent.width
        height: Math.max(4, bar.size * 0.35)
        radius: height / 2
        color: Theme.background; border.color: Theme.surfaceRaised
        Rectangle {  // etap bez liczb: przesuwający się odcinek; stoi, gdy okno nie jest aktywne (np. trwa gra)
            id: busy
            objectName: "jobBusy"
            visible: AppState.jobActive && AppState.jobTotal <= 0
            width: parent.width * 0.25
            height: parent.height
            radius: parent.radius
            color: Theme.progress
            // 10 razy na sekundę: płynna animacja przy rysowaniu procesorem zajmuje ponad cały rdzeń (7-24).
            property int step: 0
            x: track.width * (step / 16 * 1.25 - 0.25)
            Timer {
                interval: 100
                repeat: true
                running: busy.visible && Qt.application.state === Qt.ApplicationActive
                onTriggered: busy.step = (busy.step + 1) % 17
            }
        }
        Rectangle {
            visible: AppState.jobTotal > 0
            width: parent.width * (AppState.jobTotal > 0 ? AppState.jobDone / AppState.jobTotal : 0)
            height: parent.height
            radius: parent.radius
            color: Theme.progress
        }
    }
}
