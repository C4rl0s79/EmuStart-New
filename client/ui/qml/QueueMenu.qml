import QtQuick

// Kolejka pobierania (8-66), ta sama na pulpicie i w TV: lista zadań gier, A otwiera czynności. Zmiana działa od
// razu: pobiera pierwsza niewstrzymana gra, a przerwana wznawia się od miejsca, w którym stanęła.
MoreMenu {
    id: queue

    property string game: ""  // otwarta gra; pusta = lista
    readonly property var jobs: AppState.queue
    readonly property int place: jobs.findIndex(function (j) { return j.game === game })
    readonly property var job: place < 0 ? null : jobs[place]
    signal dismissed()

    function percent(j) {
        return j.state === "running" && AppState.jobTotal > 0 && !AppState.jobBackground
               ? Math.floor(100 * AppState.jobDone / AppState.jobTotal) : j.percent
    }
    function stateOf(j) {
        var p = percent(j) >= 0 ? percent(j) + "%" : ""
        switch (j.state) {
        case "running": return p !== "" ? p : "trwa"
        case "yielding": return "zatrzymuję…"
        case "paused": return "wstrzymane" + (p !== "" ? ", " + p : "")
        case "cancelling": return "usuwam…"
        }
        return "czeka" + (p !== "" ? ", " + p : "")
    }
    function actions(j) {
        var list = []
        if (j.state === "cancelling") return [{key: "back", label: "Wróć"}]
        if (j.state === "paused") list.push({key: "resume", label: "Wznów"})
        else list.push({key: "pause", label: "Wstrzymaj"})
        if (place > 0) list.push({key: "first", label: "Zacznij teraz"}, {key: "up", label: "Przesuń wyżej"})
        if (place < jobs.length - 1) list.push({key: "down", label: "Przesuń niżej"})
        list.push({key: "cancel", label: "Anuluj", value: j.started ? "przerywa zadanie, niepełne pliki znikną" : ""})
        return list
    }

    objectName: "queueMenu"
    title: job ? (job.gameTitle || job.title).toUpperCase() : "KOLEJKA POBIERANIA"
    note: job ? job.title + ": " + stateOf(job)
              : jobs.length === 0 ? "Nic się teraz nie pobiera ani nie instaluje." : ""
    items: job ? actions(job)
               : jobs.map(function (j) { return {key: j.game, label: j.gameTitle || j.title, value: stateOf(j), opens: true} })
    onChosen: (key) => {
        if (!job) { game = key; current = 0; return }
        if (key !== "back") AppState.changeQueue(game, key)
        leave()
    }
    onClosed: game !== "" ? leave() : dismissed()
    // Zadanie skończyło się przy otwartych czynnościach.
    onJobChanged: if (!job && game !== "") leave()

    function leave() {
        var row = place
        game = ""
        current = Math.max(0, Math.min(row, jobs.length - 1))
    }
}
