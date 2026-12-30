import QtQuick
import QtQuick.Effects

// Miejsce w karuzeli: obrót i skala z toru (`FlowPath`) oraz odbicie na „podłodze”. Zawartość = kafelek.
Item {
    id: slot
    property real coverHeight
    property real gap: 0           // odstęp odbicia od kafelka
    property bool moving: false    // karuzela się przewija: odbicie stoi
    property bool mirrored: true
    property bool flat: false      // ekran dotykowy: sąsiedzi w osi środkowej okładki i wyraźniejsi
    default property alias content: holder.data
    readonly property real itemAngle: PathView.itemAngle ?? 0  // delegat usuwany: bez atrybutów ścieżki
    readonly property real itemScale: PathView.itemScale ?? 0
    z: PathView.itemZ ?? 0
    opacity: PathView.isCurrentItem ? 1.0 : flat ? 0.85 : 0.7

    // Skala od dolnej krawędzi okładki: okładki stoją na jednej „podłodze”, odbicia pod nimi.
    transform: [
        Scale {
            origin.x: slot.width / 2
            origin.y: slot.flat ? slot.coverHeight / 2 : slot.coverHeight
            xScale: slot.itemScale
            yScale: slot.itemScale
        },
        Rotation {
            origin.x: slot.width / 2
            origin.y: slot.coverHeight / 2
            axis { x: 0; y: 1; z: 0 }
            angle: slot.itemAngle
        }
    ]
    // Odbicie (5c-21): żywa kopia kafelka okładki (animacje też), lustrzana, zanikająca maską
    // przezroczystości — bez zamalowywania kolorem, więc pasuje do każdego tła hero. Przy przewijaniu
    // kopia stoi (wydajność). Bez GPU (renderowanie programowe) odbicia nie ma.
    ShaderEffectSource {
        id: mirror
        sourceItem: holder
        live: !slot.moving
        hideSource: false
        visible: false
    }
    Item {
        id: fade
        width: slot.width
        height: slot.coverHeight
        visible: false
        layer.enabled: true
        // Maska w układzie okładki przed odbiciem: dół okładki (po odbiciu tuż pod nią) najmocniej.
        Rectangle {
            anchors.fill: parent
            gradient: Gradient {
                GradientStop { position: 0.5; color: "transparent" }
                GradientStop { position: 1.0; color: "white" }
            }
        }
    }
    MultiEffect {
        id: reflection
        objectName: "reflection"
        y: slot.coverHeight + slot.gap
        width: slot.width
        height: slot.coverHeight
        visible: slot.mirrored && GraphicsInfo.api !== GraphicsInfo.Software
        source: mirror
        maskEnabled: true
        maskSource: fade
        // Środek 0,5 i rozmycie 1 = płynnie według przezroczystości maski; przy progu 0 Qt pomija maskę.
        maskThresholdMin: 0.5
        maskSpreadAtMin: 1.0
        opacity: 0.4
        // Lustro: dolna krawędź okładki u góry odbicia; zanika w 45% wysokości, więc mieści się nad tytułem.
        transform: Scale { origin.y: slot.coverHeight / 2; yScale: -1 }
    }
    Item {
        id: holder
        width: parent.width
        height: slot.coverHeight
    }
}
