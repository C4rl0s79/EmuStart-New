import QtQuick

// Ustawienia klienta: działy po lewej, opcje działu po prawej. Góra/dół wybiera, A wchodzi albo zmienia, lewo/prawo
// zmienia wartość, LB/RB przełącza dział, B wraca (sama klawiatura albo pad). Nowa opcja = nowy wpis w `sections`.
FocusScope {
    id: page

    signal closed()
    signal exitRequested()
    signal programRequested()
    signal deckGroupsRequested()

    readonly property real u: AppState.tv ? Theme.tvScale(width, height) : 1
    readonly property real size: AppState.tv ? Theme.tvText * u : 18
    property int section: 0
    property bool inRows: false
    readonly property var rows: sections[section].items
    // Mysz nad wierszem pokazuje opis, zanim cokolwiek się zmieni.
    readonly property var option: inRows ? rows[list.currentIndex] || null : null
    readonly property var described: list.hovered >= 0 ? rows[list.hovered] || option : option
    property var picking: null      // opcja z otwartą listą wartości
    property string folderKey: ""   // folder z otwartym menu
    property string browsingKey: ""  // folder wybierany w przeglądarce (telefon i tablet)
    property bool handheld: AppState.handheld
    onBrowsingKeyChanged: if (browsingKey === "") forceActiveFocus()
    property bool askingTv: false
    property bool copied: false
    property string startSection: ""
    property real topCard: 0  // dolna krawędź karty postępu, opcje zaczynają się pod nią
    onPickingChanged: if (picking === null && !askingTv) forceActiveFocus()
    onFolderKeyChanged: if (folderKey === "") forceActiveFocus()
    onAskingTvChanged: if (!askingTv) forceActiveFocus()
    readonly property int hiddenSystems: AppState.systems.filter(function (s) { return !s.shown }).length
    property bool choosingSystems: false
    property bool queueing: false
    onQueueingChanged: if (!queueing) forceActiveFocus()
    property bool choosingKinds: false
    // Rodzaje gier do ukrycia (6b-20): klucz = GameFlag; gra ma go, gdy mają go wszystkie jej wersje.
    readonly property var kinds: [{key: "demo", label: "Dema"}, {key: "beta", label: "Wersje beta"}, {key: "prototype", label: "Prototypy"},
                                  {key: "program", label: "Programy i narzędzia"}, {key: "pirate", label: "Wersje pirackie i hacki"},
                                  {key: "unlicensed", label: "Gry bez licencji"}, {key: "bad_dump", label: "Uszkodzone kopie"}]
    readonly property var hiddenKinds: (AppState.settings.hide || "").split(",").filter(function (k) { return k !== "" })
    property bool choosingSeries: false
    readonly property string seriesSetting: AppState.settings.hiddenSeries || ""
    readonly property bool seriesPicked: seriesSetting.charAt(0) === "*"  // widoczne tylko wybrane (SeriesPicker.pack)
    readonly property int seriesMarked: seriesSetting === "" || seriesSetting === "*" ? 0 : JSON.parse(seriesSetting.replace(/^\*/, "")).length
    property bool choosingLanguages: false
    // Języki gracza (na koncie), pierwszy = główny.
    readonly property var languages: (AppState.settings.languages || "").split(",").filter(function (l) { return l !== "" })
    readonly property var commonLanguages: ["en", "pl", "de", "fr", "es", "it", "pt", "nl", "sv", "no", "da", "fi", "cs", "sk", "hu", "ro", "bg",
                                            "hr", "uk", "ru", "tr", "el", "ja", "ko", "zh"]
    readonly property var allLanguages: commonLanguages.concat(languages.filter(function (l) { return commonLanguages.indexOf(l) < 0 }))
        .map(function (l) { return {key: l, label: AppState.languageName(l)} })
    property bool editingArt: false
    property bool loggingIn: false
    property bool settingPin: false
    property bool clearingPin: false
    property bool addingDevice: false
    onAddingDeviceChanged: if (!addingDevice) { AppState.clearDeviceEnroll(); forceActiveFocus() }
    onPlayerChanged: if (!player.pin) clearingPin = false  // rdzeń przyjął PIN i go usunął
    onClearingPinChanged: if (!clearingPin) forceActiveFocus()
    property bool choosingEmu: false
    property var restoringEmu: null  // wersja ustawień, której przywrócenie czeka na zgodę
    property bool removingPlayer: false
    readonly property var player: AppState.player
    // Zmiana gracza kończy program, więc czeka na grę i instalację.
    readonly property string playerBusy: AppState.jobActive && !AppState.jobBackground ? "Trwa: " + AppState.jobTitle + ". Zmienisz gracza, gdy się skończy. " : ""
    readonly property string raUser: AppState.achievements.user || ""
    property int artStart: 0
    readonly property var seriesLooks: [["picture", "Ilustracja z logo"], ["logo", "Samo logo"]]
    readonly property string seriesHelp: "Seria bez logo pokazuje swoją nazwę. Każdy widok ma własny wybór."

    // values = [wartość, etykieta]..., field = pole AppState.settings, key = klucz w bazie; bez `values` wiersz otwiera
    // okno albo wykonuje czynność (`press`).
    readonly property var sections: [
        {key: "look", label: "Wygląd i sterowanie", items: (AppState.touch ? (Math.min(page.width, page.height) < 600 ? [] : [
            choice("look.touch_view", "touchView", "Widok", [["board", "Lista i siatka"], ["tv", "Telewizor"]],
                   "Lista i siatka pokazuje dużo okładek naraz. Telewizor pokazuje jedną dużą. Wybór dotyczy tylko tego urządzenia.")]) : [
            choice("profile", "profile", "Widok", [["desktop", "Pulpit"], ["tv", "Telewizor (pad)"]],
                   "Telewizor to pełny ekran z obsługą pada. Pulpit działa z myszą i klawiaturą.")]).concat([
            // Tymczasowo (5c-21): wybór rozmiaru logo w trybie TV do oceny; po decyzji zostaje jeden.
            choice("tv.logo_size", "logoSize", "Logo gry w trybie TV", [["small", "Małe"], ["medium", "Średnie"], ["large", "Duże"]],
                   "Wielkość logo nad okładkami w bibliotece."),
            choice("look.animations", "animations", "Animacje", [["1", "Włączone"], ["0", "Wyłączone"]],
                   "Ruchome okładki, tła i loga. Stoją w trakcie gry. Zajmują najwyżej 2 GB na dysku."),
            choice("look.series_desktop", "seriesDesktop", "Kafelki serii na pulpicie", seriesLooks, seriesHelp),
            choice("look.series_tv", "seriesTv", "Kafelki serii w telewizorze", seriesLooks, seriesHelp),
            choice("look.scroll_speed", "scrollSpeed", "Przewijanie opisu padem", [["slow", "Wolne"], ["normal", "Normalne"], ["fast", "Szybkie"]],
                   "Opis gry przewija prawa gałka: im mocniej wychylona, tym szybciej.")])},
        {key: "pads", label: "Pady", items: AppState.pads.length === 0
            ? [{key: "noPads", label: "Nie wykryto pada", help: "Podłącz pada, a pojawi się na liście."}]
            : AppState.pads.map(function (p) {
                return {key: "pad", pad: p.id, label: p.name, cycles: true, value: p.player > 0 ? "Gracz " + p.player : "niepodłączony",
                        help: "W grach na emulatorach graczem 1 jest pierwszy podłączony pad z tej listy. " +
                              (AppState.tv ? Input.padName("A") + " ustawia pada na początku, lewo i prawo przesuwają go w górę i w dół."
                                           : "Enter albo kliknięcie ustawia pada na początku, strzałki w lewo i w prawo przesuwają go w górę i w dół.")}
            })},
        {key: "library", label: "Gry", items: [
            choice("library.show", "show", "Pokazuj gry", [["all", "Wszystkie"], ["installed", "Zainstalowane"], ["missing", "Niezainstalowane"],
                                                    ["played", "Grane"], ["unplayed", "Niegrane"]],
                   "Które gry widać na liście."),
            {key: "queue", label: "Kolejka pobierania", opens: true, value: AppState.queue.length > 0 ? "" + AppState.queue.length : "pusta",
             help: "Gry, które się pobierają albo czekają. Możesz je wstrzymać, zmienić kolejność albo anulować."},
            {key: "systems", label: "Widoczne systemy", opens: true,
             value: (AppState.systems.length - hiddenSystems) + " z " + AppState.systems.length,
             help: "Odznaczone systemy znikają z biblioteki na tym komputerze. Zainstalowane gry zostają na dysku."},
            {key: "series", label: "Widoczne serie", opens: true,
             value: seriesMarked > 0 ? (seriesPicked ? "widoczne: " : "ukryte: ") + seriesMarked : seriesPicked ? "żadna" : "wszystkie",
             help: "Ukryta seria znika z widoku „Serie” na tym komputerze. Jej gry zostają na liście wszystkich gier i na swoich platformach."},
            {key: "findSeries", label: "Szukaj serii jeszcze raz",
             help: AppState.phase === "offline" ? "Serie podaje serwer, a teraz nie ma z nim połączenia."
                                                : "Pobiera wszystkie serie z serwera i jeszcze raz szuka serii gier ze Steama. Twoje własne poprawki zostają."},
            {key: "kinds", label: "Ukryte rodzaje gier", opens: true, value: hiddenKinds.length + " z " + kinds.length,
             help: "Dema, wersje beta, hacki i podobne. Gra z choć jedną zwykłą wersją zostaje na liście."},
            {key: "languages", label: "Moje języki", opens: true,
             value: languages.map(function (l) { return AppState.languageName(l) }).join(", "),
             help: "Pierwszy jest główny: zaznacza się przy instalacji gier GOG i w nim są opisy, jeśli istnieją. Zapisane na koncie; zmiana wymaga połączenia z serwerem."},
            choice("account.regions", "regions", "Wydania gier na konsole", [["USA,World,Europe,Japan", "Najpierw USA"],
                   ["Europe,World,USA,Japan", "Najpierw Europa"], ["Japan,World,USA,Europe", "Najpierw Japonia"]],
                   "Które wydanie gry jest domyślne, gdy jest ich kilka. Dotyczy też gier już zainstalowanych bez własnego wyboru wersji. Zmiana wymaga połączenia z serwerem.")]},
        {key: "places", label: "Miejsce na gry", items: [
            folder("dir.games", "Gry komputerowe (GOG)", "Tu instalują się nowe gry GOG."),
            folder("dir.roms", "Gry na konsole i automaty", "Tu trafiają nowe ROM-y, każda platforma we własnym podfolderze.")]
            .concat(page.handheld ? [
                folder("dir.retroarch", "Folder RetroArch", "Tu dopisują się brakujące pliki BIOS, przy instalacji gry. Twoje pliki zostają bez zmian."),
                folder("dir.ps2", "Folder ArmSX2 (PS2)", "Program zapamiętuje, gdzie emulator trzyma zapisy gier z PS2.")] : [])},
        {key: "updates", label: "Aktualizacje", items: [
            AppState.newVersion !== ""
                ? {key: "program", label: "Zainstaluj nową wersję programu", opens: true, value: AppState.newVersion,
                   help: "Masz wersję " + AppState.programVersion + ". Program pobierze nową z serwera i uruchomi się ponownie."}
                : {key: "programVersion", label: "Wersja programu", value: AppState.programVersion,
                   help: "Nowe wersje pobierają się z Twojego serwera EmuStart. Program sam sprawdza je raz na dobę."},
            choice("updates.check_interval", "interval", "Sprawdzanie aktualizacji", [["daily", "Codziennie"], ["weekly", "Co tydzień"]],
                   "Jak często program szuka nowych wersji gier."),
            choice("updates.apply_policy", "policy", "Nowe wersje gier", [["ask", "Pytaj przed instalacją"], ["auto", "Instaluj automatycznie"]],
                   "Co zrobić, gdy jest nowa wersja zainstalowanej gry."),
            {key: "check", label: "Sprawdź aktualizacje teraz", help: AppState.updatesSummary}]},
        {key: "player", label: "Konto i serwer", items: [
            {key: "changePlayer", label: "Zmień albo dodaj gracza", opens: true, value: player.name || "",
             help: playerBusy + "Program uruchomi się od nowa i zapyta, kto gra. Każdy ma własne konto, zapisy, grafiki, serie i wygląd. Gry i emulatory są wspólne."},
            player.pin ? {key: "clearPin", label: "Usuń PIN", opens: true, help: "Program zapyta o obecny PIN i przestanie pytać o niego przy starcie."}
                       : {key: "setPin", label: "Ustaw PIN", opens: true,
                          help: "Program zapyta o PIN przed wczytaniem tego gracza. To ochrona przed pomyłką i ciekawością domowników, nie przed kimś, kto ma dostęp do plików komputera."}]
            .concat(player.others > 0 ? [{key: "removePlayer", label: "Usuń gracza z tego komputera", opens: true,
                help: playerBusy + "Usuwa jego ustawienia i klucze z tego komputera. Konto na serwerze, gry i zapisy zostają."}] : [])
            .concat([
            {key: "connection", label: "Połączenie z serwerem", value: AppState.phase === "offline" ? "brak" : "działa",
             help: AppState.phase === "offline" ? "Program sam ponawia próbę co kilka minut. Wybierz ten wiersz, żeby spróbować teraz. Zainstalowane gry działają bez serwera."
                                                : "Program jest połączony z serwerem EmuStart."},
            {key: "addDevice", label: "Dodaj inne urządzenie", opens: true,
             help: AppState.phase === "ready" ? "Pokazuje jednorazowy kod QR i link dla telefonu, tabletu albo drugiego komputera. Jeśli masz włączone przenoszenie kluczy, nowe urządzenie dostanie je automatycznie."
                                              : "Wymaga połączenia z serwerem."},
            {key: "reconnect", label: "Połącz z serwerem od nowa", opens: true,
             help: "Otwiera ekran łączenia. Potrzebny jest nowy link ze strony serwera."}])},
        {key: "achievements", label: "Osiągnięcia", items: (raUser === ""
            ? [{key: "raLogin", label: "Zaloguj do RetroAchievements", opens: true, help: raHelp("Zdobywaj osiągnięcia w grach na emulatorach RetroArch, DuckStation, PCSX2 i Dolphin.")}]
                .concat((AppState.achievements.found || []).map(function (f) {
                    return {key: "raUse", family: f.family, label: "Użyj konta z " + f.label, value: f.user,
                            help: raHelp("To konto jest już wpisane w emulatorze. EmuStart użyje go we wszystkich.")} }))
            : [{key: "raAccount", label: "Konto", value: raUser,
                help: raHelp("Osiągnięcia działają dla wydań gier, które zna serwis. Tłumaczenia i rzadkie wersje często ich nie mają.")},
               choice("achievements.hardcore", "hardcore", "Tryb bez szybkich zapisów (hardcore)", [["0", "Wyłączony"], ["1", "Włączony"]],
                      "Osiągnięcia są więcej warte, ale w grze nie da się wczytywać stanów. Dotyczy następnej uruchomionej gry."),
               {key: "raLogout", label: "Wyloguj", help: raHelp("Usuwa konto z tego komputera. Osiągnięcia zostają w serwisie.")}])},
        {key: "deck", label: "Deck", items: [
            choice("deck.enabled", "deck", "Deck – szybki pasek gier", [["0", "Wyłączony"], ["1", "Włączony"]],
                   "Pasek u góry pulpitu z zainstalowanymi grami. Najedź na niego, a rozwinie się panel; dwuklik uruchamia grę. "
                   + "Zamknięcie okna programu chowa je wtedy do ikony przy zegarze. W trybie telewizora Deck się nie pokazuje.")]
            .concat(AppState.settings.deck === "1" && !AppState.tv ? [{key: "deckGroups", label: "Grupy Decka", opens: true,
                help: "Kolejność, widoczność i nazwy zakładek. Wygląd i wymiary są w menu pod prawym przyciskiem na pasku Decka."},
               {key: "autostart", label: "Uruchamiaj z Windows", cycles: true, values: [["0", "Nie"], ["1", "Tak"]],
                index: AppState.autostart ? 1 : 0, value: AppState.autostart ? "Tak" : "Nie",
                help: "Po zalogowaniu pojawia się sam Deck, a okno programu zostaje schowane."}] : [])},
        {key: "advanced", label: "Zaawansowane", items: [
            {group: "Emulatory", key: "platformEmus", label: "Emulatory platform", opens: true,
             help: "Emulator dla wszystkich gier danej platformy. Każdy gracz wybiera swój. Wybór przy pojedynczej grze jest ważniejszy."},
            {group: "Emulatory", key: "emuSettings", label: "Przywróć poprzednie ustawienia", opens: true,
             help: "Każdy gracz ma własne ustawienia emulatorów, te same na wszystkich swoich komputerach. Zapisują się po każdej grze. "
                   + "Ekran, dźwięk i foldery zostają osobne dla komputera. Jeśli jakaś zmiana coś zepsuła, wybierz wersję sprzed niej."},
            choice("xenia.full_version", "xeniaFull", "Pełna wersja gier Xbox 360 ze sklepu", [["0", "Wyłączona"], ["1", "Włączona"]],
                   "Bez tego gry ze sklepu mogą uruchamiać się jako wersje próbne. Włącz, jeśli masz kupione pełne wersje. Dotyczy następnej uruchomionej gry.")]
            .concat(AppState.artSources.map(function (s, i) {
            return {key: "art", start: i, group: "Dodatkowe grafiki (opcjonalne)", label: s.label, opens: true, value: s.ready ? "połączone" : "niepołączone", help: s.about + " Niepotrzebne do grania: gry mają już grafiki z serwera."} }))
            .concat([{key: "art", start: AppState.artSources.length, group: "Dodatkowe grafiki (opcjonalne)", label: "Klucze na innych komputerach", opens: true,
                      value: ({on: "włączone", waiting: "włączone", locked: "czekają na kod", conflict: "wybierz klucz", suspicious: "wymaga uwagi"})[AppState.vault.state] || "wyłączone",
                      help: "Klucze serwisów wpisane raz działają na wszystkich Twoich komputerach. Nowy komputer wczyta je po podaniu kodu odzyskiwania."}])},
        {key: "help", label: "Pomoc", items: [
            {key: "copyProblems", label: "Kopiuj szczegóły dla administratora", value: copied ? "skopiowane" : "",
             help: "Kopiuje wersję programu i ostatnie błędy, bez haseł, kluczy i nazwy konta Windows. Wklej je w wiadomości do osoby, która prowadzi serwer."}]
            .concat(AppState.problems.length === 0 ? [{key: "noProblems", group: "Ostatnie błędy", label: "Nie było żadnych błędów"}]
                : AppState.problems.map(function (p) {
                    return {key: "problem", group: "Ostatnie błędy", label: p.text, value: new Date(p.at).toLocaleString(Qt.locale("pl_PL"), "d MMM, HH:mm"), help: p.text} }))},
        {key: "exit", label: "Wyjdź z EmuStart", items: []}
    ]

    function choice(key, field, label, values, help) {
        var i = Math.max(0, values.findIndex(function (v) { return v[0] === AppState.settings[field] }))
        return {key: key, label: label, cycles: true, values: values, index: i, value: values[i][1], help: help}
    }
    function raHelp(text) {
        return text + (AppState.achievements.message ? "\n\n" + AppState.achievements.message : "")
    }
    function folder(key, label, help) {
        var f = AppState.folders[key] || ({})
        return {key: key, label: label, opens: true, value: f.path || "",
                help: help + (f.path ? "\n\n" + f.path : "") + (f.free >= 0 ? "\nWolne miejsce: " + (f.free / 1e9).toLocaleString(Qt.locale("pl_PL"), "f", 1) + " GB" : "")
                      + (AppState.folders.message ? "\n\n" + AppState.folders.message : "")
                      + (AppState.tv && !page.handheld ? "\n\nInny folder wskażesz w widoku komputerowym." : "")}
    }
    function apply(o, value) {
        if (o.key === "profile" && value === "tv" && !AppState.tv) askingTv = true
        else if (o.key === "autostart") AppState.autostart = value === "1"
        else AppState.setSetting(o.key, value)
    }
    function movePad(o, index) {
        list.currentIndex = Math.max(0, Math.min(rows.length - 1, index))
        AppState.movePad(o.pad, index)
    }
    function press(o) {
        if (o.pad) { movePad(o, 0); return }
        if (o.values) picking = o
        else if (o.key === "systems") choosingSystems = true
        else if (o.key === "queue") queueing = true
        else if (o.key === "deckGroups") deckGroupsRequested()
        else if (o.key === "connection") { if (AppState.phase === "offline") AppState.connectNow() }
        else if (o.key === "copyProblems") { AppState.copyProblems(); copied = true }
        else if (o.key === "series") choosingSeries = true
        else if (o.key === "kinds") choosingKinds = true
        else if (o.key === "languages") choosingLanguages = true
        else if (o.key === "art") { artStart = o.start; editingArt = true }
        else if (o.key === "raLogin") loggingIn = true
        else if (o.key === "changePlayer") { if (playerBusy === "") AppState.changePlayer() }
        else if (o.key === "setPin") settingPin = true
        else if (o.key === "platformEmus") { AppState.openSystemEmulators(); choosingPlatforms = true }
        else if (o.key === "emuSettings") { AppState.openEmuSettings(); choosingEmu = true }
        else if (o.key === "clearPin") clearingPin = true
        else if (o.key === "removePlayer") removingPlayer = playerBusy === ""
        else if (o.key === "raUse") { list.currentIndex = 0; AppState.raUse(o.family) }
        else if (o.key === "raLogout") { list.currentIndex = 0; AppState.raLogout() }
        else if (o.key === "check") AppState.checkUpdatesNow()
        else if (o.key === "findSeries") AppState.findSeries()
        else if (o.key === "program") programRequested()
        else if (o.key === "addDevice") { if (AppState.phase === "ready") { AppState.createDeviceEnroll(); addingDevice = true } }
        else if (o.key === "reconnect") reconnect()
        else if (o.key.startsWith("dir.") && page.handheld && !(AppState.folders[o.key] || ({})).custom) browsingKey = o.key
        else if (o.key.startsWith("dir.")) folderKey = o.key
    }
    function cycle(o, step) {
        if (o.pad) { movePad(o, list.currentIndex + step); return }
        apply(o, o.values[(o.index + step + o.values.length) % o.values.length][0])
    }
    function saveSystems(shown) {
        AppState.showSystems(shown)
        choosingSystems = false
    }
    function letter(name) {
        var c = name.normalize("NFD").charAt(0).toUpperCase()
        return c.toLowerCase() !== c ? c : "#"
    }
    function reconnect() { page.closed(); AppState.startEnroll() }
    function show(i) {
        section = Math.max(0, Math.min(sections.length - 1, i))
        list.currentIndex = 0
        if (rows.length === 0) inRows = false
    }
    function enter() {
        if (sections[section].key === "exit") exitRequested()
        else if (rows.length > 0) inRows = true
    }
    onLoggingInChanged: if (!loggingIn) forceActiveFocus()
    onSettingPinChanged: if (!settingPin) forceActiveFocus()
    onChoosingEmuChanged: if (!choosingEmu && restoringEmu === null) forceActiveFocus()
    onRestoringEmuChanged: if (restoringEmu === null) forceActiveFocus()
    property bool choosingPlatforms: false
    property var platform: null  // {id, label} platformy, której emulator się wybiera
    property int platformRow: 0
    onChoosingPlatformsChanged: if (!choosingPlatforms) forceActiveFocus()
    onRemovingPlayerChanged: if (!removingPlayer) forceActiveFocus()
    onEditingArtChanged: if (!editingArt) forceActiveFocus()
    onChoosingSystemsChanged: if (!choosingSystems) forceActiveFocus()
    onChoosingKindsChanged: if (!choosingKinds) forceActiveFocus()
    onChoosingSeriesChanged: if (!choosingSeries) forceActiveFocus()
    onChoosingLanguagesChanged: if (!choosingLanguages) forceActiveFocus()
    Component.onCompleted: {
        AppState.openFolders()
        var at = sections.findIndex(function (s) { return s.key === startSection })
        if (at >= 0) { show(at); enter() }
        forceActiveFocus()
    }

    Keys.onPressed: (event) => {
        var a = Input.action(event)
        switch (a) {
        case "up": case "down":
            var step = a === "down" ? 1 : -1
            if (inRows) list.currentIndex = Math.max(0, Math.min(rows.length - 1, list.currentIndex + step))
            else show(section + step)
            break
        case "left": case "right":
            if (!inRows) { if (a === "right" && rows.length > 0) enter() }
            else if (option && option.cycles) cycle(option, a === "right" ? 1 : -1)
            else if (a === "left") inRows = false
            break
        case "prev": show(section - 1); break
        case "next": show(section + 1); break
        case "accept": if (inRows) { if (option) press(option) } else enter(); break
        case "back": if (inRows && !Theme.finger) inRows = false; else page.closed(); break
        case "menu": page.closed(); break
        default: return
        }
        event.accepted = true
    }

    Backdrop { anchors.fill: parent }

    Item {
        id: safe
        anchors.fill: parent
        anchors.margins: AppState.touch ? 20 : AppState.tv ? parent.height * 0.05 : 40
        anchors.topMargin: AppState.touch ? 68 : anchors.margins
        readonly property real gap: page.size * 1.2
        readonly property bool wide: !AppState.touch && width > page.size * 48  // jest miejsce na wyjaśnienie obok opcji
        readonly property bool narrow: AppState.tv && width < page.size * 34  // telefon i mały tablet w pionie: działy nad opcjami

        Text {
            id: heading
            x: page.size
            text: "USTAWIENIA"
            visible: !AppState.touch
            color: Theme.accentPixel
            font.family: Theme.displayFont
            font.pixelSize: page.size * 1.6
            textFormat: Text.PlainText
        }
        Flickable {
            id: tabs
            objectName: "sectionTabs"
            anchors.top: AppState.touch ? parent.top : heading.bottom
            anchors.topMargin: AppState.touch ? Math.max(0, page.topCard - safe.y + 8) : Math.max(page.size, page.topCard - safe.y - heading.height + page.size * 0.5)
            height: safe.narrow ? (hints.y - y) * 0.4 : hints.y - y - (Theme.finger ? 0 : page.size)
            width: safe.narrow ? safe.width : page.size * (safe.wide ? 16 : 12)
            contentHeight: tabColumn.height
            clip: contentHeight > height
            boundsBehavior: Flickable.StopAtBounds
            interactive: AppState.pointer
            // Wybrany dział zawsze widoczny, także w niskim oknie.
            function follow() {
                var row = tabColumn.children[page.section]
                if (row) contentY = Math.max(0, Math.min(Math.max(0, contentHeight - height), Math.max(row.y + row.height - height, Math.min(contentY, row.y))))
            }
            onHeightChanged: follow()
            onContentHeightChanged: follow()
            Connections { target: page; function onSectionChanged() { tabs.follow() } }
            Column {
            id: tabColumn
            width: tabs.width
            spacing: page.size * 0.25
            Repeater {
                model: page.sections.length
                MenuRow {
                    required property int index
                    objectName: "section_" + page.sections[index].key
                    width: tabs.width
                    size: page.size
                    label: page.sections[index].label
                    focused: page.section === index && !page.inRows
                    selected: page.section === index
                    onActivated: { page.show(index); page.inRows = false; if (page.sections[index].key === "exit") page.enter() }
                }
            }
            }
        }
        Rectangle {
            id: line
            x: safe.narrow ? 0 : tabs.width + safe.gap
            y: safe.narrow ? tabs.y + tabs.height + page.size * 0.5 : tabs.y
            width: safe.narrow ? safe.width : 1
            height: safe.narrow ? 1 : tabs.height
            color: Theme.surfaceRaised
            visible: !AppState.touch
        }
        Rectangle {
            visible: AppState.touch
            x: list.x - 8
            y: list.y - 8
            width: safe.width - x
            height: safe.height - y
            radius: 14
            color: Qt.rgba(Theme.surface.r, Theme.surface.g, Theme.surface.b, 0.87)
        }
        MenuList {
            id: list
            objectName: "settingsList"
            anchors.left: safe.narrow ? parent.left : line.right
            anchors.leftMargin: safe.narrow ? 0 : safe.gap
            anchors.right: safe.wide ? help.left : parent.right
            anchors.rightMargin: safe.wide ? safe.gap : 0
            anchors.top: safe.narrow ? line.bottom : tabs.top
            anchors.topMargin: safe.narrow ? page.size * 0.5 : 0
            anchors.bottom: safe.wide ? line.bottom : help.top
            size: page.size
            items: page.rows
            active: page.inRows
            onActivated: (index) => { page.inRows = true; page.press(page.rows[index]) }
        }
        Column {
            id: help
            width: safe.wide ? page.size * 15 : list.width
            x: safe.wide ? safe.width - width : list.x
            y: safe.wide ? tabs.y : safe.narrow ? hints.y - page.size - height : line.y + line.height - height
            spacing: page.size * 0.5
            Text {
                width: parent.width
                visible: safe.wide && text !== ""
                wrapMode: Text.WordWrap
                text: page.described ? page.described.label : ""
                color: Theme.text
                font.family: Theme.bodyFont
                font.weight: Font.DemiBold
                font.pixelSize: page.size * 1.15
                textFormat: Text.PlainText
            }
            Text {
                objectName: "help"
                width: parent.width
                wrapMode: Text.WordWrap
                lineHeight: 1.2
                text: page.described ? page.described.help || "" : ""
                color: Theme.textMuted
                font.family: Theme.bodyFont
                font.pixelSize: page.size * 0.92
                textFormat: Text.PlainText
            }
        }
        ActionButton {
            objectName: "settingsBack"
            visible: !AppState.tv
            anchors.right: parent.right
            anchors.verticalCenter: heading.verticalCenter
            primary: false
            size: page.size
            text: "Wróć do biblioteki"
            onActivated: page.closed()
        }
        HintsBar {
            id: hints
            x: page.size
            anchors.bottom: parent.bottom
            textSize: page.size
            hints: !AppState.tv || Theme.finger ? [] : [{button: "A", label: page.option && page.option.pad ? "Na początek" : page.option && page.option.cycles ? "Zmień" : "Wybierz"},
                                        {button: "LB RB", label: "Dział"}, {button: "B", label: "Wróć"}]
        }
    }

    TouchBar { visible: AppState.touch; width: parent.width; title: "Ustawienia" }

    Loader {
        objectName: "valuesLoader"
        anchors.fill: parent
        active: page.picking !== null
        sourceComponent: MoreMenu {
            size: page.size
            title: page.picking.label.toUpperCase()
            note: page.picking.help || ""
            items: page.picking.values.map(function (v, i) { return {key: v[0], label: v[1], value: i === page.picking.index ? "wybrane" : ""} })
            Component.onCompleted: current = page.picking.index
            onChosen: (key) => { var o = page.picking; page.picking = null; page.apply(o, key) }
            onClosed: page.picking = null
        }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        objectName: "folderLoader"
        anchors.fill: parent
        active: page.folderKey !== ""
        sourceComponent: MoreMenu {
            readonly property var place: AppState.folders[page.folderKey] || ({})
            size: page.size
            title: page.folderKey === "dir.games" ? "GRY KOMPUTEROWE" : "GRY NA KONSOLE"
            note: (place.path || "") + "\n\nZmiana dotyczy nowych gier. Dotychczasowe gry i zapisy zostają tam, gdzie są."
            items: (page.handheld ? [{key: "choose", label: "Zmień folder", opens: true}] : AppState.tv ? [] : [{key: "choose", label: "Zmień folder", opens: true}, {key: "show", label: "Otwórz folder"}])
                .concat(place.custom ? [{key: "default", label: "Przywróć domyślny"}] : [])
                .concat(AppState.tv && !place.custom ? [{key: "", label: "Folder domyślny"}] : [])
            onChosen: (key) => {
                var folder = page.folderKey
                page.folderKey = ""
                if (key === "choose" && page.handheld) page.browsingKey = folder
                else if (key === "choose") AppState.chooseFolder(folder)
                else if (key === "show") AppState.showFolder(folder)
                else if (key === "default") AppState.setSetting(folder, folder === "dir.games" ? "games" : "roms")
            }
            onClosed: page.folderKey = ""
        }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        objectName: "browseLoader"
        anchors.fill: parent
        active: page.browsingKey !== ""
        sourceComponent: FolderBrowser {
            size: page.size
            start: (AppState.folders[page.browsingKey] || ({})).path || ""
            onPicked: (path) => { var key = page.browsingKey; page.browsingKey = ""; AppState.setSetting(key, path) }
            onClosed: page.browsingKey = ""
        }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        objectName: "tvLoader"
        anchors.fill: parent
        active: page.askingTv
        sourceComponent: OptionsDialog {
            size: page.size
            title: "Włączyć widok telewizora?"
            note: "To pełny ekran sterowany padem albo klawiaturą: strzałki wybierają, Enter otwiera, Esc wraca, F10 otwiera ustawienia. "
                  + "Do widoku komputerowego wrócisz w ustawieniach albo klikając myszą dwa razy."
            allowEmpty: true
            confirmText: "WŁĄCZ"
            onConfirmed: { page.askingTv = false; AppState.setSetting("profile", "tv") }
            onCanceled: page.askingTv = false
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
    }
    Loader {
        id: artLoader
        anchors.fill: parent
        active: page.editingArt
        focus: active
        sourceComponent: ArtSources { size: page.size; start: page.artStart; onClosed: page.editingArt = false }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        objectName: "pinLoader"
        anchors.fill: parent
        active: page.settingPin
        focus: active
        sourceComponent: PinDialog {
            size: page.size
            title: "NOWY PIN"
            note: "4–8 cyfr. Gdy program odrzuci PIN, wpisz go jeszcze raz. Zapomnianego PIN-u nie da się odczytać: na ekranie wyboru trzeba wtedy usunąć gracza i dodać go od nowa."
            confirmText: "ZAPISZ"
            onEntered: (pin) => { AppState.setPin(pin); page.settingPin = false }
            onCanceled: page.settingPin = false
        }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        id: clearPinLoader
        property bool sent: false  // komunikat dopiero po wpisaniu, nie z poprzedniego razu
        objectName: "clearPinLoader"
        anchors.fill: parent
        active: page.clearingPin
        focus: active
        sourceComponent: PinDialog {
            size: page.size
            title: "OBECNY PIN"
            message: clearPinLoader.sent ? AppState.playersMessage : ""
            confirmText: "USUŃ PIN"
            onEntered: (pin) => { clearPinLoader.sent = true; AppState.setPin("", pin) }
            onCanceled: page.clearingPin = false
        }
        onLoaded: { sent = false; item.forceActiveFocus() }
    }
    Loader {
        objectName: "removePlayerLoader"
        anchors.fill: parent
        active: page.removingPlayer
        sourceComponent: OptionsDialog {
            size: page.size
            title: "Usunąć gracza " + (page.player.name || "") + " z tego komputera?"
            note: "Znikną jego ustawienia, klucze serwisów i konto RetroAchievements na tym komputerze. Konto na serwerze, gry i zapisy zostają."
            allowEmpty: true
            careful: true
            confirmText: "USUŃ"
            onConfirmed: { page.removingPlayer = false; AppState.removePlayer() }
            onCanceled: page.removingPlayer = false
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
    }
    Loader {
        id: raLoader
        objectName: "raLoader"
        anchors.fill: parent
        active: page.loggingIn
        sourceComponent: AchievementsLogin { size: page.size; onClosed: page.loggingIn = false }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        anchors.fill: parent
        active: page.queueing
        sourceComponent: QueueMenu { size: page.size; onDismissed: page.queueing = false }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        anchors.fill: parent
        active: page.choosingSystems
        sourceComponent: OptionsDialog {
            size: page.size
            title: "Widoczne systemy"
            note: "Odznaczone systemy znikają z biblioteki na tym komputerze. Zainstalowane gry zostają na dysku."
            sections: [{id: "systems", title: "Systemy i sklepy", items: AppState.systems.map(function (s) {
                return {key: s.key, label: s.label + "  (" + s.games + ")"} })}]
            chosen: ({systems: AppState.systems.filter(function (s) { return s.shown }).map(function (s) { return s.key })})
            confirmText: "ZAPISZ"
            onConfirmed: (chosen) => page.saveSystems(chosen.systems || [])
            onCanceled: page.choosingSystems = false
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
    }
    Loader {
        anchors.fill: parent
        active: page.choosingPlatforms && page.platform === null
        sourceComponent: MoreMenu {
            readonly property var platforms: AppState.systemEmulators.items || []
            objectName: "platformList"
            size: page.size
            title: "EMULATORY PLATFORM"
            hints: [{button: "A", label: "Zmień"}, {button: "LT RT", label: "Litera"}, {button: "B", label: "Zamknij"}]
            items: platforms.length > 0 ? platforms.map(function (s, i) {
                       var o = s.options.find(function (x) { return x.key === s.choice })
                       return {key: String(i), label: s.label, value: o ? o.label : "Automatycznie", group: page.letter(s.label)} })
                   : [{key: "", label: AppState.systemEmulators.message || (AppState.systemEmulators.items ? "Na serwerze nie ma jeszcze gier." : "Wczytywanie…")}]
            onItemsChanged: current = Math.min(page.platformRow, items.length - 1)
            onChosen: (key) => { if (key !== "") { page.platformRow = Number(key); page.platform = platforms[key] } }
            onClosed: { page.platformRow = 0; page.choosingPlatforms = false }
        }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        anchors.fill: parent
        active: page.platform !== null
        sourceComponent: PlatformMenu {
            size: page.size
            emulatorOnly: true
            platform: "sys:" + page.platform.id
            label: page.platform.label
            onClosed: page.platform = null
        }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        anchors.fill: parent
        active: page.choosingSeries
        sourceComponent: SeriesPicker { size: page.size; onClosed: page.choosingSeries = false }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        objectName: "emuLoader"
        anchors.fill: parent
        active: page.choosingEmu
        sourceComponent: MoreMenu {
            readonly property var versions: AppState.emuSettings.items || []
            size: page.size
            title: "PRZYWRÓĆ USTAWIENIA"
            items: versions.length > 0 ? versions.map(function (v, i) {
                       return {key: String(i), label: new Date(v.at).toLocaleString(Qt.locale("pl_PL"), "d MMM yyyy, HH:mm"), value: v.device, group: v.label} })
                   : [{key: "", label: AppState.emuSettings.message || (AppState.emuSettings.items ? "Nie ma jeszcze poprzednich wersji." : "Wczytywanie…")}]
            onChosen: (key) => {
                if (key === "") return
                page.restoringEmu = versions[key]
                page.choosingEmu = false
            }
            onClosed: page.choosingEmu = false
        }
        onLoaded: item.forceActiveFocus()
    }
    Loader {
        objectName: "restoreEmuLoader"
        anchors.fill: parent
        active: page.restoringEmu !== null
        sourceComponent: OptionsDialog {
            readonly property var version: page.restoringEmu || ({})
            size: page.size
            title: "Przywrócić ustawienia " + version.label + "?"
            note: "Wrócą ustawienia z " + new Date(version.at).toLocaleString(Qt.locale("pl_PL"), "d MMMM yyyy, HH:mm")
                  + " dla wszystkich gier w tym emulatorze. Zapisy gier się nie zmienią."
            allowEmpty: true
            careful: true
            confirmText: "PRZYWRÓĆ"
            onConfirmed: { AppState.restoreEmuSettings(version.family, version.id); page.restoringEmu = null }
            onCanceled: page.restoringEmu = null
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
    }
    Loader {
        anchors.fill: parent
        active: page.choosingLanguages
        sourceComponent: OptionsDialog {
            objectName: "languagesDialog"
            size: page.size
            title: "Moje języki"
            sections: [{id: "main", title: "Główny język", atLeastOne: true, single: true, items: page.allLanguages},
                       {id: "known", title: "Znam także", sideBySide: true, items: page.allLanguages}]
            chosen: ({main: page.languages.slice(0, 1), known: page.languages.slice(1)})
            confirmText: "ZAPISZ"
            onConfirmed: (chosen) => {
                var first = (chosen.main || [])[0]
                if (first) AppState.setSetting("account.languages", [first].concat((chosen.known || []).filter(function (l) { return l !== first })).join(","))
                page.choosingLanguages = false
            }
            onCanceled: page.choosingLanguages = false
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
    }
    Loader {
        anchors.fill: parent
        active: page.addingDevice
        sourceComponent: FocusScope {
            id: enrollDlg
            objectName: "deviceEnrollDialog"
            focus: true
            property int secondsLeft: AppState.deviceEnroll.expiresIn || 0
            readonly property var info: AppState.deviceEnroll
            Connections {
                target: AppState
                function onDeviceEnrollChanged() { enrollDlg.secondsLeft = AppState.deviceEnroll.expiresIn || 0 }
            }
            Timer {
                interval: 1000
                repeat: true
                running: enrollDlg.secondsLeft > 0
                onTriggered: enrollDlg.secondsLeft = Math.max(0, enrollDlg.secondsLeft - 1)
            }
            Keys.onPressed: (event) => {
                if (Input.action(event) === "back") { page.addingDevice = false; event.accepted = true }
            }
            Rectangle { anchors.fill: parent; color: Theme.background; opacity: 0.72 }
            MouseArea { anchors.fill: parent; onClicked: page.addingDevice = false }
            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width * 0.9, page.size * 34)
                height: col.implicitHeight + page.size * 3
                color: Theme.surface
                radius: page.size * 0.6
                border.color: Theme.surfaceRaised
                border.width: 2
                MouseArea { anchors.fill: parent }
                Column {
                    id: col
                    anchors.centerIn: parent
                    width: parent.width - page.size * 3
                    spacing: page.size * 0.8
                    Text {
                        width: parent.width
                        text: "DODAJ INNE URZĄDZENIE"
                        color: Theme.accentPixel
                        font.family: Theme.displayFont
                        font.pixelSize: page.size * 1.25
                        textFormat: Text.PlainText
                    }
                    Text {
                        width: parent.width
                        wrapMode: Text.WordWrap
                        color: Theme.textMuted
                        font.family: Theme.bodyFont
                        font.pixelSize: page.size * 0.92
                        textFormat: Text.PlainText
                        text: enrollDlg.info.busy ? "Przygotowuję jednorazowy kod…"
                            : enrollDlg.info.error ? enrollDlg.info.error
                            : "Zeskanuj kod QR na nowym urządzeniu albo skopiuj link. Kod jest jednorazowy."
                    }
                    Rectangle {
                        visible: !enrollDlg.info.busy && !enrollDlg.info.error && (enrollDlg.info.qr || "") !== ""
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: page.size * 10
                        height: width
                        color: "#ffffff"
                        radius: page.size * 0.3
                        Image {
                            anchors.fill: parent
                            anchors.margins: page.size * 0.3
                            source: enrollDlg.info.qr || ""
                            smooth: false
                            fillMode: Image.PreserveAspectFit
                        }
                    }
                    Text {
                        visible: !enrollDlg.info.busy && !enrollDlg.info.error && (enrollDlg.info.uri || "") !== ""
                        width: parent.width
                        wrapMode: Text.WrapAnywhere
                        maximumLineCount: 3
                        elide: Text.ElideRight
                        color: Theme.text
                        font.family: "Consolas"
                        font.pixelSize: page.size * 0.8
                        textFormat: Text.PlainText
                        text: enrollDlg.info.uri || ""
                    }
                    Text {
                        visible: !enrollDlg.info.busy && !enrollDlg.info.error && (enrollDlg.info.uri || "") !== ""
                        width: parent.width
                        color: Theme.textMuted
                        font.family: Theme.bodyFont
                        font.pixelSize: page.size * 0.85
                        textFormat: Text.PlainText
                        text: enrollDlg.secondsLeft > 0
                            ? "Ważny jeszcze " + Math.floor(enrollDlg.secondsLeft / 60) + ":" + String(enrollDlg.secondsLeft % 60).padStart(2, "0")
                            : "Kod wygasł — wygeneruj nowy."
                    }
                    ButtonRow {
                        spacing: page.size * 0.8
                        ActionButton {
                            id: copyBtn
                            visible: !enrollDlg.info.busy && !enrollDlg.info.error && (enrollDlg.info.uri || "") !== ""
                            text: "KOPIUJ LINK"
                            size: page.size
                            onActivated: AppState.copyDeviceEnrollUri()
                        }
                        ActionButton {
                            id: refreshBtn
                            primary: false
                            enabled: !enrollDlg.info.busy
                            text: "NOWY KOD"
                            size: page.size
                            onActivated: AppState.createDeviceEnroll()
                        }
                        ActionButton {
                            id: closeBtn
                            primary: false
                            text: "ZAMKNIJ"
                            size: page.size
                            onActivated: page.addingDevice = false
                        }
                    }
                }
            }
            Component.onCompleted: (copyBtn.visible ? copyBtn : closeBtn).forceActiveFocus()
        }
    }
    Loader {
        anchors.fill: parent
        active: page.choosingKinds
        sourceComponent: OptionsDialog {
            objectName: "kindsDialog"
            size: page.size
            title: "Ukryte rodzaje gier"
            note: "Zaznaczone rodzaje znikają z biblioteki na tym komputerze. Gra z choć jedną zwykłą wersją zostaje na liście."
            allowEmpty: true
            sections: [{id: "kinds", title: "Ukrywaj", items: page.kinds}]
            chosen: ({kinds: page.hiddenKinds})
            confirmText: "ZAPISZ"
            onConfirmed: (chosen) => { AppState.setSetting("library.hide", (chosen.kinds || []).join(",")); page.choosingKinds = false }
            onCanceled: page.choosingKinds = false
        }
        onLoaded: Qt.callLater(function () { if (item) item.focusStart() })
    }
}
