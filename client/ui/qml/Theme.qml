pragma Singleton
import QtQuick

// Tokeny marki (docs/brand-guidelines.md, assets/design-tokens.json): paleta „Las nocą”, Bungee i Press Start 2P
// tylko wersalikami i krótko, tekst ciągły w kroju systemowym.
QtObject {
    readonly property color background: "#0E1712"   // Noc leśna
    readonly property color surface: "#17261C"      // Igliwie
    readonly property color surfaceRaised: "#24402E" // Sosna
    readonly property color secondary: "#5E8C3F"    // Mech
    readonly property color accentPixel: "#9CC26A"  // Paproć
    readonly property color primary: "#F2C14E"      // Świetlik
    readonly property color warning: "#C8553D"      // Muchomor
    readonly property color text: "#E9EFE4"         // Mgła
    readonly property color textMuted: "#A9BCA3"    // Szałwia
    readonly property color primaryInk: "#0E1712"   // tekst na Świetliku (nazwa bez „on…”, to byłby handler)
    readonly property color focusRing: "#F2C14E"

    readonly property real tvText: 22  // tekst w trybie TV przy 1080p (brand-guidelines §3), dalej razy `tvScale`
    // Z mniejszego wymiaru: na ekranie 16:10 albo 3:2 sama wysokość dawała za duże litery (7-24).
    function tvScale(width, height) { return Math.min(width / 1920, height / 1080) }

    readonly property string displayFont: bungee.status === FontLoader.Ready ? bungee.name : bodyFont
    readonly property string pixelFont: pixel.status === FontLoader.Ready ? pixel.name : bodyFont
    readonly property string bodyFont: "Segoe UI"

    readonly property FontLoader bungee: FontLoader { source: "qrc:/emustart/fonts/Bungee-Regular.ttf" }
    readonly property FontLoader pixel: FontLoader { source: "qrc:/emustart/fonts/PressStart2P-Regular.ttf" }
}
