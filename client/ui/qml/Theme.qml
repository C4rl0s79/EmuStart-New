pragma Singleton
import QtQuick

// Tokeny marki (docs/brand-guidelines.md, assets/design-tokens.json): paleta „Las nocą”, każdy kolor ma jedną rolę; Bungee i Press Start 2P
// tylko wersalikami i krótko, tekst ciągły w kroju systemowym.
QtObject {
    readonly property color background: "#0E1712"   // Noc leśna
    readonly property color surface: "#17261C"      // Igliwie
    readonly property color surfaceRaised: "#24402E" // Sosna
    readonly property color primary: "#11AC31"      // Liść: główny przycisk, wybrana pozycja
    readonly property color secondary: "#AC118C"    // Wrzos: przycisk drugorzędny, otwarty dział; tylko wypełnienia
    readonly property color accentPixel: "#F98F06"  // Jesień: nagłówki i akcenty
    readonly property color progress: "#066CF9"     // Woda: postęp; tylko wypełnienia
    readonly property color warning: "#C8553D"      // Muchomor
    readonly property color text: "#E9EFE4"         // Mgła
    readonly property color textMuted: "#A9BCA3"    // Szałwia
    readonly property color primaryInk: "#0E1712"   // tekst na Liściu (nazwa bez „on…”, to byłby handler)
    readonly property color focusRing: "#F98F06"

    readonly property real tvText: 18  // tekst w trybie TV przy 1080p (brand-guidelines §3), dalej razy `tvScale`
    readonly property bool finger: AppState.touch && !AppState.padActive  // wybiera palec, nie pad: bez ramki zaznaczenia
    // Najniższy wiersz listy opcji; przy dotyku i myszy w widoku TV ma wysokość pod palec.
    function rowHeight(size) { return Math.max(size * 2.5, AppState.tv && AppState.pointer ? 48 : 0) }
    // Z mniejszego wymiaru: na ekranie 16:10 albo 3:2 sama wysokość dawała za duże litery (7-24).
    // Ekran w ręku: tekst 16 na telefonie i 18 na tablecie (krótszy bok od 600), bo sama wysokość telefonu dawałaby 7.
    function tvScale(width, height) { return Math.max(!AppState.touch ? 0 : Math.min(width, height) >= 600 ? 1 : 16 / tvText, Math.min(width / 1920, height / 1080)) }

    readonly property string displayFont: bungee.status === FontLoader.Ready ? bungee.name : bodyFont
    readonly property string pixelFont: pixel.status === FontLoader.Ready ? pixel.name : bodyFont
    readonly property string bodyFont: "Segoe UI"

    readonly property FontLoader bungee: FontLoader { source: "qrc:/emustart/fonts/Bungee-Regular.ttf" }
    readonly property FontLoader pixel: FontLoader { source: "qrc:/emustart/fonts/PressStart2P-Regular.ttf" }
}
