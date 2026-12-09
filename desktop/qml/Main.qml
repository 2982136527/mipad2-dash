import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import org.kde.layershell 1.0 as Layers

QtObject {
    id: root

    property Theme theme: Theme {}
    property string overlay: ""
    property bool widgetsVisible: true
    property string clock: Qt.formatTime(new Date(), "hh:mm")
    property string date: Qt.formatDate(new Date(), "M月d日  dddd")
    property string shortDate: Qt.formatDate(new Date(), "M月d日")
    property bool toastVisible: false

    // Rolling real-time network telemetry history (bytes/sec parsed from real systemStatus strings)
    property var downHistory: []
    property var upHistory: []
    property int maxHistorySamples: 24

    function parseRate(text) {
        if (!text) return 0
        const m = String(text).match(/([0-9]+(?:\.[0-9]+)?)\s*(B|KB|MB|GB)\/s/i)
        if (!m) return 0
        const val = parseFloat(m[1])
        const unit = m[2].toUpperCase()
        if (unit === "GB") return val * 1073741824
        if (unit === "MB") return val * 1048576
        if (unit === "KB") return val * 1024
        return val
    }

    function parseBatteryPercent(text) {
        if (!text) return -1
        const m = String(text).match(/(\d+)\s*%/)
        return m ? Math.max(0, Math.min(100, parseInt(m[1], 10))) : -1
    }

    function toggle(name) {
        overlay = (overlay === name) ? "" : name
        if (overlay === "notifications") notifications.markRead()
    }

    property Timer tick: Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: {
            const now = new Date()
            root.clock = Qt.formatTime(now, "hh:mm")
            root.date = Qt.formatDate(now, "M月d日  dddd")
            root.shortDate = Qt.formatDate(now, "M月d日")
        }
    }

    property Timer toastTimer: Timer {
        interval: 5200
        onTriggered: root.toastVisible = false
    }

    property Connections notices: Connections {
        target: notifications
        function onToast() {
            root.toastVisible = true
            toastTimer.restart()
        }
    }

    property Connections statusFeed: Connections {
        target: systemStatus
        function onChanged() {
            const d = root.downHistory.slice()
            const u = root.upHistory.slice()
            d.push(root.parseRate(systemStatus.download))
            u.push(root.parseRate(systemStatus.upload))
            if (d.length > root.maxHistorySamples) d.shift()
            if (u.length > root.maxHistorySamples) u.shift()
            root.downHistory = d
            root.upHistory = u
        }
    }

    // -------------------------------------------------------------------------
    // SHARED INLINE UI PRIMITIVES (zero default Qt Basic chrome)
    // -------------------------------------------------------------------------
    component Label: Text {
        color: root.theme.ink
        font.family: root.theme.font
        font.pixelSize: root.theme.textBody
        textFormat: Text.PlainText
        renderType: Text.NativeRendering
    }

    component GlassTip: ToolTip {
        id: tip
        property bool above: false
        delay: 480
        timeout: 2400
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: parent ? (above ? -height - 6 : parent.height + 4) : 0
        padding: 0
        topPadding: 5
        bottomPadding: 5
        leftPadding: 10
        rightPadding: 10
        contentItem: Text {
            text: tip.text
            color: "#f4f8ff"
            font.family: root.theme.font
            font.pixelSize: root.theme.textCaption
            textFormat: Text.PlainText
        }
        background: Rectangle {
            radius: 8
            color: root.theme.tooltipBg
            border.color: "#44ffffff"
            border.width: 1
        }
    }

    component ActionButton: AbstractButton {
        id: btn
        property string glyph: ""
        property bool primary: false
        property bool danger: false
        property bool quiet: false
        property bool active: false

        implicitWidth: Math.max(44, contentRow.implicitWidth + 26)
        implicitHeight: 44
        hoverEnabled: true
        focusPolicy: Qt.NoFocus
        opacity: enabled ? 1.0 : 0.42

        background: Item {
            Rectangle {
                anchors.fill: parent
                anchors.topMargin: btn.quiet ? 7 : 3
                anchors.bottomMargin: btn.quiet ? 7 : 3
                radius: btn.quiet ? 9 : root.theme.radiusControl
                color: btn.primary
                       ? (btn.down ? root.theme.accentPressed : btn.hovered ? root.theme.accentHover : root.theme.accent)
                       : btn.danger
                         ? (btn.down ? "#ccdf4454" : btn.hovered ? root.theme.dangerSoft : "#66ffffff")
                         : btn.active
                           ? root.theme.accentPill
                           : btn.down ? root.theme.controlDown
                           : btn.hovered ? root.theme.controlHover
                           : btn.quiet ? "transparent" : root.theme.controlBg
                border.width: btn.quiet && !btn.hovered && !btn.active ? 0 : 1
                border.color: btn.primary ? "#55ffffff"
                              : btn.danger && btn.hovered ? "#66e24d5c"
                              : btn.active ? "#662b7ff7"
                              : root.theme.edgeBright
                Behavior on color { ColorAnimation { duration: root.theme.animFast } }
            }
        }

        contentItem: Item {
            implicitWidth: contentRow.implicitWidth
            implicitHeight: contentRow.implicitHeight
            Row {
                id: contentRow
                anchors.centerIn: parent
                spacing: 7
                Glyph {
                    visible: btn.glyph !== ""
                    name: btn.glyph
                    width: 16
                    height: 16
                    color: btn.primary ? root.theme.accentText
                           : btn.danger ? root.theme.danger
                           : btn.active ? root.theme.accent : root.theme.ink
                    anchors.verticalCenter: parent.verticalCenter
                }
                Label {
                    visible: btn.text !== ""
                    text: btn.text
                    font.pixelSize: root.theme.textBody
                    font.weight: btn.primary || btn.active ? Font.Medium : Font.Normal
                    color: btn.primary ? root.theme.accentText
                           : btn.danger ? root.theme.danger
                           : btn.active ? root.theme.accent : root.theme.ink
                    anchors.verticalCenter: parent.verticalCenter
                }
            }
        }
    }

    component IconButton: AbstractButton {
        id: iconBtn
        property string glyph: ""
        property bool active: false
        property bool dangerHover: false
        property bool showTip: true
        property color iconColor: active ? root.theme.accent : root.theme.ink
        property real glyphSize: 17
        property real glyphLevel: 0.8
        property string tipText: text

        implicitWidth: 44
        implicitHeight: 44
        hoverEnabled: true
        focusPolicy: Qt.NoFocus
        Accessible.name: tipText

        background: Item {
            Rectangle {
                anchors.centerIn: parent
                width: 34
                height: 30
                radius: 9
                color: iconBtn.down ? root.theme.controlDown
                       : iconBtn.dangerHover && iconBtn.hovered ? root.theme.dangerSoft
                       : iconBtn.active ? root.theme.accentPill
                       : iconBtn.hovered ? "#99ffffff" : "transparent"
                border.width: iconBtn.active ? 1 : 0
                border.color: "#552b7ff7"
                Behavior on color { ColorAnimation { duration: root.theme.animFast } }
            }
        }

        contentItem: Item {
            Glyph {
                anchors.centerIn: parent
                name: iconBtn.glyph
                width: iconBtn.glyphSize
                height: iconBtn.glyphSize
                level: iconBtn.glyphLevel
                color: iconBtn.dangerHover && iconBtn.hovered ? root.theme.danger : iconBtn.iconColor
            }
        }

        GlassTip {
            parent: iconBtn
            visible: iconBtn.showTip && iconBtn.hovered && iconBtn.tipText.length > 0
            text: iconBtn.tipText
        }
    }

    // macOS Control Center-inspired pill slider (44dp touch height, 30px luminous capsule)
    component CapsuleSlider: Slider {
        id: cSlider
        property string glyph: "sun"
        implicitHeight: 44
        focusPolicy: Qt.NoFocus

        background: Item {
            x: cSlider.leftPadding
            y: cSlider.topPadding + (cSlider.availableHeight - 30) / 2
            width: cSlider.availableWidth
            height: 30

            Rectangle {
                anchors.fill: parent
                radius: 15
                color: "#72d4e3f4"
                border.color: "#b0ffffff"
                border.width: 1
                clip: true

                Rectangle {
                    width: Math.max(30, cSlider.visualPosition * parent.width)
                    height: parent.height
                    radius: 15
                    gradient: Gradient {
                        orientation: Gradient.Horizontal
                        GradientStop { position: 0.0; color: cSlider.enabled ? "#f6fbff" : "#d0dce8" }
                        GradientStop { position: 1.0; color: cSlider.enabled ? "#ffffff" : "#dce5ef" }
                    }
                    border.color: "#ccffffff"
                    border.width: 1
                }

                Glyph {
                    x: 9
                    anchors.verticalCenter: parent.verticalCenter
                    width: 15
                    height: 15
                    name: cSlider.glyph
                    color: cSlider.enabled ? root.theme.inkSecondary : root.theme.muted
                }
            }
        }

        handle: Rectangle {
            x: cSlider.leftPadding + cSlider.visualPosition * (cSlider.availableWidth - width)
            y: cSlider.topPadding + (cSlider.availableHeight - height) / 2
            width: 26
            height: 26
            radius: 13
            color: "#ffffff"
            border.color: cSlider.pressed ? root.theme.accent : "#a8bdd6"
            border.width: cSlider.pressed ? 2 : 1
            scale: cSlider.pressed ? 1.08 : 1.0
            Behavior on scale { NumberAnimation { duration: 100 } }
        }
    }

    // -------------------------------------------------------------------------
    // 1. WALLPAPER WINDOW (LayerBackground)
    // -------------------------------------------------------------------------
    property Window wallpaper: Window {
        visible: true
        width: Screen.width
        height: Screen.height
        color: "#76b2f2"

        Layers.Window.scope: "latte-wallpaper"
        Layers.Window.layer: Layers.Window.LayerBackground
        Layers.Window.anchors: Layers.Window.AnchorTop | Layers.Window.AnchorBottom | Layers.Window.AnchorLeft | Layers.Window.AnchorRight
        Layers.Window.exclusionZone: -1
        Layers.Window.keyboardInteractivity: Layers.Window.KeyboardInteractivityNone

        // Luminous fallback sky gradient while image initializes
        Rectangle {
            anchors.fill: parent
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#4e92eb" }
                GradientStop { position: 0.55; color: "#b6dcfb" }
                GradientStop { position: 1.0; color: "#cad8f6" }
            }
        }

        Image {
            anchors.fill: parent
            source: "qrc:/latte/assets/wallpaper.png"
            fillMode: Image.PreserveAspectCrop
            smooth: true
            asynchronous: false
        }

        TapHandler {
            onTapped: root.overlay = ""
        }
    }

    // -------------------------------------------------------------------------
    // 2. TOP PANEL (Low-profile frosted glass bar with 44dp touch targets)
    // -------------------------------------------------------------------------
    property Window panel: Window {
        visible: true
        width: Screen.width
        height: 44
        color: "transparent"

        Layers.Window.scope: "latte-panel"
        Layers.Window.layer: Layers.Window.LayerTop
        Layers.Window.anchors: Layers.Window.AnchorTop | Layers.Window.AnchorLeft | Layers.Window.AnchorRight
        Layers.Window.exclusionZone: 44
        Layers.Window.keyboardInteractivity: Layers.Window.KeyboardInteractivityNone

        Rectangle {
            anchors.fill: parent
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#92f6faff" }
                GradientStop { position: 1.0; color: "#78e8f2fd" }
            }
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: "#88ffffff"
            }
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 8
            anchors.rightMargin: 10
            spacing: 2

            IconButton {
                glyph: "grid"
                showTip: false
                tipText: "应用启动器"
                active: root.overlay === "apps"
                onClicked: root.toggle("apps")
            }

            // Active application pill indicator (clearly distinguished from bar shortcuts)
            Rectangle {
                Layout.preferredHeight: 28
                Layout.preferredWidth: Math.min(180, activeAppRow.implicitWidth + 20)
                Layout.leftMargin: 2
                Layout.rightMargin: 6
                radius: 14
                color: "#7affffff"
                border.color: "#b0ffffff"
                border.width: 1

                Row {
                    id: activeAppRow
                    anchors.centerIn: parent
                    spacing: 6
                    Rectangle {
                        width: 6
                        height: 6
                        radius: 3
                        anchors.verticalCenter: parent.verticalCenter
                        color: desktop.windowCount > 0 && desktop.activeApp !== "桌面"
                               ? root.theme.accent : root.theme.emerald
                    }
                    Label {
                        text: desktop.activeApp
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                        width: Math.min(implicitWidth, 146)
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.preferredHeight: 16
                Layout.rightMargin: 4
                color: root.theme.divider
            }

            ActionButton {
                text: "文件"
                quiet: true
                onClicked: desktop.launchFiles()
            }
            ActionButton {
                text: "视图"
                quiet: true
                active: root.widgetsVisible
                onClicked: root.widgetsVisible = !root.widgetsVisible
            }
            ActionButton {
                text: "帮助"
                quiet: true
                active: root.overlay === "help"
                onClicked: root.toggle("help")
            }

            Item { Layout.fillWidth: true }

            // Right-side status tray (showTip: false inside 44px Wayland panel so tooltips never clip/cover bar)
            IconButton {
                glyph: "bell"
                showTip: false
                tipText: notifications.unread > 0 ? ("通知 · " + notifications.unread + " 条未读") : "通知中心"
                active: root.overlay === "notifications"
                onClicked: root.toggle("notifications")
                Rectangle {
                    visible: notifications.unread > 0
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.rightMargin: 9
                    anchors.topMargin: 9
                    width: 8
                    height: 8
                    radius: 4
                    color: root.theme.accent
                    border.color: "#ffffff"
                    border.width: 1.5
                }
            }

            IconButton {
                glyph: systemStatus.network === "未连接" ? "wifi-off" : "wifi"
                showTip: false
                iconColor: systemStatus.network === "未连接" ? root.theme.muted : root.theme.ink
                tipText: systemStatus.network === "未连接" ? "网络未连接" : ("无线网络 · " + systemStatus.network)
                onClicked: root.toggle("settings")
            }

            IconButton {
                glyph: systemStatus.volume <= 0 ? "sound-off" : "sound"
                showTip: false
                iconColor: systemStatus.volume < 0 ? root.theme.muted : root.theme.ink
                tipText: systemStatus.volume < 0 ? "音量设备不可用" : ("扬声器 · " + systemStatus.volume + "%")
                onClicked: root.toggle("settings")
            }

            // Hardware battery status pill with 44dp touch target
            AbstractButton {
                id: batteryBtn
                readonly property int pct: root.parseBatteryPercent(systemStatus.battery)
                implicitWidth: Math.max(44, batRow.implicitWidth + 16)
                implicitHeight: 44
                hoverEnabled: true
                focusPolicy: Qt.NoFocus
                Accessible.name: systemStatus.battery
                onClicked: root.toggle("settings")

                background: Item {
                    Rectangle {
                        anchors.centerIn: parent
                        width: parent.width - 4
                        height: 30
                        radius: 9
                        color: batteryBtn.down ? root.theme.controlDown
                               : batteryBtn.hovered ? "#99ffffff" : "transparent"
                    }
                }
                contentItem: Item {
                    Row {
                        id: batRow
                        anchors.centerIn: parent
                        spacing: 5
                        Glyph {
                            name: "battery"
                            width: 18
                            height: 18
                            level: batteryBtn.pct >= 0 ? (batteryBtn.pct / 100.0) : 0.0
                            color: batteryBtn.pct >= 0 && batteryBtn.pct <= 15 ? root.theme.danger : root.theme.ink
                            anchors.verticalCenter: parent.verticalCenter
                        }
                        Label {
                            visible: batteryBtn.pct >= 0
                            text: batteryBtn.pct + "%"
                            font.pixelSize: 12
                            font.weight: Font.Medium
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }
                }
            }

            IconButton {
                glyph: "keyboard"
                showTip: false
                active: desktop.keyboardVisible
                tipText: desktop.keyboardVisible ? "隐藏屏幕键盘" : "打开屏幕键盘"
                onClicked: desktop.toggleKeyboard()
            }

            IconButton {
                glyph: "sliders"
                showTip: false
                active: root.overlay === "settings"
                tipText: "快捷设置"
                onClicked: root.toggle("settings")
            }

            // Date & time button (opens Notification Center like macOS)
            AbstractButton {
                id: clockBtn
                implicitWidth: Math.max(106, clockText.implicitWidth + 18)
                implicitHeight: 44
                hoverEnabled: true
                focusPolicy: Qt.NoFocus
                onClicked: root.toggle("notifications")

                background: Item {
                    Rectangle {
                        anchors.centerIn: parent
                        width: parent.width - 4
                        height: 30
                        radius: 9
                        color: clockBtn.down ? root.theme.controlDown
                               : clockBtn.hovered ? "#99ffffff" : "transparent"
                    }
                }
                contentItem: Label {
                    id: clockText
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: root.shortDate + "  " + root.clock
                    font.pixelSize: 13
                    font.weight: Font.Medium
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 3. DESKTOP WIDGETS (Clock/Weather + Ring Gauges & Live Network Waveform)
    // -------------------------------------------------------------------------
    property Window widgets: Window {
        visible: true
        width: 626
        height: 266
        color: "transparent"

        Layers.Window.scope: "latte-widgets"
        Layers.Window.layer: Layers.Window.LayerBottom
        Layers.Window.anchors: Layers.Window.AnchorTop | Layers.Window.AnchorRight
        Layers.Window.margins.top: 62
        Layers.Window.margins.right: 22
        Layers.Window.exclusionZone: -1
        Layers.Window.keyboardInteractivity: Layers.Window.KeyboardInteractivityNone

        Item {
            anchors.fill: parent
            opacity: root.widgetsVisible ? 1.0 : 0.0
            scale: root.widgetsVisible ? 1.0 : 0.96
            visible: opacity > 0.01
            Behavior on opacity { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
            Behavior on scale { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }

            // Card A: Luminous Clock & Real Weather Card
            Glass {
                id: timeCard
                x: 8
                y: 8
                width: 242
                height: 242
                radius: root.theme.radiusCard
                tint: root.theme.glassCardTop
                tintBottom: root.theme.glassCardBottom

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 20
                    spacing: 4

                    Label {
                        text: root.clock
                        font.pixelSize: root.theme.textDisplay
                        font.weight: Font.Light
                        color: root.theme.ink
                        Layout.topMargin: -4
                    }

                    Label {
                        text: root.date
                        font.pixelSize: 13
                        color: root.theme.inkSecondary
                    }

                    Item { Layout.fillHeight: true }

                    // Weather row (clickable to search/select city)
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 46
                        radius: 13
                        color: weatherHover.hovered ? "#78ffffff" : "#44ffffff"
                        border.color: "#88ffffff"
                        border.width: 1
                        Behavior on color { ColorAnimation { duration: root.theme.animFast } }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 9

                            AppIcon {
                                Layout.preferredWidth: 30
                                Layout.preferredHeight: 30
                                iconName: systemStatus.weatherIcon
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1
                                Label {
                                    Layout.fillWidth: true
                                    text: systemStatus.weather
                                    font.pixelSize: 13
                                    font.weight: Font.DemiBold
                                    color: systemStatus.weather === "天气暂不可用" ? root.theme.warningInk : root.theme.ink
                                    elide: Text.ElideRight
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: systemStatus.weatherCity.length > 0
                                          ? systemStatus.weatherCity
                                          : "点击选择天气城市"
                                    font.pixelSize: 10
                                    color: root.theme.muted
                                    elide: Text.ElideRight
                                }
                            }

                            Glyph {
                                name: systemStatus.weatherCity.length > 0 ? "location" : "search"
                                width: 14
                                height: 14
                                color: root.theme.muted
                            }
                        }

                        HoverHandler { id: weatherHover }
                        TapHandler { onTapped: root.toggle("weather") }
                    }
                }
            }

            // Card B: System Telemetry Card (3 Circular Rings + Real Network Sparkline)
            Glass {
                id: monitorCard
                x: 264
                y: 8
                width: 352
                height: 242
                radius: root.theme.radiusCard
                tint: root.theme.glassLilacTop
                tintBottom: root.theme.glassLilacBottom

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 18
                    anchors.rightMargin: 18
                    anchors.topMargin: 15
                    anchors.bottomMargin: 14
                    spacing: 6

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        Meter {
                            Layout.fillWidth: true
                            label: "CPU"
                            value: systemStatus.cpu
                            detail: "实时负载"
                            ringSize: 66
                            ringColor: "#25b9ed"
                            ringEndColor: "#488cf7"
                            inkColor: root.theme.ink
                            mutedColor: root.theme.muted
                            fontFamily: root.theme.font
                        }
                        Meter {
                            Layout.fillWidth: true
                            label: "RAM"
                            value: systemStatus.memory
                            detail: systemStatus.memoryDetail
                            ringSize: 66
                            ringColor: "#28c984"
                            ringEndColor: "#50d9a8"
                            inkColor: root.theme.ink
                            mutedColor: root.theme.muted
                            fontFamily: root.theme.font
                        }
                        Meter {
                            Layout.fillWidth: true
                            label: "磁盘"
                            value: systemStatus.disk
                            detail: systemStatus.diskDetail
                            ringSize: 66
                            ringColor: "#8c72f5"
                            ringEndColor: "#b482fa"
                            inkColor: root.theme.ink
                            mutedColor: root.theme.muted
                            fontFamily: root.theme.font
                        }
                    }

                    // Clarified physical shared RAM vs independent Swap readout
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 42
                        radius: 10
                        color: "#3dffffff"
                        border.color: "#70ffffff"
                        border.width: 1

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            anchors.topMargin: 5
                            anchors.bottomMargin: 5
                            spacing: 2

                            Label {
                                Layout.fillWidth: true
                                text: "其中共享 RAM：" + systemStatus.memorySharedDetail + "（已计入上方）"
                                font.pixelSize: 11
                                color: root.theme.inkSecondary
                                elide: Text.ElideRight
                            }
                            Label {
                                Layout.fillWidth: true
                                text: "Swap 交换空间：" + systemStatus.swapDetail
                                font.pixelSize: 11
                                color: root.theme.muted
                                elide: Text.ElideRight
                            }
                        }
                    }

                    // Network rate header (also visibly surfaces offline state)
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Item { Layout.fillWidth: true }
                        Label {
                            visible: systemStatus.network === "未连接"
                            text: "网络未连接"
                            font.pixelSize: 11
                            font.weight: Font.Medium
                            color: root.theme.warningInk
                        }
                        Row {
                            visible: systemStatus.network !== "未连接"
                            spacing: 5
                            Rectangle { width: 6; height: 6; radius: 3; color: root.theme.cyan; anchors.verticalCenter: parent.verticalCenter }
                            Label { text: "↓ " + systemStatus.download; font.pixelSize: 11; color: root.theme.inkSecondary }
                        }
                        Row {
                            visible: systemStatus.network !== "未连接"
                            spacing: 5
                            Rectangle { width: 6; height: 6; radius: 3; color: root.theme.emerald; anchors.verticalCenter: parent.verticalCenter }
                            Label { text: "↑ " + systemStatus.upload; font.pixelSize: 11; color: root.theme.inkSecondary }
                        }
                        Item { Layout.fillWidth: true }
                    }

                    // Real-data live network sparkline (accumulated from real /proc/net/dev samples)
                    Canvas {
                        id: netGraph
                        Layout.fillWidth: true
                        Layout.preferredHeight: 30
                        renderStrategy: Canvas.Cooperative

                        property var dl: root.downHistory
                        property var ul: root.upHistory
                        onDlChanged: requestPaint()
                        onUlChanged: requestPaint()
                        onWidthChanged: requestPaint()

                        onPaint: {
                            const c = getContext("2d")
                            c.reset()
                            const w = width, h = height
                            if (w <= 4 || h <= 4) return

                            // Subtle horizontal baseline
                            c.strokeStyle = "rgba(255,255,255,0.55)"
                            c.lineWidth = 1
                            c.beginPath()
                            c.moveTo(0, h - 2)
                            c.lineTo(w, h - 2)
                            c.stroke()

                            const count = Math.max(dl.length, ul.length)
                            if (count < 2) return

                            let peak = 1024 // min 1 KB/s scale so idle stays flat & calm
                            for (let i = 0; i < dl.length; i++) if (dl[i] > peak) peak = dl[i]
                            for (let i = 0; i < ul.length; i++) if (ul[i] > peak) peak = ul[i]

                            function drawSeries(arr, strokeCol, fillTop, fillBot) {
                                if (arr.length < 2) return
                                const step = w / (root.maxHistorySamples - 1)
                                const startX = w - (arr.length - 1) * step
                                c.beginPath()
                                for (let i = 0; i < arr.length; i++) {
                                    const x = startX + i * step
                                    const norm = Math.min(1.0, arr[i] / peak)
                                    const y = (h - 3) - norm * (h - 7)
                                    if (i === 0) c.moveTo(x, y)
                                    else {
                                        const prevX = startX + (i - 1) * step
                                        const prevY = (h - 3) - Math.min(1.0, arr[i - 1] / peak) * (h - 7)
                                        const midX = (prevX + x) / 2
                                        c.quadraticCurveTo(prevX, prevY, midX, (prevY + y) / 2)
                                        if (i === arr.length - 1) c.lineTo(x, y)
                                    }
                                }
                                c.strokeStyle = strokeCol
                                c.lineWidth = 1.8
                                c.stroke()

                                // Soft translucent gradient fill under waveform
                                c.lineTo(w, h - 2)
                                c.lineTo(startX, h - 2)
                                c.closePath()
                                const g = c.createLinearGradient(0, 0, 0, h)
                                g.addColorStop(0, fillTop)
                                g.addColorStop(1, fillBot)
                                c.fillStyle = g
                                c.fill()
                            }

                            drawSeries(dl, "rgba(38,180,235,0.92)", "rgba(38,180,235,0.24)", "rgba(38,180,235,0.0)")
                            drawSeries(ul, "rgba(44,201,130,0.88)", "rgba(44,201,130,0.18)", "rgba(44,201,130,0.0)")
                        }
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 4. FLOATING MACOS MAGNIFICATION DOCK (Keyboard-aware, multi-icon wave)
    // -------------------------------------------------------------------------
    property Window dock: Window {
        visible: true
        width: 560
        height: 142
        color: "transparent"

        Layers.Window.scope: "latte-dock"
        Layers.Window.layer: desktop.keyboardVisible ? Layers.Window.LayerBottom : Layers.Window.LayerTop
        Layers.Window.anchors: Layers.Window.AnchorBottom
        Layers.Window.margins.bottom: 8
        Layers.Window.exclusionZone: desktop.keyboardVisible ? 0 : 82
        Layers.Window.keyboardInteractivity: Layers.Window.KeyboardInteractivityNone

        // Smooth fade & slide away when Squeekboard is visible (never toggling Window.visible)
        Item {
            id: dockStage
            anchors.fill: parent
            enabled: !desktop.keyboardVisible
            opacity: desktop.keyboardVisible ? 0.0 : 1.0
            y: desktop.keyboardVisible ? 26 : 0
            Behavior on opacity { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
            Behavior on y { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }

            // Track pointer X across the entire Dock without stealing child clicks/touches
            HoverHandler {
                id: dockHover
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            }

            // Frosted floating dock capsule
            Glass {
                id: dockTray
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 4
                width: dockRow.implicitWidth + 28
                height: 74
                radius: root.theme.radiusDock
                tint: "#8af6faff"
                tintBottom: "#74e4effd"
                shadowOpacity: 0.20
                shadowOffset: 8
            }

            readonly property var dockItems: [
                { name: "应用", icon: "app-launcher", kind: "apps", app: "", dividerAfter: false },
                { name: "文件", icon: "app-files", kind: "files", app: "latte-files", dividerAfter: false },
                { name: "终端", icon: "app-terminal", kind: "terminal", app: "foot", dividerAfter: true },
                { name: "窗口", icon: "app-windows", kind: "tasks", app: "", dividerAfter: false },
                { name: "快捷设置", icon: "app-settings", kind: "settings", app: "", dividerAfter: false },
                { name: "通知", icon: "app-notifications", kind: "notifications", app: "", dividerAfter: false }
            ]

            Row {
                id: dockRow
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: 4
                spacing: 4

                Repeater {
                    model: dockStage.dockItems

                    delegate: Item {
                        id: slot
                        required property var modelData
                        required property int index

                        readonly property bool hasDivider: modelData.dividerAfter === true
                        width: 72 + (hasDivider ? 16 : 0)
                        height: 132

                        // Distance-based macOS magnification curve across neighboring icons
                        readonly property real centerXInStage: dockRow.x + x + 36
                        readonly property real pointerDist: dockHover.hovered ? Math.abs(centerXInStage - dockHover.point.position.x) : 999
                        readonly property real proximity: Math.max(0.0, 1.0 - pointerDist / 145.0)
                        readonly property real wave: proximity * proximity * (3.0 - 2.0 * proximity)

                        readonly property bool isRunning: modelData.app !== "" && desktop.windowCount >= 0 && desktop.isRunning(modelData.app)
                        readonly property bool isOverlayActive: root.overlay === modelData.kind && modelData.kind !== "files" && modelData.kind !== "terminal"

                        property bool touchLabelVisible: false
                        Timer {
                            id: touchLabelTimer
                            interval: 1100
                            onTriggered: slot.touchLabelVisible = false
                        }

                        AbstractButton {
                            id: dockBtn
                            x: 0
                            y: 38
                            width: 72
                            height: 94
                            hoverEnabled: true
                            focusPolicy: Qt.NoFocus

                            onPressAndHold: {
                                slot.touchLabelVisible = true
                                touchLabelTimer.restart()
                            }

                            onClicked: {
                                if (slot.modelData.kind === "files") {
                                    desktop.launchOrFocus("latte-files", "")
                                } else if (slot.modelData.kind === "terminal") {
                                    desktop.launchOrFocus("foot", "foot.desktop")
                                } else {
                                    root.toggle(slot.modelData.kind)
                                }
                            }

                            // Floating frosted dark-glass label pill on hover or long-press
                            Rectangle {
                                visible: opacity > 0.02
                                opacity: (dockBtn.hovered || slot.touchLabelVisible) ? 1.0 : 0.0
                                Behavior on opacity { NumberAnimation { duration: 120 } }
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: -12 - slot.wave * 12
                                width: tipLabel.implicitWidth + 18
                                height: 24
                                radius: 8
                                color: root.theme.tooltipBg
                                border.color: "#44ffffff"
                                border.width: 1
                                z: 5

                                Label {
                                    id: tipLabel
                                    anchors.centerIn: parent
                                    text: slot.modelData.name
                                    color: "#f6faff"
                                    font.pixelSize: 11
                                    font.weight: Font.Medium
                                }
                            }

                            // Magnifying icon container
                            Item {
                                id: iconHolder
                                width: 54
                                height: 54
                                anchors.horizontalCenter: parent.horizontalCenter
                                y: 24 + (dockBtn.down ? 3 : (-slot.wave * 15))
                                scale: dockBtn.down ? 0.90 : (1.0 + slot.wave * 0.34)
                                transformOrigin: Item.Bottom

                                Behavior on scale { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }
                                Behavior on y { NumberAnimation { duration: 130; easing.type: Easing.OutCubic } }

                                // Soft tactile halo on press
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: 58
                                    height: 58
                                    radius: 17
                                    color: "#55ffffff"
                                    opacity: dockBtn.down ? 1.0 : 0.0
                                    Behavior on opacity { NumberAnimation { duration: 90 } }
                                }

                                AppIcon {
                                    anchors.fill: parent
                                    iconName: slot.modelData.icon
                                    isApp: true
                                }

                                // Live unread notification badge on Dock Notifications icon
                                Rectangle {
                                    visible: slot.modelData.kind === "notifications" && notifications.unread > 0
                                    anchors.top: parent.top
                                    anchors.right: parent.right
                                    anchors.topMargin: 1
                                    anchors.rightMargin: 1
                                    width: Math.max(18, unreadTxt.implicitWidth + 8)
                                    height: 18
                                    radius: 9
                                    color: root.theme.danger
                                    border.color: "#ffffff"
                                    border.width: 1.5

                                    Label {
                                        id: unreadTxt
                                        anchors.centerIn: parent
                                        text: notifications.unread > 9 ? "9+" : String(notifications.unread)
                                        color: "#ffffff"
                                        font.pixelSize: 10
                                        font.weight: Font.Bold
                                    }
                                }
                            }

                            // Running / active indicator dot or pill beneath icon
                            Rectangle {
                                visible: slot.isRunning || slot.isOverlayActive
                                anchors.horizontalCenter: parent.horizontalCenter
                                anchors.bottom: parent.bottom
                                anchors.bottomMargin: 6
                                width: slot.isOverlayActive ? 14 : 5
                                height: 4
                                radius: 2
                                color: slot.isOverlayActive ? root.theme.accent : root.theme.ink
                                opacity: slot.isOverlayActive ? 0.95 : 0.72
                                Behavior on width { NumberAnimation { duration: 150; easing.type: Easing.OutCubic } }
                            }
                        }

                        // Subtle macOS vertical divider between Apps and System Utilities
                        Rectangle {
                            visible: slot.hasDivider
                            anchors.right: parent.right
                            anchors.rightMargin: 7
                            anchors.bottom: parent.bottom
                            anchors.bottomMargin: 19
                            width: 1
                            height: 36
                            radius: 1
                            color: "#44365276"
                        }
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5. OVERLAY SHEET TEMPLATE (Wayland-safe, keyboard-aware)
    // -------------------------------------------------------------------------
    component Sheet: Window {
        id: sheet
        property string section: ""
        property int preferredWidth: 388
        property int preferredHeight: 520
        property bool centered: false

        readonly property int maxSafeHeight: Math.max(300, Screen.height - (desktop.keyboardVisible ? 430 : 124))
        visible: root.overlay === section
        width: Math.min(preferredWidth, Screen.width - 32)
        height: Math.min(preferredHeight, maxSafeHeight)
        color: "transparent"

        Layers.Window.scope: "latte-overlay"
        Layers.Window.layer: Layers.Window.LayerOverlay
        Layers.Window.anchors: Layers.Window.AnchorTop | (centered ? 0 : Layers.Window.AnchorRight)
        Layers.Window.margins.top: desktop.keyboardVisible ? 52 : 60
        Layers.Window.margins.right: centered ? 0 : 16
        Layers.Window.exclusionZone: 0
        Layers.Window.keyboardInteractivity: Layers.Window.KeyboardInteractivityOnDemand

        Glass {
            anchors.fill: parent
            anchors.margins: 10
            radius: root.theme.radiusCard
            tint: section === "settings" ? root.theme.glassSheetIce : root.theme.glassSheet
            tintBottom: "#d8eaf4ff"
            shadowOpacity: 0.22
            shadowOffset: 8
        }

        onVisibleChanged: {
            if (visible) revealAnim.restart()
        }

        ParallelAnimation {
            id: revealAnim
            NumberAnimation {
                target: sheet.contentItem
                property: "opacity"
                from: 0.0; to: 1.0
                duration: 180
                easing.type: Easing.OutCubic
            }
            NumberAnimation {
                target: sheet.contentItem
                property: "y"
                from: -8; to: 0
                duration: 180
                easing.type: Easing.OutCubic
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5A. APP LAUNCHER SHEET
    // -------------------------------------------------------------------------
    property Window applications: Sheet {
        section: "apps"
        centered: true
        preferredWidth: 820
        preferredHeight: 610

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 28
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                Label { text: "应用"; font.pixelSize: root.theme.textTitle; font.weight: Font.DemiBold }
                Rectangle {
                    implicitWidth: appCountLbl.implicitWidth + 14
                    implicitHeight: 22
                    radius: 11
                    color: "#77ffffff"
                    border.color: root.theme.edgeBright
                    Label {
                        id: appCountLbl
                        anchors.centerIn: parent
                        text: appGrid.count + " 个"
                        font.pixelSize: 11
                        color: root.theme.muted
                    }
                }
                Item { Layout.fillWidth: true }
                IconButton { glyph: "close"; tipText: "关闭"; onClicked: root.overlay = "" }
            }

            // Frosted search field
            TextField {
                id: appQuery
                Layout.fillWidth: true
                implicitHeight: 44
                placeholderText: "搜索已安装的应用…"
                placeholderTextColor: root.theme.muted
                font.family: root.theme.font
                font.pixelSize: 14
                color: root.theme.ink
                leftPadding: 40
                rightPadding: appQuery.text.length > 0 ? 44 : 14
                onActiveFocusChanged: if (activeFocus) desktop.showKeyboard()

                background: Rectangle {
                    radius: 13
                    color: root.theme.inputBg
                    border.width: appQuery.activeFocus ? 2 : 1
                    border.color: appQuery.activeFocus ? root.theme.accent : root.theme.edgeBright
                }
                Glyph {
                    x: 13
                    anchors.verticalCenter: parent.verticalCenter
                    name: "search"
                    width: 17
                    height: 17
                    color: root.theme.muted
                }
                IconButton {
                    visible: appQuery.text.length > 0
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    glyph: "close"
                    glyphSize: 14
                    tipText: "清除搜索"
                    onClicked: appQuery.text = ""
                }
            }

            Rectangle {
                visible: desktop.error.length > 0
                Layout.fillWidth: true
                implicitHeight: errTxt.implicitHeight + 16
                radius: 11
                color: root.theme.warningBg
                Label {
                    id: errTxt
                    anchors.fill: parent
                    anchors.margins: 8
                    text: desktop.error
                    color: root.theme.warningInk
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
            }

            GridView {
                id: appGrid
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                cellWidth: Math.max(110, Math.floor(width / Math.max(3, Math.floor(width / 146))))
                cellHeight: 112
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                model: desktop.applications.filter(function(a) {
                    return !appQuery.text.length || a.name.toLowerCase().includes(appQuery.text.toLowerCase())
                })

                delegate: AbstractButton {
                    id: appTile
                    required property var modelData
                    width: appGrid.cellWidth
                    height: appGrid.cellHeight
                    hoverEnabled: true
                    focusPolicy: Qt.NoFocus

                    background: Rectangle {
                        anchors.fill: parent
                        anchors.margins: 5
                        radius: 16
                        color: appTile.down ? root.theme.controlDown
                               : appTile.hovered ? "#88ffffff" : "transparent"
                        border.width: appTile.hovered ? 1 : 0
                        border.color: root.theme.edgeBright
                        Behavior on color { ColorAnimation { duration: root.theme.animFast } }
                    }

                    Column {
                        anchors.centerIn: parent
                        spacing: 8
                        AppIcon {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 52
                            height: 52
                            iconName: appTile.modelData.icon
                            itemName: appTile.modelData.name
                            isApp: true
                            scale: appTile.down ? 0.92 : appTile.hovered ? 1.06 : 1.0
                            Behavior on scale { NumberAnimation { duration: 110; easing.type: Easing.OutCubic } }
                        }
                        Label {
                            width: appGrid.cellWidth - 18
                            text: appTile.modelData.name
                            font.pixelSize: 12
                            horizontalAlignment: Text.AlignHCenter
                            elide: Text.ElideRight
                        }
                    }

                    onClicked: {
                        desktop.launch(modelData.desktopId)
                        root.overlay = ""
                        appQuery.text = ""
                    }
                }

                Label {
                    anchors.centerIn: parent
                    visible: appGrid.count === 0
                    text: "没有匹配的应用"
                    color: root.theme.muted
                    font.pixelSize: 14
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5B. OPEN WINDOWS SWITCHER SHEET
    // -------------------------------------------------------------------------
    property Window taskList: Sheet {
        section: "tasks"
        centered: true
        preferredWidth: 740
        preferredHeight: 520

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 28
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                Label { text: "打开的窗口"; font.pixelSize: root.theme.textTitle; font.weight: Font.DemiBold }
                Rectangle {
                    implicitWidth: winCountLbl.implicitWidth + 14
                    implicitHeight: 22
                    radius: 11
                    color: "#77ffffff"
                    border.color: root.theme.edgeBright
                    Label {
                        id: winCountLbl
                        anchors.centerIn: parent
                        text: desktop.windowCount + " 个"
                        font.pixelSize: 11
                        color: root.theme.muted
                    }
                }
                Item { Layout.fillWidth: true }
                IconButton { glyph: "refresh"; tipText: "刷新窗口列表"; onClicked: desktop.refresh() }
                IconButton { glyph: "close"; tipText: "关闭"; onClicked: root.overlay = "" }
            }

            ListView {
                id: tasks
                Layout.fillWidth: true
                Layout.fillHeight: true
                model: desktop
                spacing: 10
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                delegate: Rectangle {
                    required property string name
                    required property string appId
                    required property string icon
                    required property double containerId
                    required property bool focused
                    required property bool minimized

                    width: tasks.width
                    height: 76
                    radius: 16
                    color: focused ? "#b8dceeff" : "#80ffffff"
                    border.width: 1
                    border.color: focused ? "#772b7ff7" : root.theme.edgeBright

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 10
                        spacing: 12

                        AppIcon {
                            Layout.preferredWidth: 42
                            Layout.preferredHeight: 42
                            iconName: icon
                            itemName: appId
                            isApp: true
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 3
                            Label {
                                Layout.fillWidth: true
                                text: name || appId
                                font.pixelSize: 14
                                font.weight: focused ? Font.DemiBold : Font.Medium
                                elide: Text.ElideRight
                            }
                            Row {
                                spacing: 8
                                Rectangle {
                                    visible: focused || minimized
                                    implicitWidth: stLbl.implicitWidth + 12
                                    implicitHeight: 18
                                    radius: 9
                                    color: focused ? root.theme.accentSoft : "#228c72f5"
                                    Label {
                                        id: stLbl
                                        anchors.centerIn: parent
                                        text: focused ? "当前活动" : "已最小化"
                                        font.pixelSize: 10
                                        color: focused ? root.theme.accent : root.theme.lavender
                                    }
                                }
                                Label {
                                    text: appId
                                    font.pixelSize: 11
                                    color: root.theme.muted
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                            }
                        }

                        ActionButton {
                            text: minimized ? "恢复" : "聚焦"
                            primary: !focused
                            onClicked: {
                                desktop.focusWindow(containerId)
                                root.overlay = ""
                            }
                        }

                        IconButton {
                            glyph: "minus"
                            tipText: "最小化"
                            enabled: !minimized
                            opacity: enabled ? 1.0 : 0.35
                            onClicked: desktop.minimizeWindow(containerId)
                        }

                        IconButton {
                            glyph: "close"
                            dangerHover: true
                            tipText: "关闭窗口"
                            onClicked: desktop.closeWindow(containerId)
                        }
                    }
                }

                Column {
                    anchors.centerIn: parent
                    visible: tasks.count === 0
                    spacing: 10
                    Glyph { anchors.horizontalCenter: parent.horizontalCenter; name: "windows"; width: 32; height: 32; color: root.theme.muted }
                    Label { anchors.horizontalCenter: parent.horizontalCenter; text: "当前没有打开的窗口"; color: root.theme.muted; font.pixelSize: 14 }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5C. QUICK SETTINGS SHEET (macOS Control Center aesthetic)
    // -------------------------------------------------------------------------
    property Window settings: Sheet {
        section: "settings"
        preferredWidth: 388
        preferredHeight: 516

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                Label { text: "快捷设置"; font.pixelSize: root.theme.textTitle; font.weight: Font.DemiBold }
                Item { Layout.fillWidth: true }
                IconButton { glyph: "close"; tipText: "关闭"; onClicked: root.overlay = "" }
            }

            // Two-column hardware status tiles (real readouts, no fake toggles)
            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                // Network status card
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 78
                    radius: 16
                    color: "#88ffffff"
                    border.color: root.theme.edgeBright
                    border.width: 1

                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 10
                        Rectangle {
                            Layout.preferredWidth: 36
                            Layout.preferredHeight: 36
                            radius: 18
                            color: systemStatus.network === "未连接" ? "#245c738f" : root.theme.accent
                            Glyph {
                                anchors.centerIn: parent
                                name: systemStatus.network === "未连接" ? "wifi-off" : "wifi"
                                width: 17; height: 17
                                color: systemStatus.network === "未连接" ? root.theme.muted : "#ffffff"
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label { text: "网络状态"; font.pixelSize: 12; font.weight: Font.DemiBold }
                            Label {
                                Layout.fillWidth: true
                                text: systemStatus.network === "未连接" ? "未连接" : systemStatus.network
                                font.pixelSize: 11
                                color: root.theme.muted
                                elide: Text.ElideRight
                            }
                        }
                    }
                }

                // Hardware battery card
                Rectangle {
                    id: batteryTile
                    readonly property int pct: root.parseBatteryPercent(systemStatus.battery)
                    Layout.fillWidth: true
                    Layout.preferredHeight: 78
                    radius: 16
                    color: "#88ffffff"
                    border.color: root.theme.edgeBright
                    border.width: 1

                    RowLayout {
                        anchors.fill: parent
                        anchors.margins: 12
                        spacing: 10
                        Rectangle {
                            Layout.preferredWidth: 36
                            Layout.preferredHeight: 36
                            radius: 18
                            color: batteryTile.pct >= 0 && batteryTile.pct <= 15 ? root.theme.danger : root.theme.emerald
                            Glyph {
                                anchors.centerIn: parent
                                name: "battery"
                                width: 17; height: 17
                                level: batteryTile.pct >= 0 ? batteryTile.pct / 100.0 : 0.0
                                color: "#ffffff"
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                text: batteryTile.pct >= 0 ? ("电量 " + batteryTile.pct + "%") : "硬件电池"
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.fillWidth: true
                                text: systemStatus.battery
                                font.pixelSize: 10
                                color: root.theme.muted
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }

            // Screen-keyboard behaviour: auto-popup switch (persisted in the
            // keyboard process; the panel keyboard button stays a manual toggle)
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 64
                radius: 16
                color: "#88ffffff"
                border.color: root.theme.edgeBright
                border.width: 1

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    spacing: 10

                    Rectangle {
                        Layout.preferredWidth: 36
                        Layout.preferredHeight: 36
                        radius: 18
                        color: desktop.autoPopupKeyboard ? root.theme.accent : "#245c738f"
                        Glyph {
                            anchors.centerIn: parent
                            name: "keyboard"
                            width: 18; height: 18
                            color: desktop.autoPopupKeyboard ? "#ffffff" : root.theme.muted
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label { text: "自动弹出键盘"; font.pixelSize: 12; font.weight: Font.DemiBold }
                        Label {
                            Layout.fillWidth: true
                            text: desktop.autoPopupKeyboard ? "点输入框时自动弹出" : "只在点顶栏键盘按钮时弹出"
                            font.pixelSize: 11
                            color: root.theme.muted
                            elide: Text.ElideRight
                        }
                    }

                    Rectangle {
                        id: autoPopupSwitch
                        Layout.preferredWidth: 52
                        Layout.preferredHeight: 30
                        radius: 15
                        color: desktop.autoPopupKeyboard ? root.theme.accent : "#335c738f"
                        border.width: 1
                        border.color: desktop.autoPopupKeyboard ? Qt.rgba(1, 1, 1, 0.30) : root.theme.divider

                        Behavior on color { ColorAnimation { duration: root.theme.animFast } }

                        Rectangle {
                            width: 24; height: 24; radius: 12
                            y: 3
                            x: desktop.autoPopupKeyboard ? autoPopupSwitch.width - 27 : 3
                            color: "#ffffff"
                            border.width: 1
                            border.color: Qt.rgba(0, 0, 0, 0.08)
                            Behavior on x { NumberAnimation { duration: root.theme.animFast; easing.type: Easing.OutCubic } }
                        }

                        MouseArea {
                            anchors.fill: parent
                            onClicked: desktop.autoPopupKeyboard = !desktop.autoPopupKeyboard
                        }
                    }
                }
            }

            // Brightness control card
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 86
                radius: 16
                color: "#88ffffff"
                border.color: root.theme.edgeBright
                border.width: 1

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    anchors.topMargin: 10
                    anchors.bottomMargin: 6
                    spacing: 2

                    RowLayout {
                        Layout.fillWidth: true
                        Label { text: "屏幕亮度"; font.pixelSize: 12; font.weight: Font.DemiBold }
                        Item { Layout.fillWidth: true }
                        Label {
                            text: Math.round(brightSlider.value) + "%"
                            font.pixelSize: 12
                            color: root.theme.muted
                        }
                    }
                    CapsuleSlider {
                        id: brightSlider
                        Layout.fillWidth: true
                        glyph: "sun"
                        from: 5
                        to: 100
                        onPressedChanged: if (!pressed) systemStatus.setBrightness(Math.round(value))
                        Binding {
                            target: brightSlider
                            property: "value"
                            value: systemStatus.brightness
                            when: !brightSlider.pressed
                        }
                    }
                }
            }

            // Speaker volume control card
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 86
                radius: 16
                color: "#88ffffff"
                border.color: root.theme.edgeBright
                border.width: 1

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    anchors.topMargin: 10
                    anchors.bottomMargin: 6
                    spacing: 2

                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            text: systemStatus.volume < 0 ? "扬声器 · 设备不可用" : "扬声器音量"
                            font.pixelSize: 12
                            font.weight: Font.DemiBold
                            color: systemStatus.volume < 0 ? root.theme.muted : root.theme.ink
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            visible: systemStatus.volume >= 0
                            text: Math.round(volSlider.value) + "%"
                            font.pixelSize: 12
                            color: root.theme.muted
                        }
                    }
                    CapsuleSlider {
                        id: volSlider
                        Layout.fillWidth: true
                        glyph: systemStatus.volume <= 0 ? "sound-off" : "sound"
                        from: 0
                        to: 100
                        enabled: systemStatus.volume >= 0
                        onPressedChanged: if (!pressed && enabled) systemStatus.setVolume(Math.round(value))
                        Binding {
                            target: volSlider
                            property: "value"
                            value: Math.max(0, systemStatus.volume)
                            when: !volSlider.pressed
                        }
                    }
                }
            }

            // Real backend error notice when present
            Rectangle {
                visible: systemStatus.error.length > 0 || desktop.error.length > 0
                Layout.fillWidth: true
                implicitHeight: settingsErr.implicitHeight + 16
                radius: 12
                color: root.theme.warningBg
                Label {
                    id: settingsErr
                    anchors.fill: parent
                    anchors.margins: 8
                    text: systemStatus.error || desktop.error
                    color: root.theme.warningInk
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
            }

            Item { Layout.fillHeight: true }

            ActionButton {
                Layout.fillWidth: true
                text: desktop.dashboardPaused ? "退出桌面预览" : "退出预览并恢复仪表盘"
                glyph: "exit"
                danger: true
                onClicked: desktop.requestQuit()
            }

            Label {
                visible: desktop.dashboardPaused
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: "仪表盘当前已暂停，退出后不会自动启动仪表盘"
                font.pixelSize: 11
                color: root.theme.muted
                wrapMode: Text.Wrap
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5D. NOTIFICATION CENTER SHEET
    // -------------------------------------------------------------------------
    property Window notificationList: Sheet {
        section: "notifications"
        preferredWidth: 392
        preferredHeight: 560

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                Label { text: "通知"; font.pixelSize: root.theme.textTitle; font.weight: Font.DemiBold }
                Item { Layout.fillWidth: true }
                ActionButton {
                    visible: notifications.items.length > 0
                    text: "清空"
                    quiet: true
                    onClicked: notifications.clear()
                }
                IconButton { glyph: "close"; tipText: "关闭"; onClicked: root.overlay = "" }
            }

            ListView {
                id: noticeList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 10
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                model: notifications.items

                delegate: Rectangle {
                    required property var modelData
                    width: noticeList.width
                    implicitHeight: Math.max(82, noticeCol.implicitHeight + 24)
                    radius: 16
                    color: "#88ffffff"
                    border.color: root.theme.edgeBright
                    border.width: 1

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 6
                        anchors.topMargin: 10
                        anchors.bottomMargin: 10
                        spacing: 6

                        ColumnLayout {
                            id: noticeCol
                            Layout.fillWidth: true
                            spacing: 4
                            RowLayout {
                                Layout.fillWidth: true
                                Label {
                                    text: modelData.app || "系统通知"
                                    font.pixelSize: 11
                                    font.weight: Font.Medium
                                    color: root.theme.accent
                                }
                                Item { Layout.fillWidth: true }
                                Label {
                                    text: modelData.time || ""
                                    font.pixelSize: 11
                                    color: root.theme.muted
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                text: modelData.summary || ""
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Label {
                                visible: (modelData.body || "").length > 0
                                Layout.fillWidth: true
                                text: modelData.body || ""
                                font.pixelSize: 12
                                color: root.theme.inkSecondary
                                wrapMode: Text.Wrap
                                maximumLineCount: 3
                                elide: Text.ElideRight
                            }
                        }

                        IconButton {
                            Layout.alignment: Qt.AlignTop
                            glyph: "close"
                            glyphSize: 14
                            tipText: "忽略此通知"
                            onClicked: notifications.dismiss(modelData.id)
                        }
                    }
                }

                Column {
                    anchors.centerIn: parent
                    visible: noticeList.count === 0
                    spacing: 10
                    Glyph { anchors.horizontalCenter: parent.horizontalCenter; name: "bell"; width: 30; height: 30; color: root.theme.muted }
                    Label { anchors.horizontalCenter: parent.horizontalCenter; text: "暂时没有通知"; color: root.theme.muted; font.pixelSize: 14 }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5E. WEATHER CITY SEARCH SHEET (Keyboard-safe layout)
    // -------------------------------------------------------------------------
    property Window weatherSettings: Sheet {
        section: "weather"
        preferredWidth: 400
        preferredHeight: 540

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 12

            RowLayout {
                Layout.fillWidth: true
                Label { text: "天气城市"; font.pixelSize: root.theme.textTitle; font.weight: Font.DemiBold }
                Item { Layout.fillWidth: true }
                IconButton {
                    visible: systemStatus.weatherCity.length > 0
                    glyph: "refresh"
                    tipText: "刷新天气"
                    onClicked: systemStatus.refreshWeather()
                }
                IconButton { glyph: "close"; tipText: "关闭"; onClicked: root.overlay = "" }
            }

            // Current configured city status bar
            Rectangle {
                visible: systemStatus.weatherCity.length > 0
                Layout.fillWidth: true
                implicitHeight: 52
                radius: 14
                color: "#88ffffff"
                border.color: root.theme.edgeBright
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 10
                    AppIcon { Layout.preferredWidth: 28; Layout.preferredHeight: 28; iconName: systemStatus.weatherIcon }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Label { text: systemStatus.weatherCity; font.pixelSize: 13; font.weight: Font.DemiBold }
                        Label { text: systemStatus.weather; font.pixelSize: 11; color: root.theme.muted }
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                text: "输入城市名并搜索，仅将所选城市坐标发送至 Open-Meteo。"
                font.pixelSize: 11
                color: root.theme.muted
                wrapMode: Text.Wrap
            }

            // Search input + primary submit side-by-side near top so both stay above Squeekboard
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                TextField {
                    id: cityField
                    Layout.fillWidth: true
                    implicitHeight: 44
                    placeholderText: "城市名 / City"
                    placeholderTextColor: root.theme.muted
                    font.family: root.theme.font
                    font.pixelSize: 14
                    color: root.theme.ink
                    leftPadding: 14
                    rightPadding: 12
                    onActiveFocusChanged: if (activeFocus) desktop.showKeyboard()
                    onAccepted: systemStatus.searchCity(text)
                    background: Rectangle {
                        radius: 12
                        color: root.theme.inputBg
                        border.width: cityField.activeFocus ? 2 : 1
                        border.color: cityField.activeFocus ? root.theme.accent : root.theme.edgeBright
                    }
                }
                ActionButton {
                    text: "搜索"
                    primary: true
                    enabled: cityField.text.trim().length > 0
                    onClicked: systemStatus.searchCity(cityField.text)
                }
            }

            Rectangle {
                visible: systemStatus.error.length > 0
                Layout.fillWidth: true
                implicitHeight: weatherErr.implicitHeight + 14
                radius: 11
                color: root.theme.warningBg
                Label {
                    id: weatherErr
                    anchors.fill: parent
                    anchors.margins: 7
                    text: systemStatus.error
                    color: root.theme.warningInk
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
            }

            ListView {
                id: cityList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 8
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                model: systemStatus.cities

                delegate: AbstractButton {
                    id: cityBtn
                    required property var modelData
                    required property int index
                    width: cityList.width
                    height: 56
                    hoverEnabled: true
                    focusPolicy: Qt.NoFocus
                    leftPadding: 14
                    rightPadding: 14

                    background: Rectangle {
                        radius: 13
                        color: cityBtn.down ? root.theme.controlDown
                               : cityBtn.hovered ? "#b8ffffff" : "#80ffffff"
                        border.color: root.theme.edgeBright
                        border.width: 1
                    }

                    contentItem: RowLayout {
                        spacing: 10
                        Glyph { name: "location"; width: 16; height: 16; color: root.theme.accent }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label { text: cityBtn.modelData.name; font.pixelSize: 13; font.weight: Font.DemiBold; elide: Text.ElideRight; Layout.fillWidth: true }
                            Label { text: cityBtn.modelData.region; font.pixelSize: 11; color: root.theme.muted; elide: Text.ElideRight; Layout.fillWidth: true }
                        }
                    }

                    onClicked: {
                        systemStatus.selectCity(index)
                        root.overlay = ""
                    }
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // 5F. HELP SHEET
    // -------------------------------------------------------------------------
    property Window help: Sheet {
        section: "help"
        preferredWidth: 380
        preferredHeight: 336

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 12

            RowLayout {
                Layout.fillWidth: true
                Label { text: "关于 Latte Desktop"; font.pixelSize: root.theme.textTitle; font.weight: Font.DemiBold }
                Item { Layout.fillWidth: true }
                IconButton { glyph: "close"; tipText: "关闭"; onClicked: root.overlay = "" }
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 54
                radius: 14
                color: "#80ffffff"
                border.color: root.theme.edgeBright
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 10
                    spacing: 12
                    AppIcon { Layout.preferredWidth: 34; Layout.preferredHeight: 34; iconName: "app-launcher"; isApp: true }
                    ColumnLayout {
                        spacing: 2
                        Label { text: "原生 Wayland 玻璃触控桌面"; font.pixelSize: 13; font.weight: Font.DemiBold }
                        Label { text: "Qt Quick 6.8 · Wayfire Kawase Blur"; font.pixelSize: 11; color: root.theme.muted }
                    }
                }
            }

            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                lineHeight: 1.45
                font.pixelSize: 13
                color: root.theme.inkSecondary
                text: "• 点击底部 Dock 启动或聚焦应用，长按可预览名称。\n• 顶栏“视图”可随时隐藏或显示桌面时钟与监控卡。\n• 在“窗口”面板中可切换、最小化或关闭真实窗口。\n"
                      + (desktop.dashboardPaused
                         ? "• 仪表盘当前已暂停；快捷设置底部可退出桌面预览，退出后不会自动启动仪表盘。"
                         : "• 快捷设置底部支持随时退出预览并恢复仪表盘。")
            }

            Item { Layout.fillHeight: true }
        }
    }

    // -------------------------------------------------------------------------
    // 6. D-BUS NOTIFICATION TOAST (Top-center so it never obscures widgets)
    // -------------------------------------------------------------------------
    property Window toast: Window {
        id: toastWin
        visible: root.toastVisible && root.overlay !== "notifications"
        width: 392
        height: 104
        color: "transparent"

        Layers.Window.scope: "latte-toast"
        Layers.Window.layer: Layers.Window.LayerOverlay
        Layers.Window.anchors: Layers.Window.AnchorTop
        Layers.Window.margins.top: 56
        Layers.Window.exclusionZone: 0
        Layers.Window.keyboardInteractivity: Layers.Window.KeyboardInteractivityNone

        onVisibleChanged: if (visible) toastReveal.restart()

        ParallelAnimation {
            id: toastReveal
            NumberAnimation { target: toastWin.contentItem; property: "opacity"; from: 0; to: 1; duration: 180; easing.type: Easing.OutCubic }
            NumberAnimation { target: toastWin.contentItem; property: "y"; from: -10; to: 0; duration: 180; easing.type: Easing.OutCubic }
        }

        Glass {
            anchors.fill: parent
            anchors.margins: 10
            radius: 18
            tint: "#e0f6faff"
            tintBottom: "#d8eaf4ff"
            shadowOpacity: 0.22
            shadowOffset: 8

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 8
                spacing: 8

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    RowLayout {
                        anchors.fill: parent
                        spacing: 12

                        AppIcon {
                            Layout.preferredWidth: 36
                            Layout.preferredHeight: 36
                            iconName: "app-notifications"
                            isApp: true
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Label {
                                Layout.fillWidth: true
                                text: notifications.latestSummary
                                font.pixelSize: 13
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Label {
                                Layout.fillWidth: true
                                text: notifications.latestBody
                                font.pixelSize: 12
                                color: root.theme.inkSecondary
                                wrapMode: Text.Wrap
                                maximumLineCount: 2
                                elide: Text.ElideRight
                            }
                        }
                    }

                    TapHandler {
                        onTapped: {
                            root.overlay = "notifications"
                            root.toastVisible = false
                            notifications.markRead()
                        }
                    }
                }

                IconButton {
                    glyph: "close"
                    glyphSize: 14
                    tipText: "关闭"
                    onClicked: root.toastVisible = false
                }
            }
        }
    }
}
