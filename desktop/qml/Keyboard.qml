import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import org.kde.layershell 1.0 as Layers

Window {
    id: root
    visible: im.visible
    color: "transparent"
    width: Screen.width
    height: 312

    Layers.Window.scope: "latte-keyboard"
    Layers.Window.layer: Layers.Window.LayerOverlay
    Layers.Window.anchors: Layers.Window.AnchorBottom |
        Layers.Window.AnchorLeft | Layers.Window.AnchorRight
    Layers.Window.exclusionZone: im.visible ? 312 : 0
    Layers.Window.keyboardInteractivity: Layers.Window.KeyboardInteractivityNone

    Theme { id: theme }

    Component.onCompleted: console.log("keyboard-ready")


    property bool symbols: false
    property bool shift: false
    property bool latchShift: false
    property bool voiceMode: false

    function press(key) {
        switch (key) {
        case "shift":
            if (shift) { shift = false; latchShift = false }
            else { shift = true; latchShift = true }
            return
        case "backspace": im.backspace(); return
        case "return": im.enter(); return
        case "123": symbols = true; return
        case "abc": symbols = false; return
        }
        if (symbols) { im.commitText(key); if (shift) { shift = false; latchShift = false }; return }
        if (shift) {
            im.commitText(key.toUpperCase())
            if (latchShift) { shift = false; latchShift = false }
        } else {
            im.commitText(key)
        }
    }

    readonly property int keyRadius: 12
    readonly property color keySurface: Qt.rgba(theme.controlBg.r, theme.controlBg.g, theme.controlBg.b, 0.72)
    readonly property color fnKeySurface: Qt.rgba(theme.inkSecondary.r, theme.inkSecondary.g, theme.inkSecondary.b, 0.10)

    Rectangle {
        anchors.fill: parent
        topLeftRadius: theme.radiusWindow
        topRightRadius: theme.radiusWindow
        bottomLeftRadius: 0
        bottomRightRadius: 0
        clip: true
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(theme.glassSheet.r, theme.glassSheet.g, theme.glassSheet.b, 0.82) }
            GradientStop { position: 1.0; color: Qt.rgba(theme.glassSheetIce.r, theme.glassSheetIce.g, theme.glassSheetIce.b, 0.78) }
        }

        // Top 1px specular glass border following the 20px top corners
        Rectangle {
            anchors.fill: parent
            anchors.bottomMargin: -1
            topLeftRadius: theme.radiusWindow
            topRightRadius: theme.radiusWindow
            color: "transparent"
            border.width: 1
            border.color: theme.edgeBright
            z: 2
        }

        // Subtle inner specular sheen along the top rim
        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.topMargin: 1
            anchors.leftMargin: theme.radiusWindow
            anchors.rightMargin: theme.radiusWindow
            height: 1
            color: theme.edgeBright
            opacity: 0.45
            z: 2
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 14
            anchors.topMargin: 12
            anchors.bottomMargin: 12
            spacing: 7

            Repeater {
                model: root.symbols ?
                    [["1","2","3","4","5","6","7","8","9","0"],
                     ["-","/",":",";","(",")","¥","&","@","\""],
                     ["abc",".",",","?","!","'","#","%","*","backspace"]] :
                    [["q","w","e","r","t","y","u","i","o","p"],
                     ["a","s","d","f","g","h","j","k","l"],
                     ["shift","z","x","c","v","b","n","m","backspace"]]
                delegate: RowLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 7

                    Repeater {
                        model: modelData
                        delegate: Rectangle {
                            id: key
                            required property string modelData
                            readonly property bool wide: modelData === "shift" || modelData === "backspace"
                            readonly property bool fnKey: modelData === "shift" || modelData === "backspace" || modelData === "abc"
                            readonly property bool activeKey: root.shift && modelData === "shift"
                            Layout.fillWidth: true
                            Layout.preferredWidth: wide ? 72 : 44
                            Layout.minimumWidth: theme.touchTarget
                            Layout.minimumHeight: theme.touchTarget
                            Layout.fillHeight: true
                            radius: root.keyRadius
                            color: keyArea.pressed ? theme.controlDown :
                                   (activeKey ? theme.accentPill :
                                    (fnKey ? root.fnKeySurface : root.keySurface))
                            border.width: 1
                            border.color: keyArea.pressed ? theme.edgeSubtle :
                                          (activeKey ? Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.45) :
                                           theme.divider)
                            scale: keyArea.pressed ? 0.965 : 1.0

                            Behavior on color { ColorAnimation { duration: theme.animFast } }
                            Behavior on border.color { ColorAnimation { duration: theme.animFast } }
                            Behavior on scale { NumberAnimation { duration: 75; easing.type: Easing.OutCubic } }

                            // Top keycap glass highlight
                            Rectangle {
                                anchors.top: parent.top
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.topMargin: 1
                                anchors.leftMargin: parent.radius - 2
                                anchors.rightMargin: parent.radius - 2
                                height: 1
                                color: theme.edgeBright
                                opacity: keyArea.pressed ? 0.15 : (key.fnKey && !key.activeKey ? 0.55 : 0.9)
                            }

                            // Subtle bottom keycap bevel
                            Rectangle {
                                anchors.bottom: parent.bottom
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.bottomMargin: 1
                                anchors.leftMargin: parent.radius - 2
                                anchors.rightMargin: parent.radius - 2
                                height: 1
                                color: theme.divider
                                opacity: keyArea.pressed ? 0.0 : 0.85
                            }

                            Text {
                                anchors.centerIn: parent
                                text: {
                                    if (key.modelData === "shift") return root.shift ? "⇧" : "⇧"
                                    if (key.modelData === "backspace") return "⌫"
                                    return root.shift && !root.symbols ? key.modelData.toUpperCase() : key.modelData
                                }
                                font.family: theme.font
                                font.pixelSize: key.modelData === "abc" ? 16 : (key.fnKey ? 20 : 22)
                                font.weight: key.modelData === "abc" ? Font.Medium : Font.Normal
                                color: key.activeKey ? theme.accent : (key.fnKey ? theme.inkSecondary : theme.ink)
                            }

                            // Active shift indicator dot
                            Rectangle {
                                visible: key.activeKey
                                anchors.horizontalCenter: parent.horizontalCenter
                                anchors.bottom: parent.bottom
                                anchors.bottomMargin: 7
                                width: 4
                                height: 4
                                radius: 2
                                color: theme.accent
                            }

                            MouseArea {
                                id: keyArea
                                anchors.fill: parent
                                onClicked: root.press(key.modelData)
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 7

                Rectangle {
                    Layout.preferredWidth: 84
                    Layout.minimumWidth: theme.touchTarget
                    Layout.minimumHeight: theme.touchTarget
                    Layout.fillHeight: true
                    radius: root.keyRadius
                    color: layerArea.pressed ? theme.controlDown : root.fnKeySurface
                    border.width: 1
                    border.color: layerArea.pressed ? theme.edgeSubtle : theme.divider
                    scale: layerArea.pressed ? 0.965 : 1.0

                    Behavior on color { ColorAnimation { duration: theme.animFast } }
                    Behavior on border.color { ColorAnimation { duration: theme.animFast } }
                    Behavior on scale { NumberAnimation { duration: 75; easing.type: Easing.OutCubic } }

                    Rectangle {
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.topMargin: 1
                        anchors.leftMargin: parent.radius - 2
                        anchors.rightMargin: parent.radius - 2
                        height: 1
                        color: theme.edgeBright
                        opacity: layerArea.pressed ? 0.15 : 0.55
                    }

                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottomMargin: 1
                        anchors.leftMargin: parent.radius - 2
                        anchors.rightMargin: parent.radius - 2
                        height: 1
                        color: theme.divider
                        opacity: layerArea.pressed ? 0.0 : 0.85
                    }

                    Text {
                        anchors.centerIn: parent
                        text: root.symbols ? "abc" : "123"
                        font.family: theme.font
                        font.pixelSize: 16
                        font.weight: Font.Medium
                        color: theme.inkSecondary
                    }
                    MouseArea {
                        id: layerArea
                        anchors.fill: parent
                        onClicked: root.press(root.symbols ? "abc" : "123")
                    }
                }

                Rectangle {
                    id: spaceKey
                    Layout.fillWidth: true
                    Layout.minimumWidth: theme.touchTarget
                    Layout.minimumHeight: theme.touchTarget
                    Layout.fillHeight: true
                    radius: root.keyRadius
                    color: spaceArea.pressed && !root.voiceMode ? theme.controlDown : root.keySurface
                    border.width: root.voiceMode ? 2 : 1
                    border.color: root.voiceMode ? theme.danger : (spaceArea.pressed ? theme.edgeSubtle : theme.divider)
                    scale: spaceArea.pressed && !root.voiceMode ? 0.985 : 1.0

                    Behavior on color { ColorAnimation { duration: theme.animFast } }
                    Behavior on border.color { ColorAnimation { duration: theme.animFast } }
                    Behavior on scale { NumberAnimation { duration: 75; easing.type: Easing.OutCubic } }

                    // Subtle rose-glass wash when recording
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 1
                        radius: Math.max(0, parent.radius - 1)
                        color: theme.dangerSoft
                        opacity: root.voiceMode ? 1.0 : 0.0
                        Behavior on opacity { NumberAnimation { duration: theme.animFast } }
                    }

                    Rectangle {
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.topMargin: 1
                        anchors.leftMargin: parent.radius - 2
                        anchors.rightMargin: parent.radius - 2
                        height: 1
                        color: theme.edgeBright
                        opacity: spaceArea.pressed || root.voiceMode ? 0.2 : 0.9
                    }

                    Rectangle {
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottomMargin: 1
                        anchors.leftMargin: parent.radius - 2
                        anchors.rightMargin: parent.radius - 2
                        height: 1
                        color: theme.divider
                        opacity: spaceArea.pressed || root.voiceMode ? 0.0 : 0.85
                    }

                    Row {
                        anchors.centerIn: parent
                        spacing: 7

                        Item {
                            width: 12
                            height: 12
                            anchors.verticalCenter: parent.verticalCenter

                            Rectangle {
                                anchors.centerIn: parent
                                width: 12
                                height: 12
                                radius: 6
                                color: theme.dangerSoft
                                visible: root.voiceMode
                                SequentialAnimation on scale {
                                    running: root.voiceMode
                                    loops: Animation.Infinite
                                    NumberAnimation { from: 0.85; to: 1.45; duration: 650; easing.type: Easing.InOutSine }
                                    NumberAnimation { from: 1.45; to: 0.85; duration: 650; easing.type: Easing.InOutSine }
                                }
                                SequentialAnimation on opacity {
                                    running: root.voiceMode
                                    loops: Animation.Infinite
                                    NumberAnimation { from: 0.9; to: 0.25; duration: 650; easing.type: Easing.InOutSine }
                                    NumberAnimation { from: 0.25; to: 0.9; duration: 650; easing.type: Easing.InOutSine }
                                }
                            }

                            Rectangle {
                                anchors.centerIn: parent
                                width: 6
                                height: 6
                                radius: 3
                                color: root.voiceMode ? theme.danger : theme.muted
                                opacity: root.voiceMode ? 1.0 : 0.45
                                Behavior on color { ColorAnimation { duration: theme.animFast } }
                                Behavior on opacity { NumberAnimation { duration: theme.animFast } }
                            }
                        }

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: root.voiceMode ? "松开转文字…" : "空格 · 长按说话"
                            font.family: theme.font
                            font.pixelSize: root.voiceMode ? 15 : 13
                            font.weight: root.voiceMode ? Font.Medium : Font.Normal
                            color: root.voiceMode ? theme.danger : theme.muted
                            Behavior on color { ColorAnimation { duration: theme.animFast } }
                        }
                    }

                    Timer {
                        id: holdTimer
                        interval: 420
                        onTriggered: {
                            root.voiceMode = true
                            im.startVoice()
                        }
                    }
                    MouseArea {
                        id: spaceArea
                        anchors.fill: parent
                        onPressedChanged: {
                            if (pressed) {
                                holdTimer.start()
                            } else if (holdTimer.running) {
                                holdTimer.stop()
                                im.commitText(" ")
                            } else if (root.voiceMode) {
                                root.voiceMode = false
                                im.stopVoice()
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.preferredWidth: 108
                    Layout.minimumWidth: theme.touchTarget
                    Layout.minimumHeight: theme.touchTarget
                    Layout.fillHeight: true
                    radius: root.keyRadius
                    color: returnArea.pressed ? theme.accentPressed : theme.accent
                    border.width: 1
                    border.color: returnArea.pressed ? theme.accentPressed : Qt.rgba(1, 1, 1, 0.22)
                    scale: returnArea.pressed ? 0.965 : 1.0

                    Behavior on color { ColorAnimation { duration: theme.animFast } }
                    Behavior on scale { NumberAnimation { duration: 75; easing.type: Easing.OutCubic } }

                    // Subtle glossy top highlight on accent return key
                    Rectangle {
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.topMargin: 1
                        anchors.leftMargin: parent.radius - 2
                        anchors.rightMargin: parent.radius - 2
                        height: 1
                        color: theme.edgeBright
                        opacity: returnArea.pressed ? 0.1 : 0.4
                    }

                    Text {
                        anchors.centerIn: parent
                        text: "换行"
                        font.family: theme.font
                        font.pixelSize: 17
                        font.weight: Font.Medium
                        color: theme.accentText
                    }
                    MouseArea {
                        id: returnArea
                        anchors.fill: parent
                        onClicked: root.press("return")
                    }
                }

                // Fold the keyboard away. Deliberately a full key outside the
                // typing cluster so a mistyped character never hides the board.
                Rectangle {
                    id: hideKey
                    Layout.preferredWidth: 78
                    Layout.minimumWidth: theme.touchTarget
                    Layout.minimumHeight: theme.touchTarget
                    Layout.fillHeight: true
                    radius: root.keyRadius
                    color: hideArea.pressed ? theme.controlDown : root.fnKeySurface
                    border.width: 1
                    border.color: hideArea.pressed ? theme.edgeSubtle : theme.divider
                    scale: hideArea.pressed ? 0.965 : 1.0

                    Behavior on color { ColorAnimation { duration: theme.animFast } }
                    Behavior on scale { NumberAnimation { duration: 75; easing.type: Easing.OutCubic } }

                    Column {
                        anchors.centerIn: parent
                        spacing: 1
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: "⌄"
                            font.family: theme.font
                            font.pixelSize: 20
                            color: theme.inkSecondary
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: "收起"
                            font.family: theme.font
                            font.pixelSize: 11
                            color: theme.muted
                        }
                    }

                    MouseArea {
                        id: hideArea
                        anchors.fill: parent
                        onClicked: im.hide()
                    }
                }
            }
        }
    }
}
