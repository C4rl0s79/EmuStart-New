import QtQuick
import QtQuick.Effects
import QtQuick.Window

// Kafelek serii (8-6): ilustracja na całe pole 20:9, na niej logo gry, a bez logo nazwa serii.
// `bare` (8-12): samo logo albo nazwa, bez ilustracji i tła.
Item {
    id: tile

    property string title
    property string picture
    property string logo
    property bool focused: false
    property bool bare: false
    readonly property real corner: software ? 0 : height * 0.07
    readonly property bool software: GraphicsInfo.api === GraphicsInfo.Software

    Accessible.role: Accessible.ListItem
    Accessible.name: title
    scale: focused ? 1.04 : 1.0
    Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutCubic } }

    Item {
        id: scene
        objectName: "seriesScene"
        visible: !tile.bare
        anchors.fill: parent
        layer.enabled: !tile.software  // zaokrąglone rogi; bez GPU zostają proste
        layer.smooth: true
        layer.effect: MultiEffect {
            maskEnabled: true
            maskSource: mask
            maskThresholdMin: 0.5
            maskSpreadAtMin: 1.0
        }
        Rectangle { anchors.fill: parent; color: Theme.surfaceRaised }
        Image {
            objectName: "seriesPicture"
            anchors.fill: parent
            source: tile.bare ? "" : tile.picture
            sourceSize.width: Math.ceil(tile.width / 64) * 64
            fillMode: Image.PreserveAspectCrop
            asynchronous: true
        }
        Rectangle {  // logo i nazwa czytelne na każdej ilustracji
            anchors.fill: parent
            gradient: Gradient {
                GradientStop { position: 0.35; color: "transparent" }
                GradientStop { position: 1.0; color: Qt.rgba(Theme.background.r, Theme.background.g, Theme.background.b, 0.85) }
            }
        }
    }
    Item {
        id: mask
        anchors.fill: parent
        layer.enabled: true
        visible: false
        Rectangle { anchors.fill: parent; radius: tile.corner; antialiasing: true }
    }

    // Pole powierzchni logo jest stałe, więc szerokie i wysokie logo wyglądają na równie duże.
    Image {
        id: mark
        objectName: "seriesLogo"
        readonly property real ratio: implicitHeight > 0 ? implicitWidth / implicitHeight : 1
        readonly property real w: Math.min(Math.sqrt((tile.bare ? 0.65 : 0.42) * tile.width * tile.height * ratio),
                                         tile.width * (tile.bare ? 0.92 : 0.86), tile.height * (tile.bare ? 0.86 : 0.68) * ratio)
        width: w
        height: w / ratio
        x: (tile.width - width) / 2
        y: tile.bare ? (tile.height - height) / 2 : Math.min(tile.height * 0.62 - height / 2, tile.height * 0.92 - height)
        source: tile.logo
        sourceSize.width: Math.ceil(tile.width * 0.92 * Math.max(1, Screen.devicePixelRatio))
        visible: status === Image.Ready
        asynchronous: true
    }
    Text {
        objectName: "seriesName"
        visible: !mark.visible
        x: tile.width * 0.08
        y: tile.height * (tile.bare ? 0.26 : 0.44)
        width: tile.width * 0.84
        height: tile.height * 0.48
        text: tile.title.toUpperCase()
        color: Theme.text
        style: Text.Outline
        styleColor: Theme.background
        font.family: Theme.displayFont
        font.pixelSize: tile.height * 0.22
        fontSizeMode: Text.Fit
        minimumPixelSize: Math.max(12, tile.height * 0.08)
        wrapMode: Text.WordWrap
        elide: Text.ElideRight
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        textFormat: Text.PlainText
    }

    Rectangle {
        anchors.fill: parent
        radius: tile.corner
        color: "transparent"
        border.color: tile.focused ? Theme.focusRing : tile.bare ? "transparent" : Theme.surfaceRaised
        border.width: tile.focused ? Math.max(3, tile.height * 0.02) : 1
        antialiasing: true
    }
}
