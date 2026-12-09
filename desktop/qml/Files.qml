import QtQuick
import QtQuick.Controls
import QtQuick.Effects
import QtQuick.Layouts
import QtQuick.Window

Window {
    id: root
    visible: true
    title: "文件 — " + files.currentPath
    width: Math.min(980, Screen.desktopAvailableWidth)
    height: Math.min(660, Screen.desktopAvailableHeight)
    minimumWidth: Math.min(660, Screen.desktopAvailableWidth)
    minimumHeight: Math.min(420, Screen.desktopAvailableHeight)
    maximumWidth: Screen.desktopAvailableWidth
    maximumHeight: Screen.desktopAvailableHeight
    flags: Qt.FramelessWindowHint | Qt.Window
    color: "transparent"

    property Theme theme: Theme {}
    property bool listMode: false
    property real iconSize: 60
    readonly property real minIconSize: 48
    readonly property real maxIconSize: 88
    readonly property real listIconSize: Math.round(26 + (iconSize - minIconSize) * 0.35)
    readonly property real windowRadius: visibility === Window.Maximized ? 0 : theme.radiusWindow
    readonly property bool dialogOpen: nameDialog.opened || trashDialog.opened
    readonly property bool editingText: location.activeFocus || searchField.activeFocus || nameField.activeFocus
    readonly property string selectedPath: browser.currentItem ? browser.currentItem.path : ""
    readonly property string selectedName: browser.currentItem ? browser.currentItem.name : ""
    readonly property bool selectedIsDir: browser.currentItem ? browser.currentItem.directory : false

    function setIconSize(sz) {
        const next = Math.round(Math.max(minIconSize, Math.min(maxIconSize, sz)))
        if (next !== iconSize) iconSize = next
    }

    function selectItem(item) {
        browser.currentIndex = item.index
        browser.forceActiveFocus()
    }

    function showContext(item) {
        selectItem(item)
        const point = item.mapToItem(card, item.width * 0.5, item.height * 0.55)
        const px = Math.max(12, Math.min(card.width - contextMenu.width - 12, point.x))
        const py = Math.max(12, Math.min(card.height - contextMenu.implicitHeight - 12, point.y))
        contextMenu.popup(px, py)
    }

    function showActionMenu(anchorItem) {
        const pt = anchorItem.mapToItem(card, 0, -contextMenu.implicitHeight - 6)
        const px = Math.max(12, Math.min(card.width - contextMenu.width - 12, pt.x - contextMenu.width + anchorItem.width))
        const py = Math.max(12, Math.min(card.height - contextMenu.implicitHeight - 12, pt.y))
        contextMenu.popup(px, py)
    }

    function editName(renaming) {
        if (renaming && !selectedPath) return
        nameDialog.renaming = renaming
        nameDialog.targetPath = selectedPath
        nameField.text = renaming ? selectedName : ""
        nameDialog.open()
    }

    function confirmTrash() {
        if (!selectedPath) return
        trashDialog.targetPath = selectedPath
        trashDialog.targetName = selectedName
        trashDialog.open()
    }

    function maximize() {
        if (visibility === Window.Maximized) showNormal()
        else showMaximized()
    }

    Connections {
        target: files
        function onCurrentPathChanged() {
            location.text = files.currentPath
            searchField.clear()
        }
        function onModelReset() {
            browser.currentIndex = -1
        }
    }

    Shortcut { sequence: "Ctrl+L"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen; onActivated: { location.forceActiveFocus(); location.selectAll() } }
    Shortcut { sequence: "Ctrl+F"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen; onActivated: { searchField.forceActiveFocus(); searchField.selectAll() } }
    Shortcut { sequence: "Alt+Left"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen && files.canBack; onActivated: files.back() }
    Shortcut { sequence: "Alt+Right"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen && files.canForward; onActivated: files.forward() }
    Shortcut { sequence: "Alt+Up"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen && files.currentPath !== "/"; onActivated: files.up() }
    Shortcut { sequence: "F5"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen; onActivated: files.refresh() }
    Shortcut { sequence: "Ctrl+Shift+N"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen && !root.editingText; onActivated: root.editName(false) }
    Shortcut { sequence: "F2"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen && !root.editingText && browser.activeFocus && !!root.selectedPath; onActivated: root.editName(true) }
    Shortcut { sequence: "Delete"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen && !root.editingText && browser.activeFocus && !!root.selectedPath; onActivated: root.confirmTrash() }
    Shortcut { sequence: "Ctrl+C"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen && !root.editingText && browser.activeFocus && !!root.selectedPath && !root.selectedIsDir; onActivated: files.copy(root.selectedPath) }
    Shortcut { sequence: "Ctrl+V"; context: Qt.ApplicationShortcut; enabled: !root.dialogOpen && !root.editingText && browser.activeFocus && files.canPaste; onActivated: files.paste() }

    // -------------------------------------------------------------------------
    // SHARED UNIFIED UI CONTROLS
    // -------------------------------------------------------------------------
    component CopyText: Text {
        color: root.theme.ink
        font.family: root.theme.font
        font.pixelSize: root.theme.textBody
        textFormat: Text.PlainText
        renderType: Text.NativeRendering
    }

    component GlassTip: ToolTip {
        id: tip
        property bool above: false
        delay: 520
        timeout: 2200
        x: parent ? Math.round((parent.width - width) / 2) : 0
        y: parent ? (above ? -height - 6 : parent.height + 4) : 0
        topPadding: 5
        bottomPadding: 5
        leftPadding: 10
        rightPadding: 10
        contentItem: Text {
            text: tip.text
            color: "#f6faff"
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

    component GlassButton: AbstractButton {
        id: control
        property string glyph: ""
        property bool accent: false
        property bool danger: false
        property bool quiet: false
        property string tipText: ""

        implicitWidth: Math.max(44, innerRow.implicitWidth + (text.length > 0 ? 22 : 14))
        implicitHeight: 44
        hoverEnabled: true
        Accessible.name: text || tipText
        opacity: enabled ? 1.0 : 0.38

        background: Item {
            Rectangle {
                anchors.fill: parent
                anchors.topMargin: 4
                anchors.bottomMargin: 4
                radius: 10
                color: control.accent
                       ? (control.down ? root.theme.accentPressed : control.hovered ? root.theme.accentHover : root.theme.accent)
                       : control.danger
                         ? (control.down ? "#36e24d5c" : control.hovered ? root.theme.dangerSoft : "#78ffffff")
                         : control.down ? root.theme.controlDown
                         : control.hovered ? root.theme.controlHover
                         : control.quiet ? "transparent" : root.theme.controlBg
                border.width: control.activeFocus ? 2 : (control.quiet && !control.hovered ? 0 : 1)
                border.color: control.activeFocus ? root.theme.accent
                              : control.accent ? "#55ffffff"
                              : control.danger && control.hovered ? "#66e24d5c"
                              : root.theme.edgeBright
                Behavior on color { ColorAnimation { duration: root.theme.animFast } }
            }
        }

        contentItem: Item {
            implicitWidth: innerRow.implicitWidth
            implicitHeight: innerRow.implicitHeight
            Row {
                id: innerRow
                anchors.centerIn: parent
                spacing: 6
                Glyph {
                    visible: control.glyph !== ""
                    name: control.glyph
                    width: 16
                    height: 16
                    color: control.accent ? "#ffffff"
                           : control.danger ? root.theme.danger : root.theme.ink
                    anchors.verticalCenter: parent.verticalCenter
                }
                CopyText {
                    visible: control.text.length > 0
                    text: control.text
                    font.pixelSize: 13
                    font.weight: control.accent ? Font.Medium : Font.Normal
                    color: control.accent ? "#ffffff"
                           : control.danger ? root.theme.danger : root.theme.ink
                    anchors.verticalCenter: parent.verticalCenter
                    elide: Text.ElideRight
                }
            }
        }

        property bool tipAbove: false

        GlassTip {
            parent: control
            visible: control.hovered && (control.tipText.length > 0)
            above: control.tipAbove
            text: control.tipText
        }
    }

    component GlassField: TextField {
        id: field
        property string leadingGlyph: ""
        implicitHeight: 40
        color: root.theme.ink
        placeholderTextColor: root.theme.muted
        selectionColor: root.theme.accent
        selectedTextColor: "#ffffff"
        font.family: root.theme.font
        font.pixelSize: 13
        leftPadding: leadingGlyph !== "" ? 36 : 12
        rightPadding: 12
        selectByMouse: true
        onActiveFocusChanged: if (activeFocus) files.showKeyboard()

        background: Rectangle {
            radius: 11
            color: root.theme.inputBg
            border.width: field.activeFocus ? 2 : 1
            border.color: field.activeFocus ? root.theme.accent : root.theme.edgeBright
        }

        Glyph {
            visible: field.leadingGlyph !== ""
            x: 11
            anchors.verticalCenter: parent.verticalCenter
            name: field.leadingGlyph
            width: 16
            height: 16
            color: root.theme.muted
        }
    }

    component MenuChoice: MenuItem {
        id: choice
        property string glyph: ""
        property bool danger: false
        implicitHeight: 44
        font.family: root.theme.font
        contentItem: RowLayout {
            spacing: 10
            Glyph {
                Layout.leftMargin: 6
                visible: choice.glyph !== ""
                name: choice.glyph
                width: 16
                height: 16
                color: choice.danger ? root.theme.danger : root.theme.inkSecondary
                opacity: choice.enabled ? 1.0 : 0.4
            }
            CopyText {
                Layout.fillWidth: true
                text: choice.text
                color: choice.danger ? root.theme.danger : root.theme.ink
                opacity: choice.enabled ? 1.0 : 0.4
                verticalAlignment: Text.AlignVCenter
            }
        }
        background: Rectangle {
            radius: 9
            color: choice.highlighted ? (choice.danger ? root.theme.dangerSoft : root.theme.accentSoft) : "transparent"
        }
    }

    // -------------------------------------------------------------------------
    // MAIN FROSTED FINDER WINDOW SURFACE (True anti-aliased rounded mask)
    // -------------------------------------------------------------------------
    Item {
        id: card
        anchors.fill: parent

        // Static anti-aliased rounded mask (active only when windowed; disabled when maximized)
        Item {
            id: windowMask
            anchors.fill: parent
            visible: false
            layer.enabled: root.windowRadius > 0
            layer.smooth: true

            Rectangle {
                anchors.fill: parent
                radius: root.windowRadius
                color: "#ffffffff"
                antialiasing: true
            }
        }

        // Single masked window body: guarantees sidebar and all children clip cleanly to rounded corners with alpha 0 outside
        Item {
            id: maskedBody
            anchors.fill: parent
            layer.enabled: root.windowRadius > 0
            layer.smooth: true
            layer.effect: MultiEffect {
                maskEnabled: true
                maskSource: windowMask
                maskThresholdMin: 0.5
                maskSpreadAtMin: 1.0
            }

            Rectangle {
                anchors.fill: parent
                color: root.theme.glassWindow
            }

            RowLayout {
                anchors.fill: parent
                spacing: 0

            // -----------------------------------------------------------------
            // LEFT SIDEBAR (Translucent ice-blue macOS Finder sidebar)
            // -----------------------------------------------------------------
            Rectangle {
                id: sidebar
                Layout.preferredWidth: root.width < 760 ? 156 : 190
                Layout.fillHeight: true
                color: root.theme.glassSidebar

                // Subtle right separator line
                Rectangle {
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.right: parent.right
                    width: 1
                    color: "#77ffffff"
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    anchors.topMargin: 6
                    anchors.bottomMargin: 10
                    spacing: 4

                    // Traffic lights & window drag strip
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 44

                        DragHandler {
                            target: null
                            acceptedButtons: Qt.LeftButton
                            onActiveChanged: if (active) root.startSystemMove()
                        }
                        TapHandler {
                            acceptedButtons: Qt.LeftButton
                            onDoubleTapped: root.maximize()
                        }

                        Row {
                            anchors.left: parent.left
                            anchors.leftMargin: 2
                            anchors.verticalCenter: parent.verticalCenter
                            spacing: 0

                            Repeater {
                                model: [
                                    { label: "关闭", color: "#ff5f57", border: "#e0443e", symbol: "×" },
                                    { label: "最小化", color: "#febc2e", border: "#d89e24", symbol: "−" },
                                    { label: "最大化", color: "#28c840", border: "#1aab29", symbol: "+" }
                                ]
                                delegate: AbstractButton {
                                    id: traffic
                                    required property int index
                                    required property var modelData
                                    width: 34
                                    height: 44
                                    hoverEnabled: true
                                    Accessible.name: modelData.label

                                    background: Item {
                                        Rectangle {
                                            anchors.centerIn: parent
                                            width: 14
                                            height: 14
                                            radius: 7
                                            color: traffic.modelData.color
                                            border.width: traffic.activeFocus ? 2 : 1
                                            border.color: traffic.activeFocus ? root.theme.accent : traffic.modelData.border
                                            scale: traffic.down ? 0.90 : 1.0
                                            Behavior on scale { NumberAnimation { duration: 90 } }
                                        }
                                    }

                                    contentItem: CopyText {
                                        text: traffic.hovered ? traffic.modelData.symbol : ""
                                        color: "#883a1d14"
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                        font.pixelSize: 11
                                        font.weight: Font.Bold
                                    }

                                    onClicked: {
                                        if (index === 0) root.close()
                                        else if (index === 1) root.showMinimized()
                                        else root.maximize()
                                    }

                                    GlassTip {
                                        parent: traffic
                                        visible: traffic.hovered
                                        text: traffic.modelData.label
                                    }
                                }
                            }
                        }
                    }

                    CopyText {
                        text: "位置"
                        color: root.theme.muted
                        font.pixelSize: 11
                        font.weight: Font.Medium
                        Layout.leftMargin: 10
                        Layout.topMargin: 4
                        Layout.bottomMargin: 4
                    }

                    // Color-coded sidebar location shortcuts
                    Repeater {
                        model: files.shortcuts
                        delegate: AbstractButton {
                            id: shortcutBtn
                            required property var modelData
                            readonly property bool current: files.currentPath === modelData.path
                            Layout.fillWidth: true
                            Layout.preferredHeight: 42
                            hoverEnabled: true
                            Accessible.name: modelData.name

                            background: Rectangle {
                                radius: 11
                                color: shortcutBtn.current ? "#c6ffffff"
                                       : shortcutBtn.down ? root.theme.controlDown
                                       : shortcutBtn.hovered ? "#72ffffff" : "transparent"
                                border.width: shortcutBtn.activeFocus ? 2 : (shortcutBtn.current ? 1 : 0)
                                border.color: shortcutBtn.activeFocus ? root.theme.accent : root.theme.edgeBright
                                Behavior on color { ColorAnimation { duration: root.theme.animFast } }
                            }

                            contentItem: RowLayout {
                                spacing: 9
                                AppIcon {
                                    Layout.leftMargin: 6
                                    Layout.preferredWidth: 24
                                    Layout.preferredHeight: 24
                                    iconName: shortcutBtn.modelData.icon
                                    itemName: shortcutBtn.modelData.name
                                    isDirectory: true
                                }
                                CopyText {
                                    Layout.fillWidth: true
                                    text: shortcutBtn.modelData.name
                                    font.pixelSize: 13
                                    font.weight: shortcutBtn.current ? Font.DemiBold : Font.Normal
                                    color: shortcutBtn.current ? root.theme.accent : root.theme.ink
                                    elide: Text.ElideRight
                                }
                            }

                            onClicked: files.navigate(modelData.path)
                        }
                    }

                    Item { Layout.fillHeight: true }

                    // Show / Hide hidden files toggle
                    GlassButton {
                        Layout.fillWidth: true
                        glyph: files.showHidden ? "eye" : "eye-off"
                        text: files.showHidden ? "隐藏隐含文件" : "显示隐含文件"
                        onClicked: files.showHidden = !files.showHidden
                    }
                }
            }

            // -----------------------------------------------------------------
            // RIGHT MAIN PANE (Toolbar + Search/Actions + File Browser + Footer)
            // -----------------------------------------------------------------
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Unified Top Navigation & View Toolbar (draggable in empty zones)
                Item {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 56

                    DragHandler {
                        target: null
                        acceptedButtons: Qt.LeftButton
                        onActiveChanged: if (active) root.startSystemMove()
                    }
                    TapHandler {
                        acceptedButtons: Qt.LeftButton
                        onDoubleTapped: root.maximize()
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: 6

                        GlassButton {
                            glyph: "chevron-left"
                            tipText: "后退"
                            quiet: true
                            enabled: files.canBack
                            onClicked: files.back()
                        }
                        GlassButton {
                            glyph: "chevron-right"
                            tipText: "前进"
                            quiet: true
                            enabled: files.canForward
                            onClicked: files.forward()
                        }
                        GlassButton {
                            glyph: "arrow-up"
                            tipText: "上一级"
                            quiet: true
                            enabled: files.currentPath !== "/"
                            onClicked: files.up()
                        }

                        // Editable location bar with integrated Go & Refresh actions
                        GlassField {
                            id: location
                            Layout.fillWidth: true
                            Layout.minimumWidth: 100
                            leadingGlyph: "home"
                            text: files.currentPath
                            Accessible.name: "文件夹路径"
                            Keys.onEscapePressed: {
                                text = files.currentPath
                                browser.forceActiveFocus()
                            }
                            onAccepted: {
                                files.navigate(text)
                                browser.forceActiveFocus()
                            }
                        }

                        GlassButton {
                            text: "前往"
                            tipText: "打开输入路径"
                            onClicked: {
                                files.navigate(location.text)
                                browser.forceActiveFocus()
                            }
                        }

                        GlassButton {
                            glyph: "refresh"
                            tipText: "刷新"
                            quiet: true
                            onClicked: files.refresh()
                        }

                        // Segmented Grid / List view toggle pill (44dp touch targets)
                        Item {
                            Layout.preferredWidth: 92
                            Layout.preferredHeight: 44

                            Rectangle {
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width
                                height: 36
                                radius: 10
                                color: "#72ffffff"
                                border.color: root.theme.edgeBright
                                border.width: 1
                            }

                            Row {
                                anchors.fill: parent
                                AbstractButton {
                                    id: gridModeBtn
                                    width: 46; height: 44
                                    hoverEnabled: true
                                    Accessible.name: "网格视图"
                                    onClicked: root.listMode = false
                                    background: Item {
                                        Rectangle {
                                            anchors.centerIn: parent
                                            width: 42; height: 32; radius: 8
                                            color: !root.listMode ? "#ffffff" : (gridModeBtn.hovered ? "#66ffffff" : "transparent")
                                            border.width: gridModeBtn.activeFocus ? 2 : 0
                                            border.color: root.theme.accent
                                        }
                                    }
                                    contentItem: Item {
                                        Glyph { anchors.centerIn: parent; name: "view-grid"; width: 16; height: 16; color: !root.listMode ? root.theme.accent : root.theme.muted }
                                    }
                                    GlassTip { parent: gridModeBtn; visible: gridModeBtn.hovered; text: "网格视图" }
                                }

                                AbstractButton {
                                    id: listModeBtn
                                    width: 46; height: 44
                                    hoverEnabled: true
                                    Accessible.name: "列表视图"
                                    onClicked: root.listMode = true
                                    background: Item {
                                        Rectangle {
                                            anchors.centerIn: parent
                                            width: 42; height: 32; radius: 8
                                            color: root.listMode ? "#ffffff" : (listModeBtn.hovered ? "#66ffffff" : "transparent")
                                            border.width: listModeBtn.activeFocus ? 2 : 0
                                            border.color: root.theme.accent
                                        }
                                    }
                                    contentItem: Item {
                                        Glyph { anchors.centerIn: parent; name: "view-list"; width: 16; height: 16; color: root.listMode ? root.theme.accent : root.theme.muted }
                                    }
                                    GlassTip { parent: listModeBtn; visible: listModeBtn.hovered; text: "列表视图" }
                                }
                            }
                        }
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: "#55ffffff"
                    }
                }

                // Secondary Search + New Folder + Paste bar
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    Layout.topMargin: 8
                    Layout.bottomMargin: 6
                    spacing: 8

                    GlassField {
                        id: searchField
                        Layout.fillWidth: true
                        Layout.minimumWidth: 90
                        leadingGlyph: "search"
                        placeholderText: "搜索当前文件夹…"
                        rightPadding: searchField.text.length > 0 ? 40 : 12
                        Accessible.name: "按名称搜索"
                        Keys.onEscapePressed: browser.forceActiveFocus()
                        onTextChanged: files.search(text)

                        AbstractButton {
                            visible: searchField.text.length > 0
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            width: 36; height: 36
                            onClicked: searchField.clear()
                            background: Item {}
                            contentItem: Item {
                                Glyph { anchors.centerIn: parent; name: "close"; width: 14; height: 14; color: root.theme.muted }
                            }
                        }
                    }

                    GlassButton {
                        glyph: "folder-plus"
                        text: "新建文件夹"
                        tipText: "新建文件夹 (Ctrl+Shift+N)"
                        onClicked: root.editName(false)
                    }

                    GlassButton {
                        glyph: "paste"
                        text: "粘贴"
                        enabled: files.canPaste
                        tipText: "粘贴已复制的文件"
                        onClicked: files.paste()
                    }
                }

                // Error banner (visible whenever FileModel reports an error)
                Rectangle {
                    visible: files.error.length > 0
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    Layout.bottomMargin: 6
                    Layout.preferredHeight: Math.max(46, errLabel.implicitHeight + 16)
                    radius: 12
                    color: root.theme.warningBg
                    border.color: "#44e24d5c"
                    border.width: 1

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 6
                        spacing: 8
                        CopyText {
                            id: errLabel
                            Layout.fillWidth: true
                            text: files.error
                            color: root.theme.warningInk
                            font.pixelSize: 12
                            wrapMode: Text.WrapAnywhere
                            maximumLineCount: 2
                            elide: Text.ElideRight
                        }
                        GlassButton {
                            text: "重试"
                            quiet: true
                            onClicked: files.refresh()
                        }
                    }
                }

                // File Browser Surface (Grid / List View)
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    radius: 15
                    color: root.theme.glassContent
                    border.color: browser.activeFocus ? "#662b7ff7" : "#88ffffff"
                    border.width: 1

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 6
                        spacing: 0

                        // List mode column headers
                        Item {
                            visible: root.listMode
                            Layout.fillWidth: true
                            Layout.preferredHeight: 30
                            CopyText { x: root.listIconSize + 22; height: parent.height; text: "名称"; color: root.theme.muted; font.pixelSize: 11; font.weight: Font.Medium; verticalAlignment: Text.AlignVCenter }
                            CopyText { x: parent.width * 0.56; height: parent.height; text: "大小"; color: root.theme.muted; font.pixelSize: 11; font.weight: Font.Medium; verticalAlignment: Text.AlignVCenter }
                            CopyText { x: parent.width * 0.74; height: parent.height; text: "修改时间"; color: root.theme.muted; font.pixelSize: 11; font.weight: Font.Medium; verticalAlignment: Text.AlignVCenter }
                            Rectangle { anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom; height: 1; color: root.theme.divider }
                        }

                        GridView {
                            id: browser
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: files
                            currentIndex: -1
                            focus: true
                            activeFocusOnTab: true
                            interactive: !pinchHandler.active
                            flickableDirection: Flickable.VerticalFlick
                            cellWidth: root.listMode
                                       ? Math.max(1, width)
                                       : Math.max(104, Math.floor(width / Math.max(2, Math.floor(width / (root.iconSize + 72)))))
                            cellHeight: root.listMode ? Math.max(46, root.listIconSize + 18) : (root.iconSize + 74)
                            keyNavigationEnabled: true
                            keyNavigationWraps: false
                            boundsBehavior: Flickable.StopAtBounds
                            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                            onActiveFocusChanged: {
                                if (activeFocus && currentIndex < 0 && count > 0) currentIndex = 0
                            }
                            Keys.onPressed: function(event) {
                                if (currentIndex < 0 && count > 0
                                    && (event.key === Qt.Key_Down || event.key === Qt.Key_Right
                                        || event.key === Qt.Key_Up || event.key === Qt.Key_Left)) {
                                    currentIndex = 0
                                    event.accepted = true
                                }
                            }
                            Keys.onReturnPressed: if (root.selectedPath) files.open(root.selectedPath)
                            Keys.onEnterPressed: if (root.selectedPath) files.open(root.selectedPath)

                            // Two-finger pinch zoom (48..88dp) + two-finger horizontal swipe Back/Forward
                            // Single-finger touches never activate PinchHandler, preserving pure inertial vertical flicking
                            PinchHandler {
                                id: pinchHandler
                                target: null
                                acceptedDevices: PointerDevice.TouchScreen | PointerDevice.TouchPad
                                minimumScale: 0.4
                                maximumScale: 2.5
                                property real startIconSize: 60
                                property bool pinchZoomed: false
                                property bool swipeTriggered: false

                                onActiveChanged: {
                                    if (active) {
                                        startIconSize = root.iconSize
                                        pinchZoomed = false
                                        swipeTriggered = false
                                    }
                                }

                                onActiveScaleChanged: {
                                    if (!active || swipeTriggered) return
                                    if (Math.abs(activeScale - 1.0) > 0.08) {
                                        pinchZoomed = true
                                    }
                                    if (pinchZoomed) {
                                        root.setIconSize(startIconSize * activeScale)
                                        zoomHudTimer.restart()
                                    }
                                }

                                onActiveTranslationChanged: {
                                    if (!active || pinchZoomed || swipeTriggered) return
                                    const dx = activeTranslation.x
                                    const dy = activeTranslation.y
                                    if (Math.abs(dx) >= 72 && Math.abs(dx) > Math.abs(dy) * 1.8) {
                                        if (dx > 0 && files.canBack) {
                                            swipeTriggered = true
                                            files.back()
                                        } else if (dx < 0 && files.canForward) {
                                            swipeTriggered = true
                                            files.forward()
                                        }
                                    }
                                }
                            }

                            // Mouse / TouchPad Ctrl + Wheel icon zoom (plain wheel scrolls GridView normally)
                            WheelHandler {
                                id: zoomWheel
                                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                acceptedModifiers: Qt.ControlModifier
                                target: null
                                onWheel: function(event) {
                                    const delta = event.angleDelta.y !== 0 ? event.angleDelta.y : event.pixelDelta.y
                                    if (delta > 0) root.setIconSize(root.iconSize + 4)
                                    else if (delta < 0) root.setIconSize(root.iconSize - 4)
                                    zoomHudTimer.restart()
                                    event.accepted = true
                                }
                            }

                            // Clear selection ONLY when tapping empty space (DragThreshold yields immediately to flick scrolling)
                            TapHandler {
                                acceptedButtons: Qt.LeftButton
                                gesturePolicy: TapHandler.DragThreshold
                                onTapped: function(eventPoint) {
                                    if (browser.indexAt(eventPoint.position.x + browser.contentX, eventPoint.position.y + browser.contentY) < 0) {
                                        browser.currentIndex = -1
                                        browser.forceActiveFocus()
                                    }
                                }
                            }
                            TapHandler {
                                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                acceptedButtons: Qt.RightButton
                                gesturePolicy: TapHandler.DragThreshold
                                onTapped: function(eventPoint) {
                                    if (browser.indexAt(eventPoint.position.x + browser.contentX, eventPoint.position.y + browser.contentY) < 0) {
                                        browser.currentIndex = -1
                                        const pt = browser.mapToItem(card, eventPoint.position.x, eventPoint.position.y)
                                        const px = Math.max(12, Math.min(card.width - contextMenu.width - 12, pt.x))
                                        const py = Math.max(12, Math.min(card.height - contextMenu.implicitHeight - 12, pt.y))
                                        contextMenu.popup(px, py)
                                    }
                                }
                            }

                            delegate: Item {
                                id: entry
                                required property int index
                                required property string name
                                required property string icon
                                required property string path
                                required property bool directory
                                required property string sizeText
                                required property string modifiedText

                                readonly property bool selected: browser.currentIndex === index

                                width: browser.cellWidth
                                height: browser.cellHeight

                                Accessible.role: Accessible.ListItem
                                Accessible.name: name + (directory ? "，文件夹" : "，" + sizeText)
                                Accessible.selected: selected
                                Accessible.onPressAction: root.selectItem(entry)

                                Rectangle {
                                    anchors.fill: parent
                                    anchors.margins: root.listMode ? 2 : 4
                                    radius: root.listMode ? 10 : 14
                                    color: entry.selected ? "#b8d9f0ff"
                                           : entryTap.pressed ? "#88dceeff"
                                           : entryHover.hovered ? "#72ffffff" : "transparent"
                                    border.width: entry.selected ? 1.5 : (entryHover.hovered ? 1 : 0)
                                    border.color: entry.selected ? "#802b7ff7" : "#99ffffff"
                                    scale: entryTap.pressed ? 0.97 : 1.0
                                    Behavior on color { ColorAnimation { duration: 100 } }
                                    Behavior on scale { NumberAnimation { duration: 90 } }
                                }

                                AppIcon {
                                    x: root.listMode ? 12 : (parent.width - width) / 2
                                    y: root.listMode ? Math.round((parent.height - height) / 2) : 14
                                    width: root.listMode ? root.listIconSize : root.iconSize
                                    height: width
                                    iconName: entry.icon
                                    itemName: entry.name
                                    isDirectory: entry.directory
                                }

                                CopyText {
                                    x: root.listMode ? (root.listIconSize + 22) : 8
                                    y: root.listMode ? 0 : (root.iconSize + 18)
                                    width: root.listMode ? (parent.width * 0.56 - root.listIconSize - 30) : (parent.width - 16)
                                    height: root.listMode ? parent.height : 34
                                    text: entry.name
                                    font.pixelSize: 12
                                    font.weight: entry.selected ? Font.DemiBold : Font.Normal
                                    horizontalAlignment: root.listMode ? Text.AlignLeft : Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    wrapMode: root.listMode ? Text.NoWrap : Text.WrapAnywhere
                                    maximumLineCount: root.listMode ? 1 : 2
                                    elide: Text.ElideRight
                                }

                                CopyText {
                                    x: root.listMode ? parent.width * 0.56 : 8
                                    y: root.listMode ? 0 : (root.iconSize + 52)
                                    width: root.listMode ? parent.width * 0.17 : (parent.width - 16)
                                    height: root.listMode ? parent.height : 16
                                    text: entry.sizeText
                                    color: root.theme.muted
                                    font.pixelSize: 11
                                    elide: Text.ElideRight
                                    horizontalAlignment: root.listMode ? Text.AlignLeft : Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }

                                CopyText {
                                    visible: root.listMode
                                    x: parent.width * 0.74
                                    width: parent.width * 0.26 - 12
                                    height: parent.height
                                    text: entry.modifiedText
                                    font.pixelSize: 11
                                    color: root.theme.muted
                                    elide: Text.ElideRight
                                    verticalAlignment: Text.AlignVCenter
                                }

                                HoverHandler { id: entryHover }

                                // Primary touch & left-click handler:
                                // DragThreshold guarantees 1-finger vertical flick scrolls GridView freely;
                                // longPressHandled guarantees 0.45s long-press opens menu without accidental open
                                TapHandler {
                                    id: entryTap
                                    acceptedButtons: Qt.LeftButton
                                    gesturePolicy: TapHandler.DragThreshold
                                    longPressThreshold: 0.45
                                    property bool longPressHandled: false

                                    onPressedChanged: if (pressed) longPressHandled = false
                                    onLongPressed: {
                                        longPressHandled = true
                                        root.showContext(entry)
                                    }
                                    onTapped: {
                                        if (!longPressHandled) root.selectItem(entry)
                                    }
                                    onDoubleTapped: {
                                        if (!longPressHandled && !contextMenu.opened) files.open(entry.path)
                                    }
                                }

                                // Mouse & touchpad ONLY right-click (never captures touchscreen events)
                                TapHandler {
                                    acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                                    acceptedButtons: Qt.RightButton
                                    gesturePolicy: TapHandler.DragThreshold
                                    onTapped: root.showContext(entry)
                                }
                            }

                            Column {
                                anchors.centerIn: parent
                                width: Math.max(0, parent.width - 36)
                                visible: files.count === 0
                                spacing: 10
                                AppIcon {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    width: 54; height: 54
                                    iconName: "folder-blue"
                                    opacity: 0.65
                                }
                                CopyText {
                                    width: parent.width
                                    text: files.error ? "无法显示此位置"
                                          : searchField.text ? "没有匹配的项目"
                                          : "此文件夹为空\n点击上方“新建文件夹”或切换到其他位置"
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.WordWrap
                                    color: root.theme.muted
                                    font.pixelSize: 13
                                    lineHeight: 1.5
                                }
                            }
                        }
                    }

                    // Transient zoom indicator HUD during pinch or Ctrl+Wheel
                    Timer {
                        id: zoomHudTimer
                        interval: 1050
                    }
                    Rectangle {
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.margins: 12
                        width: zoomHudTxt.implicitWidth + 18
                        height: 26
                        radius: 9
                        color: root.theme.tooltipBg
                        border.color: "#44ffffff"
                        border.width: 1
                        opacity: zoomHudTimer.running ? 1.0 : 0.0
                        visible: opacity > 0.02
                        Behavior on opacity { NumberAnimation { duration: 150 } }

                        CopyText {
                            id: zoomHudTxt
                            anchors.centerIn: parent
                            text: "图标 " + Math.round(root.iconSize) + "dp"
                            color: "#f6faff"
                            font.pixelSize: 11
                        }
                    }
                }

                // Bottom Status & Selection Action Bar
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 16
                    Layout.rightMargin: 24
                    Layout.topMargin: 4
                    Layout.bottomMargin: 6
                    spacing: 6

                    CopyText {
                        Layout.fillWidth: true
                        text: files.count + " 个项目" + (root.selectedName ? (" · 已选 “" + root.selectedName + "”") : "")
                        color: root.theme.muted
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }

                    GlassButton {
                        text: "打开"
                        accent: !!root.selectedPath
                        enabled: !!root.selectedPath
                        onClicked: files.open(root.selectedPath)
                    }

                    GlassButton {
                        visible: root.width >= 820
                        text: "重命名"
                        enabled: !!root.selectedPath
                        onClicked: root.editName(true)
                    }

                    GlassButton {
                        visible: root.width >= 820
                        text: "复制"
                        enabled: !!root.selectedPath && !root.selectedIsDir
                        onClicked: files.copy(root.selectedPath)
                    }

                    GlassButton {
                        visible: root.width >= 820
                        glyph: "trash"
                        danger: true
                        tipText: "移到废纸篓"
                        tipAbove: true
                        enabled: !!root.selectedPath
                        onClicked: root.confirmTrash()
                    }

                    GlassButton {
                        id: actionMenuBtn
                        glyph: "more"
                        text: "操作"
                        enabled: !!root.selectedPath
                        onClicked: root.showActionMenu(actionMenuBtn)
                    }
                }
            }
        }

            // Bottom-right system resize grip (inside maskedBody so corner stays rounded)
            Item {
                visible: root.windowRadius > 0
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                width: 28
                height: 28
                z: 6

                Canvas {
                    anchors.fill: parent
                    renderStrategy: Canvas.Cooperative
                    onPaint: {
                        const c = getContext("2d")
                        c.reset()
                        c.strokeStyle = "#775c738f"
                        c.lineWidth = 1.6
                        c.lineCap = "round"
                        c.beginPath(); c.moveTo(14, 22); c.lineTo(22, 14); c.stroke()
                        c.beginPath(); c.moveTo(18, 22); c.lineTo(22, 18); c.stroke()
                    }
                }

                HoverHandler { cursorShape: Qt.SizeFDiagCursor }
                DragHandler {
                    target: null
                    acceptedButtons: Qt.LeftButton
                    onActiveChanged: if (active) root.startSystemResize(Qt.RightEdge | Qt.BottomEdge)
                }
            }
        }

        // Crisp outer rounded border & top specular highlight drawn ABOVE maskedBody so mask never clips the border
        Rectangle {
            visible: root.windowRadius > 0
            anchors.fill: parent
            radius: root.windowRadius
            color: "transparent"
            border.color: root.theme.edgeBright
            border.width: 1
            antialiasing: true
            z: 10
        }

        Rectangle {
            visible: root.windowRadius > 0
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.leftMargin: 18
            anchors.rightMargin: 18
            anchors.topMargin: 1
            height: 1
            color: "#d8ffffff"
            z: 11
        }
    }

    // -------------------------------------------------------------------------
    // UNIFIED FROSTED CONTEXT MENU
    // -------------------------------------------------------------------------
    Menu {
        id: contextMenu
        parent: card
        width: 204
        padding: 6

        background: Rectangle {
            radius: 14
            color: "#f2f7fcff"
            border.color: root.theme.edgeBright
            border.width: 1
        }

        MenuChoice { text: "打开"; glyph: "chevron-right"; enabled: !!root.selectedPath; onTriggered: files.open(root.selectedPath) }
        MenuChoice { text: "重命名…"; glyph: "info"; enabled: !!root.selectedPath; onTriggered: root.editName(true) }
        MenuChoice { text: "复制文件"; glyph: "paste"; enabled: !!root.selectedPath && !root.selectedIsDir; onTriggered: files.copy(root.selectedPath) }
        MenuChoice { text: "粘贴"; glyph: "paste"; enabled: files.canPaste; onTriggered: files.paste() }
        MenuChoice { text: "新建文件夹…"; glyph: "folder-plus"; onTriggered: root.editName(false) }
        MenuChoice { text: "移到废纸篓…"; glyph: "trash"; danger: true; enabled: !!root.selectedPath; onTriggered: root.confirmTrash() }
    }

    // -------------------------------------------------------------------------
    // KEYBOARD-SAFE RENAME / NEW FOLDER DIALOG (upper quarter so Squeekboard never hides buttons)
    // -------------------------------------------------------------------------
    Dialog {
        id: nameDialog
        parent: card
        property bool renaming: false
        property string targetPath: ""

        x: (card.width - width) / 2
        y: Math.max(20, Math.min(80, (card.height - height) * 0.22))
        width: Math.min(430, card.width - 32)
        modal: true
        focus: true
        padding: 22
        closePolicy: Popup.CloseOnEscape

        background: Rectangle {
            radius: 18
            color: "#f2f8fcff"
            border.color: root.theme.edgeBright
            border.width: 1
        }
        Overlay.modal: Rectangle { radius: root.windowRadius; color: "#3616263b" }

        onOpened: {
            nameField.forceActiveFocus()
            nameField.selectAll()
        }

        function submit() {
            const ok = renaming ? files.rename(targetPath, nameField.text) : files.makeFolder(nameField.text)
            if (ok) {
                close()
                browser.forceActiveFocus()
            }
        }

        contentItem: ColumnLayout {
            spacing: 14

            CopyText {
                text: nameDialog.renaming ? "重命名项目" : "新建文件夹"
                font.pixelSize: 18
                font.weight: Font.DemiBold
            }

            GlassField {
                id: nameField
                Layout.fillWidth: true
                placeholderText: nameDialog.renaming ? "输入新名称" : "输入文件夹名称"
                Accessible.name: "新名称"
                onAccepted: nameDialog.submit()
            }

            Rectangle {
                visible: files.error.length > 0
                Layout.fillWidth: true
                implicitHeight: dlgErr.implicitHeight + 12
                radius: 10
                color: root.theme.warningBg
                CopyText {
                    id: dlgErr
                    anchors.fill: parent
                    anchors.margins: 6
                    text: files.error
                    color: root.theme.warningInk
                    font.pixelSize: 12
                    wrapMode: Text.WrapAnywhere
                    maximumLineCount: 3
                    elide: Text.ElideRight
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                GlassButton { text: "取消"; onClicked: nameDialog.close() }
                GlassButton {
                    text: nameDialog.renaming ? "保存名称" : "创建"
                    accent: true
                    enabled: nameField.text.trim().length > 0
                    onClicked: nameDialog.submit()
                }
            }
        }
    }

    // -------------------------------------------------------------------------
    // KEYBOARD-SAFE CONFIRM TRASH DIALOG
    // -------------------------------------------------------------------------
    Dialog {
        id: trashDialog
        parent: card
        property string targetPath: ""
        property string targetName: ""

        x: (card.width - width) / 2
        y: Math.max(20, Math.min(96, (card.height - height) * 0.28))
        width: Math.min(430, card.width - 32)
        modal: true
        focus: true
        padding: 22
        closePolicy: Popup.CloseOnEscape

        background: Rectangle {
            radius: 18
            color: "#f2f8fcff"
            border.color: root.theme.edgeBright
            border.width: 1
        }
        Overlay.modal: Rectangle { radius: root.windowRadius; color: "#3616263b" }

        contentItem: ColumnLayout {
            spacing: 14

            RowLayout {
                spacing: 10
                Rectangle {
                    width: 34; height: 34; radius: 17
                    color: root.theme.dangerSoft
                    Glyph { anchors.centerIn: parent; name: "trash"; width: 17; height: 17; color: root.theme.danger }
                }
                CopyText {
                    text: "移到废纸篓？"
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                }
            }

            CopyText {
                Layout.fillWidth: true
                text: "“" + trashDialog.targetName + "”将被移到废纸篓，不会永久删除。"
                wrapMode: Text.WrapAnywhere
                maximumLineCount: 3
                elide: Text.ElideRight
                color: root.theme.inkSecondary
                font.pixelSize: 13
                lineHeight: 1.4
            }

            Rectangle {
                visible: files.error.length > 0
                Layout.fillWidth: true
                implicitHeight: trashErr.implicitHeight + 12
                radius: 10
                color: root.theme.warningBg
                CopyText {
                    id: trashErr
                    anchors.fill: parent
                    anchors.margins: 6
                    text: files.error
                    color: root.theme.warningInk
                    font.pixelSize: 12
                    wrapMode: Text.WrapAnywhere
                    maximumLineCount: 3
                    elide: Text.ElideRight
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                GlassButton { text: "取消"; onClicked: trashDialog.close() }
                GlassButton {
                    text: "移到废纸篓"
                    danger: true
                    onClicked: {
                        if (files.trash(trashDialog.targetPath)) {
                            trashDialog.close()
                            browser.forceActiveFocus()
                        }
                    }
                }
            }
        }
    }
}
