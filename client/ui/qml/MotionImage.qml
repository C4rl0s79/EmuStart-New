import QtQuick

// Animacja nad grafiką statyczną (7-12). Pusta, dopóki nie jest gotowa; stoi przy przewijaniu, poza ekranem, w trakcie
// gry i w nieaktywnym oknie.
MotionView {
    id: motion

    property string gameId
    property string title
    property int year: 0
    property string kind: "cover"
    property bool still: false  // widok się przewija albo grafika jest poza ekranem
    property bool live: AppState.motion.active  // panel Decka ma własny warunek (8-16)
    readonly property bool wanted: AppState.motion.revision >= 0 && !still && live
                                   && AppState.motion.may(gameId, kind) && source.toString() === ""

    source: AppState.motion.revision >= 0 ? AppState.motion.file(gameId, kind) : ""
    paused: still || !live
    opacity: ready ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: 250 } }

    onGameIdChanged: asked = false
    property bool asked: false
    Timer {
        interval: motion.asked ? 3000 : 350  // ponawianie = „dalej widoczna”
        repeat: true
        running: motion.wanted
        onRunningChanged: if (!running) motion.asked = false
        onTriggered: { motion.asked = true; AppState.motion.want(motion.gameId, motion.title, motion.year, motion.kind) }
    }
}
