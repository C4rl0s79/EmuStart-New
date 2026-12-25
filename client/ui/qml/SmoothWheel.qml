import QtQuick

// Płynne przewijanie kółkiem myszy / touchpadem dla ListView, GridView i Flickable (bez szarpanego flick).
// WheelHandler nie jest Itemem — podpięty wprost do Flickable obejmuje cały widok bez reparentingu do contentItem.
WheelHandler {
    id: handler

    required property Flickable target
    property real stepPx: 140
    readonly property alias animating: anim.running
    property real destY: 0

    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
    blocking: false

    function stop() {
        anim.stop()
        if (handler.target)
            handler.destY = handler.target.contentY
    }

    // Zaznaczony wiersz zawsze w widoku, od razu: animacja Qt nie nadąża za przytrzymanym klawiszem (7-20).
    function follow() {
        handler.stop()
        if (handler.target.currentIndex >= 0)
            // Rząd wyższy od widoku: `Contain` nic wtedy nie robi.
            handler.target.positionViewAtIndex(handler.target.currentIndex,
                                               handler.target.cellHeight > handler.target.height ? GridView.Beginning : GridView.Contain)
    }
    // To samo dla elementu z fokusem w zwykłym Flickable.
    function reveal(item, margin) {
        handler.stop()
        var view = handler.target
        var y = item.mapToItem(view.contentItem, 0, 0).y
        if (y - margin < view.contentY)
            view.contentY = Math.max(0, y - margin)
        else if (y + item.height + margin > view.contentY + view.height)
            view.contentY = Math.max(0, Math.min(view.contentHeight - view.height, y + item.height + margin - view.height))
    }

    // Krótsza lista: numer zaznaczenia spoza niej nie wskazuje niczego, nie widać go i nie da się nic wybrać (8-4).
    readonly property Connections _shorter: Connections {
        target: handler.target
        ignoreUnknownSignals: true  // zwykły Flickable nie ma pozycji
        function onCountChanged() { Qt.callLater(handler.keepSelection) }  // Qt poprawia numer jeszcze po tym sygnale
    }
    function keepSelection() {
        if (handler.target && handler.target.count > 0 && handler.target.currentIndex >= handler.target.count)
            handler.target.currentIndex = 0
    }

    readonly property NumberAnimation _anim: NumberAnimation {
        id: anim
        target: handler.target
        property: "contentY"
        duration: 120
        easing.type: Easing.OutCubic
    }

    onWheel: (event) => {
        if (!handler.target || handler.target.contentHeight <= handler.target.height) {
            event.accepted = false
            return
        }
        var dy = event.pixelDelta.y !== 0
                 ? -event.pixelDelta.y
                 : -(event.angleDelta.y / 120.0) * handler.stepPx
        if (dy === 0) {
            event.accepted = false
            return
        }
        var minY = handler.target.originY
        var maxY = minY + Math.max(0, handler.target.contentHeight - handler.target.height)
        var baseY = anim.running ? handler.destY : handler.target.contentY
        handler.destY = Math.max(minY, Math.min(maxY, baseY + dy))
        anim.stop()
        anim.from = handler.target.contentY
        anim.to = handler.destY
        anim.start()
        event.accepted = true
    }
}
