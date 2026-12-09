import QtQuick

QtObject {
    // Typography (strictly installed fonts on device: WenQuanYi Zen Hei / Mono, DejaVu Sans)
    readonly property string font: "WenQuanYi Zen Hei"
    readonly property string monoFont: "WenQuanYi Zen Hei Mono"

    // Relative typographic scale
    readonly property int textDisplay: 54
    readonly property int textTitle: 20
    readonly property int textHeading: 15
    readonly property int textBody: 13
    readonly property int textCaption: 11
    readonly property int textMicro: 10

    // High-legibility ink tokens over sunlit sky-glass
    readonly property color ink: "#16263b"
    readonly property color inkSecondary: "#384e68"
    readonly property color muted: "#5c738f"
    readonly property color accentText: "#ffffff"

    // Luminous macOS-inspired sky-blue / mint / lavender accents
    readonly property color accent: "#2b7ff7"
    readonly property color accentHover: "#3b8bff"
    readonly property color accentPressed: "#1e68d4"
    readonly property color accentSoft: "#2e2b7ff7"
    readonly property color accentPill: "#d4e6fbff"

    readonly property color cyan: "#26b4eb"
    readonly property color emerald: "#2cc982"
    readonly property color lavender: "#8c72f5"
    readonly property color danger: "#e24d5c"
    readonly property color dangerSoft: "#24e24d5c"
    readonly property color warningBg: "#ccfdeee8"
    readonly property color warningInk: "#9c4030"

    // Wayfire Kawase-blur friendly translucent glass tints
    readonly property color glassPanel: "#82f4f8ff"
    readonly property color glassCardTop: "#7af4f9ff"
    readonly property color glassCardBottom: "#66ddebfd"
    readonly property color glassLilacTop: "#7cf5f4ff"
    readonly property color glassLilacBottom: "#68e2e4fd"
    readonly property color glassDock: "#7af4f8ff"
    readonly property color glassSheet: "#d6f4f8ff"
    readonly property color glassSheetIce: "#d8ebf4ff"
    readonly property color glassWindow: "#def6faff"
    readonly property color glassSidebar: "#a8e6f2ff"
    readonly property color glassContent: "#72ffffff"

    // Interactive surfaces & glass hairlines
    readonly property color controlBg: "#8cffffff"
    readonly property color controlHover: "#ccffffff"
    readonly property color controlDown: "#b8d8ecff"
    readonly property color inputBg: "#c4ffffff"
    readonly property color edgeBright: "#d6ffffff"
    readonly property color edgeSubtle: "#4d789ec4"
    readonly property color divider: "#26304e70"
    readonly property color tooltipBg: "#e81a2c44"

    // Unified geometry & motion
    readonly property int radiusWindow: 20
    readonly property int radiusCard: 22
    readonly property int radiusDock: 24
    readonly property int radiusControl: 11
    readonly property int radiusSmall: 8
    readonly property int touchTarget: 44
    readonly property int animFast: 120
    readonly property int animNormal: 200
}
