import QtQuick
import QtTest

TestCase {
    name: "ClientSmoke"
    when: windowShown

    function test_main_window_is_created() {
        var component = Qt.createComponent(Qt.resolvedUrl("../../client/qml/Main.qml"))
        compare(component.status, Component.Ready, component.errorString())

        var win = component.createObject(null)
        verify(win !== null, "Main.qml nie utworzyło okna")
        compare(win.title, "EmuStart")
        verify(win.width > 0 && win.height > 0, "okno ma zerowy rozmiar")
        tryVerify(function () { return win.visible }, 5000)
        win.destroy()
    }
}
