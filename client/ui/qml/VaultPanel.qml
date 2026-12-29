import QtQuick

// Klucze na innych komputerach (8-65): część ekranu źródeł grafik. Fokusem steruje `ArtSources` przez `order`.
Column {
    id: panel

    property real size: 18
    readonly property var v: AppState.vault
    readonly property string mode: v.state || "unknown"
    readonly property bool busy: v.busy === true
    readonly property bool hasCode: (v.code || "") !== ""
    readonly property bool shared: ["on", "waiting", "conflict", "suspicious"].indexOf(mode) >= 0
    property bool deleting: false
    property bool acted: false  // przycisk z fokusem mógł zniknąć po zmianie stanu
    readonly property var order: {
        var out = [copy, saved]
        for (var i = 0; i < conflicts.count; ++i) {
            var row = conflicts.itemAt(i)
            if (row) out.push(row.mine, row.theirs)
        }
        return out.concat([code, join, start, renew, leave, remove, password, confirm, keep])
    }
    function focusFirst() {
        for (var i = 0; i < order.length; ++i)
            if (order[i].visible) { order[i].forceActiveFocus(); return true }
        return false
    }
    function act(f) {
        if (busy) return
        acted = true
        f()
        Qt.callLater(refocus)
    }
    function refocus() {
        if (acted && !Input.focused(order.filter(function (i) { return i.visible })) && focusFirst()) acted = false
    }
    onModeChanged: { deleting = false; code.text = ""; password.text = "" }
    Connections {
        target: AppState
        function onVaultChanged() { Qt.callLater(panel.refocus) }
    }

    spacing: size * 0.6

    component Label: Text {
        width: panel.width
        wrapMode: Text.WordWrap
        color: Theme.textMuted
        font.family: Theme.bodyFont
        font.pixelSize: panel.size
        textFormat: Text.PlainText
    }

    Label {
        text: "Klucze na innych komputerach"
        color: Theme.text
        font.pixelSize: panel.size * 1.2
    }
    Label {
        objectName: "vaultState"
        text: ({
            unknown: "Po połączeniu z serwerem możesz tu włączyć przenoszenie kluczy między swoimi komputerami.",
            off: "Wyłączone. Po włączeniu wpisujesz każdy klucz tylko raz, a nowy komputer wczyta je po podaniu kodu odzyskiwania. "
                 + "Serwer przechowuje klucze zaszyfrowane i nie zna kodu.",
            waiting: "Włączone. Zmiany trafią na pozostałe komputery po połączeniu z serwerem.",
            on: "Włączone. Nowy, zmieniony i usunięty klucz trafia na wszystkie Twoje komputery z włączonym przenoszeniem. "
                + "Jeśli ktoś obcy poznał kod odzyskiwania, usuń klucze z serwera, włącz przenoszenie od nowa i wymień klucze w serwisach.",
            locked: "Twoje klucze czekają na serwerze. Wpisz kod odzyskiwania, a wczytają się wszystkie. "
                    + "Klucze wpisane już na tym komputerze zostaną do nich dołączone.",
            missing: "Kluczy nie ma już na serwerze, bo zostały z niego usunięte. Na tym komputerze zostały.",
            conflict: "Ten sam klucz jest inny na dwóch komputerach albo na jednym został usunięty. Wybierz, co zostaje.",
            suspicious: "Kopia kluczy na serwerze jest starsza niż na tym komputerze albo uszkodzona, więc nic nie zostało zmienione. "
                        + "Tak bywa po przywróceniu serwera z kopii zapasowej. Usuń ją z serwera i włącz przenoszenie od nowa."
        })[panel.mode] || ""
    }

    Column {
        visible: panel.hasCode
        width: parent.width
        spacing: panel.size * 0.6
        Label { text: "Kod odzyskiwania"; color: Theme.text }
        Text {
            objectName: "vaultCode"
            width: parent.width
            wrapMode: Text.WordWrap
            text: panel.v.code || ""
            color: Theme.accentPixel
            font.family: "Consolas"
            font.pixelSize: panel.size * 1.4
            textFormat: Text.PlainText
        }
        Label {
            text: "Zapisz go w bezpiecznym miejscu poza tym komputerem. Będzie potrzebny na nowym komputerze. "
                  + "Później nie da się go zobaczyć, ale zawsze możesz ustawić nowy."
        }
        ButtonRow {
            spacing: panel.size
            ActionButton { id: copy; objectName: "vaultCopy"; visible: panel.hasCode; text: "KOPIUJ KOD"; size: panel.size; onActivated: AppState.copyVaultCode() }
            ActionButton { id: saved; objectName: "vaultSaved"; visible: panel.hasCode; primary: false; text: "KOD ZAPISANY"; size: panel.size; onActivated: panel.act(AppState.hideVaultCode) }
        }
    }

    Repeater {
        id: conflicts
        model: panel.mode === "conflict" ? panel.v.conflicts || [] : []
        Column {
            id: conflict
            required property var modelData
            required property int index
            readonly property Item mine: mineButton
            readonly property Item theirs: theirsButton
            width: panel.width
            spacing: panel.size * 0.6
            Label { text: conflict.modelData.label; color: Theme.text }
            ButtonRow {
                spacing: panel.size
                ActionButton {
                    id: mineButton
                    objectName: "vaultMine" + conflict.index
                    text: "ZOSTAW Z TEGO KOMPUTERA"
                    size: panel.size
                    onActivated: panel.act(function () { AppState.chooseVaultKey(conflict.modelData.name, true) })
                }
                ActionButton {
                    id: theirsButton
                    objectName: "vaultTheirs" + conflict.index
                    primary: false
                    text: "WEŹ Z INNEGO KOMPUTERA"
                    size: panel.size
                    onActivated: panel.act(function () { AppState.chooseVaultKey(conflict.modelData.name, false) })
                }
            }
        }
    }

    FormField {
        id: code
        objectName: "vaultCodeField"
        visible: panel.mode === "locked" && !panel.deleting
        width: Math.min(parent.width, 40 * panel.size)
        size: panel.size
        label: "Kod odzyskiwania"
    }
    ButtonRow {
        spacing: panel.size
        visible: !panel.deleting
        ActionButton {
            id: join
            objectName: "vaultJoin"
            visible: code.visible
            text: panel.busy ? "SPRAWDZAM…" : "PRZYWRÓĆ KLUCZE"
            size: panel.size
            onActivated: if (code.text.trim() !== "") panel.act(function () { AppState.joinVault(code.text) })
        }
        ActionButton {
            id: start
            objectName: "vaultStart"
            visible: (panel.mode === "off" || panel.mode === "missing") && !panel.deleting
            text: panel.busy ? "WŁĄCZAM…" : "WŁĄCZ"
            size: panel.size
            onActivated: panel.act(AppState.startVault)
        }
        ActionButton {
            id: renew
            objectName: "vaultRenew"
            visible: panel.mode === "on" && !panel.hasCode && !panel.deleting
            primary: false
            text: "NOWY KOD"
            size: panel.size
            onActivated: panel.act(AppState.renewVaultCode)
        }
        ActionButton {
            id: leave
            objectName: "vaultLeave"
            visible: panel.shared && !panel.deleting
            primary: false
            text: "WYŁĄCZ NA TYM KOMPUTERZE"
            size: panel.size
            onActivated: panel.act(AppState.leaveVault)
        }
        ActionButton {
            id: remove
            objectName: "vaultRemove"
            visible: ["on", "locked", "conflict", "suspicious"].indexOf(panel.mode) >= 0 && !panel.deleting
            primary: false
            text: "USUŃ Z SERWERA"
            size: panel.size
            onActivated: panel.act(function () { panel.deleting = true; password.forceActiveFocus() })
        }
    }
    Label {
        visible: panel.deleting
        text: "Klucze znikną z serwera i nie da się ich już stamtąd przywrócić. Na komputerach, które je mają, zostaną."
    }
    FormField {
        id: password
        objectName: "vaultPassword"
        visible: panel.deleting
        width: Math.min(parent.width, 40 * panel.size)
        size: panel.size
        password: true
        label: "Hasło do konta EmuStart"
    }
    ButtonRow {
        spacing: panel.size
        visible: panel.deleting
        ActionButton {
            id: confirm
            objectName: "vaultConfirm"
            visible: panel.deleting
            primary: false
            text: panel.busy ? "USUWAM…" : "USUŃ KLUCZE Z SERWERA"
            size: panel.size
            onActivated: if (password.text !== "") panel.act(function () { AppState.deleteVault(password.text); password.text = "" })
        }
        ActionButton {
            id: keep
            objectName: "vaultKeep"
            visible: panel.deleting
            text: "ZOSTAW"
            size: panel.size
            onActivated: { password.text = ""; panel.acted = true; panel.deleting = false; Qt.callLater(panel.refocus) }
        }
    }
    Label {
        objectName: "vaultMessage"
        visible: text !== ""
        text: panel.v.message || ""
        color: panel.v.failed ? Theme.warning : Theme.text
    }
}
