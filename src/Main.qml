import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1180
    height: 740
    minimumWidth: 760
    minimumHeight: 520
    visible: true
    title: backend.currentRepoName.length > 0 ? ("Spool — " + backend.currentRepoName) : "Spool"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft

    // Harmonized surfaces that adapt cleanly to both light and dark Omarchy themes.
    readonly property color surfaceColor: theme.colors.dark_background
                                          || (theme.light ? Qt.darker(theme.background, 1.04) : Qt.lighter(theme.background, 1.15))
    readonly property color surfaceRaised: theme.colors.lighter_background
                                           || (theme.light ? Qt.darker(theme.background, 1.08) : Qt.lighter(theme.background, 1.25))
    readonly property color borderColor: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b,
                                                 theme.light ? 0.14 : 0.12)
    readonly property color mutedColor: theme.colors.muted
                                        || Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.58)
    readonly property color greenColor: theme.colors.green || "#9ece6a"
    readonly property color redColor: theme.colors.red || "#f7768e"
    readonly property color yellowColor: theme.colors.yellow || "#e0af68"
    readonly property color cyanColor: theme.colors.cyan || "#7dcfff"

    property bool sidebarVisible: true
    // Rewind confirmation target: "file" or "hunk"
    property string pendingRewindKind: "file"

    readonly property bool modalOpen: help.opened || rewindDialog.opened

    // Keyboard-first navigation (window-scoped Shortcuts).
    Shortcut { sequence: "H"; enabled: !win.modalOpen; onActivated: backend.stepFrame(-1) }
    Shortcut { sequence: "L"; enabled: !win.modalOpen; onActivated: backend.stepFrame(1) }
    Shortcut { sequence: "Left"; enabled: !win.modalOpen; onActivated: backend.stepFrame(-1) }
    Shortcut { sequence: "Right"; enabled: !win.modalOpen; onActivated: backend.stepFrame(1) }
    Shortcut { sequence: "Shift+H"; enabled: !win.modalOpen; onActivated: backend.jumpFirstFrame() }
    Shortcut { sequence: "Shift+L"; enabled: !win.modalOpen; onActivated: backend.jumpLatestFrame() }
    Shortcut { sequence: "Home"; enabled: !win.modalOpen; onActivated: backend.jumpFirstFrame() }
    Shortcut { sequence: "End"; enabled: !win.modalOpen; onActivated: backend.jumpLatestFrame() }

    Shortcut { sequence: "J"; enabled: !win.modalOpen; onActivated: backend.stepFile(1) }
    Shortcut { sequence: "K"; enabled: !win.modalOpen; onActivated: backend.stepFile(-1) }
    Shortcut { sequence: "Down"; enabled: !win.modalOpen; onActivated: backend.stepFile(1) }
    Shortcut { sequence: "Up"; enabled: !win.modalOpen; onActivated: backend.stepFile(-1) }

    Shortcut { sequence: "N"; enabled: !win.modalOpen; onActivated: backend.stepHunk(1) }
    Shortcut { sequence: "P"; enabled: !win.modalOpen; onActivated: backend.stepHunk(-1) }
    Shortcut { sequence: "M"; enabled: !win.modalOpen; onActivated: backend.toggleMark() }
    Shortcut { sequence: "F"; enabled: !win.modalOpen; onActivated: backend.toggleFollow() }
    Shortcut { sequence: "Space"; enabled: !win.modalOpen; onActivated: backend.togglePause() }
    Shortcut { sequence: "U"; enabled: !win.modalOpen; onActivated: backend.toggleFullContext() }
    Shortcut { sequence: "G"; enabled: !win.modalOpen; onActivated: backend.jumpToHyprlandWindow() }
    Shortcut { sequence: "S"; enabled: !win.modalOpen; onActivated: backend.requestSummary() }
    Shortcut { sequence: "C"; enabled: !win.modalOpen; onActivated: backend.captureNow() }
    Shortcut { sequence: "B"; enabled: !win.modalOpen; onActivated: win.sidebarVisible = !win.sidebarVisible }
    Shortcut { sequence: "O"; enabled: !win.modalOpen; onActivated: backend.pickRepoFolder() }
    Shortcut { sequence: "Tab"; enabled: !win.modalOpen; onActivated: backend.nextRepo() }

    Shortcut {
        sequence: "R"
        enabled: !win.modalOpen && backend.currentFilePath.length > 0
        onActivated: {
            win.pendingRewindKind = "file"
            rewindDialog.open()
        }
    }
    Shortcut {
        sequence: "X"
        enabled: !win.modalOpen && backend.hunkCount > 0
        onActivated: {
            win.pendingRewindKind = "hunk"
            rewindDialog.open()
        }
    }
    Shortcut {
        sequences: [StandardKey.Undo]
        enabled: !win.modalOpen && backend.canUndoRewind
        onActivated: backend.undoLastRewind()
    }
    Shortcut {
        sequence: "Escape"
        enabled: !win.modalOpen
        onActivated: {
            if (backend.comparingRange || backend.markFrameIndex >= 0)
                backend.clearMark()
            else if (backend.summaryText.length > 0)
                backend.clearSummary()
            else if (backend.statusNotice.length > 0)
                backend.clearNotice()
        }
    }
    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; enabled: !win.modalOpen; onActivated: Qt.quit() }

    // Scroll the diff list to the focused hunk when stepping with N / P.
    Connections {
        target: backend
        function onHunkChanged() {
            if (backend.hunkCount > 0 && backend.currentHunkRow >= 0)
                diffList.positionViewAtIndex(backend.currentHunkRow, ListView.Beginning)
        }
    }

    function statusColor(status) {
        if (status === "created")
            return win.greenColor
        if (status === "deleted")
            return win.redColor
        return win.yellowColor
    }

    function statusGlyph(status) {
        if (status === "created")
            return "A"
        if (status === "deleted")
            return "D"
        return "M"
    }

    // Right-to-left languages mirror the window; Translator sets Qt's layoutDirection.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Top bar: live status, active workspace/repo, Hyprland jump, mode toggles.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 46
                color: win.surfaceColor

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 14
                    spacing: 10

                    // Live capture status indicator
                    Rectangle {
                        Layout.preferredWidth: 9
                        Layout.preferredHeight: 9
                        radius: 5
                        color: backend.paused ? win.yellowColor : theme.accent
                    }

                    Label {
                        text: "Spool"
                        font.pixelSize: 15
                        font.bold: true
                        color: theme.foreground
                    }

                    // Active repo + git branch pill
                    Label {
                        visible: backend.currentRepoName.length > 0
                        text: "/"
                        color: win.mutedColor
                        font.pixelSize: 14
                    }

                    Label {
                        objectName: "repoTitle"
                        visible: backend.currentRepoName.length > 0
                        text: backend.currentRepoName
                        font.pixelSize: 14
                        font.bold: true
                        color: theme.foreground
                        elide: Text.ElideRight
                    }

                    Rectangle {
                        visible: backend.currentRepoBranch.length > 0
                        implicitWidth: branchLabel.implicitWidth + 12
                        implicitHeight: 22
                        radius: Math.min(4, theme.radius)
                        color: theme.colors.selection

                        Label {
                            id: branchLabel
                            anchors.centerIn: parent
                            text: backend.currentRepoBranch
                            font.family: backend.monoFontFamily
                            font.pixelSize: 11
                            color: theme.foreground
                        }
                    }

                    // Hyprland workspace + active agent badge (click or press G to focus window)
                    Rectangle {
                        visible: backend.currentRepoWorkspace.length > 0
                        implicitWidth: wsJumpRow.implicitWidth + 14
                        implicitHeight: 24
                        radius: Math.min(4, theme.radius)
                        color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, theme.light ? 0.14 : 0.18)
                        border.width: 1
                        border.color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.45)

                        RowLayout {
                            id: wsJumpRow
                            anchors.centerIn: parent
                            spacing: 6

                            Label {
                                text: qsTr("WS %1").arg(backend.currentRepoWorkspace)
                                font.family: backend.monoFontFamily
                                font.pixelSize: 11
                                font.bold: true
                                color: theme.accent
                            }
                            Label {
                                visible: backend.currentRepoActor.length > 0
                                text: "·  " + backend.currentRepoActor
                                font.family: backend.monoFontFamily
                                font.pixelSize: 11
                                color: theme.foreground
                            }
                        }

                        MouseArea {
                            anchors.fill: parent
                            cursorShape: Qt.PointingHandCursor
                            onClicked: backend.jumpToHyprlandWindow()
                        }
                    }

                    Item { Layout.fillWidth: true }

                    // Compact mode toggles on the right
                    Button {
                        id: followBtn
                        visible: backend.repos.length > 0
                        text: backend.followLive ? qsTr("Live") : qsTr("Scrubbing")
                        flat: !backend.followLive
                        highlighted: backend.followLive
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        implicitHeight: 30
                        topPadding: 0
                        bottomPadding: 0
                        leftPadding: 10
                        rightPadding: 10
                        onClicked: backend.toggleFollow()
                        contentItem: Label {
                            text: followBtn.text
                            font.pixelSize: 12
                            font.bold: backend.followLive
                            color: backend.followLive ? theme.accentForeground : theme.foreground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Button {
                        id: pauseBtn
                        visible: backend.repos.length > 0
                        text: backend.paused ? qsTr("Paused") : qsTr("Pause")
                        flat: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        implicitHeight: 30
                        topPadding: 0
                        bottomPadding: 0
                        leftPadding: 10
                        rightPadding: 10
                        onClicked: backend.togglePause()
                        contentItem: Label {
                            text: pauseBtn.text
                            font.pixelSize: 12
                            color: backend.paused ? win.yellowColor : theme.foreground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Button {
                        id: markBtn
                        visible: backend.frameCount > 1
                        text: backend.markFrameIndex >= 0 ? qsTr("Clear A") : qsTr("Mark A")
                        flat: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        implicitHeight: 30
                        topPadding: 0
                        bottomPadding: 0
                        leftPadding: 10
                        rightPadding: 10
                        onClicked: backend.toggleMark()
                        contentItem: Label {
                            text: markBtn.text
                            font.pixelSize: 12
                            color: backend.markFrameIndex >= 0 ? theme.accent : theme.foreground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Button {
                        id: summaryBtn
                        visible: backend.frameCount > 0
                        text: backend.summaryBusy ? qsTr("Analyzing…") : qsTr("Summarize")
                        flat: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        implicitHeight: 30
                        topPadding: 0
                        bottomPadding: 0
                        leftPadding: 10
                        rightPadding: 10
                        onClicked: backend.requestSummary()
                        contentItem: Label {
                            text: summaryBtn.text
                            font.pixelSize: 12
                            color: theme.foreground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }

                    Button {
                        id: helpBtn
                        text: "?"
                        flat: true
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        implicitWidth: 30
                        implicitHeight: 30
                        topPadding: 0
                        bottomPadding: 0
                        leftPadding: 0
                        rightPadding: 0
                        onClicked: help.opened ? help.close() : help.open()
                        contentItem: Label {
                            text: helpBtn.text
                            font.family: backend.monoFontFamily
                            font.pixelSize: 13
                            font.bold: true
                            color: win.mutedColor
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: win.borderColor
                }
            }

            // Signature magnetic-tape timeline strip
            TapeStrip {
                visible: backend.repos.length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: 94
                frames: backend.frames
                currentIndex: backend.currentFrameIndex
                markIndex: backend.markFrameIndex
                comparing: backend.comparingRange
                followLive: backend.followLive
                paused: backend.paused
                currentActor: backend.currentFrameActor
                currentActorKind: backend.currentFrameActorKind
                currentLabel: backend.currentFrameLabel
                currentFrameId: backend.currentFrameId
                markFrameId: backend.markFrameId
                totalAdded: backend.currentFrameAdded
                totalDeleted: backend.currentFrameDeleted
                currentTimestamp: backend.currentFrameTimestamp
                monoFont: backend.monoFontFamily
                surfaceColor: win.surfaceColor
                borderColor: win.borderColor
                mutedColor: win.mutedColor
                greenColor: win.greenColor
                redColor: win.redColor
                cyanColor: win.cyanColor
                yellowColor: win.yellowColor
                onFrameSelected: function(idx) { backend.selectFrame(idx) }
            }

            // Main content: either empty state or two-pane sidebar + diff stage
            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: backend.repos.length > 0 ? 1 : 0

                // Page 0: Empty state when no repo is active yet
                Item {
                    ColumnLayout {
                        anchors.centerIn: parent
                        width: Math.min(parent.width - 64, 520)
                        spacing: 14

                        Label {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            text: qsTr("No repositories being spooled yet")
                            font.pixelSize: 22
                            font.bold: true
                        }
                        Label {
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            color: win.mutedColor
                            font.pixelSize: 13
                            text: qsTr("Spool automatically discovers git repositories open in your Hyprland terminals and coding agents, or you can watch any folder directly.")
                        }
                        Button {
                            id: watchFolderBtn
                            objectName: "watchFolderBtn"
                            Layout.alignment: Qt.AlignHCenter
                            Layout.topMargin: 6
                            text: qsTr("Watch Folder (O)")
                            highlighted: true
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: backend.pickRepoFolder()
                            contentItem: Label {
                                text: watchFolderBtn.text
                                font: watchFolderBtn.font
                                color: theme.accentForeground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }
                }

                // Page 1: Active workspace rail + live diff stage
                Item {
                    RowLayout {
                        anchors.fill: parent
                        spacing: 0

                        // Left rail: discovered Hyprland workspaces + changed files
                        Rectangle {
                            visible: win.sidebarVisible
                            Layout.preferredWidth: 264
                            Layout.fillHeight: true
                            color: win.surfaceColor

                            ColumnLayout {
                                anchors.fill: parent
                                anchors.margins: 10
                                spacing: 10

                                // Workspaces header
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6

                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("WORKSPACES")
                                        font.pixelSize: 10
                                        font.bold: true
                                        font.letterSpacing: 0.8
                                        color: win.mutedColor
                                    }

                                    Button {
                                        id: addRepoBtn
                                        text: "+"
                                        flat: true
                                        Material.roundedScale: Math.min(4, theme.radius)
                                        focusPolicy: Qt.NoFocus
                                        implicitWidth: 24
                                        implicitHeight: 22
                                        topPadding: 0
                                        bottomPadding: 0
                                        leftPadding: 0
                                        rightPadding: 0
                                        onClicked: backend.pickRepoFolder()
                                        contentItem: Label {
                                            text: addRepoBtn.text
                                            font.pixelSize: 14
                                            font.bold: true
                                            color: win.mutedColor
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }
                                }

                                // Watched repos list
                                ListView {
                                    id: repoList
                                    objectName: "repoList"
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Math.min(contentHeight, 180)
                                    clip: true
                                    spacing: 3
                                    model: backend.repos

                                    delegate: Rectangle {
                                        required property var modelData
                                        readonly property bool selected: modelData.index === backend.currentRepoIndex
                                        width: ListView.view.width
                                        height: 44
                                        radius: Math.min(4, theme.radius)
                                        color: selected ? theme.colors.selection : "transparent"

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 8
                                            anchors.rightMargin: 8
                                            spacing: 8

                                            Rectangle {
                                                Layout.preferredWidth: 7
                                                Layout.preferredHeight: 7
                                                radius: 4
                                                color: modelData.actorKind === "agent"
                                                       ? theme.accent
                                                       : (modelData.recentPulse ? win.greenColor : win.mutedColor)
                                            }

                                            ColumnLayout {
                                                Layout.fillWidth: true
                                                spacing: 1

                                                Label {
                                                    Layout.fillWidth: true
                                                    text: modelData.name
                                                    font.pixelSize: 12
                                                    font.bold: selected
                                                    elide: Text.ElideRight
                                                    color: theme.foreground
                                                }
                                                Label {
                                                    Layout.fillWidth: true
                                                    text: {
                                                        const parts = []
                                                        if (modelData.workspace.length > 0)
                                                            parts.push(qsTr("WS %1").arg(modelData.workspace))
                                                        if (modelData.actor.length > 0)
                                                            parts.push(modelData.actor)
                                                        if (modelData.branch.length > 0)
                                                            parts.push(modelData.branch)
                                                        return parts.join(" · ")
                                                    }
                                                    font.family: backend.monoFontFamily
                                                    font.pixelSize: 10
                                                    elide: Text.ElideRight
                                                    color: win.mutedColor
                                                }
                                            }

                                            Label {
                                                text: String(modelData.frameCount)
                                                font.family: backend.monoFontFamily
                                                font.pixelSize: 10
                                                color: win.mutedColor
                                            }
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: backend.selectRepo(modelData.index)
                                        }
                                    }
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 1
                                    color: win.borderColor
                                }

                                // Changed files section header
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6

                                    Label {
                                        Layout.fillWidth: true
                                        text: backend.comparingRange ? qsTr("FILES IN RANGE") : qsTr("FILES IN FRAME")
                                        font.pixelSize: 10
                                        font.bold: true
                                        font.letterSpacing: 0.8
                                        color: win.mutedColor
                                    }

                                    Label {
                                        text: qsTr("%Ln files", "", backend.changedFiles.length)
                                        font.pixelSize: 10
                                        color: win.mutedColor
                                    }
                                }

                                // Changed files list
                                Item {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true

                                    ListView {
                                        id: fileList
                                        objectName: "fileList"
                                        anchors.fill: parent
                                        clip: true
                                        spacing: 2
                                        model: backend.changedFiles

                                        delegate: Rectangle {
                                            required property var modelData
                                            readonly property bool selected: modelData.index === backend.currentFileIndex
                                            width: ListView.view.width
                                            height: 44
                                            radius: Math.min(4, theme.radius)
                                            color: selected ? theme.colors.selection : "transparent"

                                            RowLayout {
                                                anchors.fill: parent
                                                anchors.leftMargin: 8
                                                anchors.rightMargin: 8
                                                spacing: 8

                                                Label {
                                                    text: win.statusGlyph(modelData.status)
                                                    font.family: backend.monoFontFamily
                                                    font.pixelSize: 11
                                                    font.bold: true
                                                    color: win.statusColor(modelData.status)
                                                }

                                                ColumnLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 1

                                                    Label {
                                                        Layout.fillWidth: true
                                                        text: modelData.fileName
                                                        font.family: backend.monoFontFamily
                                                        font.pixelSize: 12
                                                        font.bold: selected
                                                        elide: Text.ElideRight
                                                        color: theme.foreground
                                                    }
                                                    Label {
                                                        visible: modelData.dirName !== "." && modelData.dirName.length > 0
                                                        Layout.fillWidth: true
                                                        text: modelData.dirName
                                                        font.family: backend.monoFontFamily
                                                        font.pixelSize: 10
                                                        elide: Text.ElideMiddle
                                                        color: win.mutedColor
                                                    }
                                                }

                                                // Hot-file churn pill when touched 3+ times recently
                                                Rectangle {
                                                    visible: modelData.touches >= 3
                                                    implicitWidth: churnTxt.implicitWidth + 8
                                                    implicitHeight: 16
                                                    radius: Math.min(3, theme.radius)
                                                    color: Qt.rgba(win.yellowColor.r, win.yellowColor.g, win.yellowColor.b, 0.22)

                                                    Label {
                                                        id: churnTxt
                                                        anchors.centerIn: parent
                                                        text: modelData.touches + "×"
                                                        font.family: backend.monoFontFamily
                                                        font.pixelSize: 9
                                                        font.bold: true
                                                        color: win.yellowColor
                                                    }
                                                }

                                                ColumnLayout {
                                                    spacing: 0
                                                    Label {
                                                        visible: modelData.added > 0
                                                        Layout.alignment: Qt.AlignRight
                                                        text: "+" + modelData.added
                                                        font.family: backend.monoFontFamily
                                                        font.pixelSize: 10
                                                        color: win.greenColor
                                                    }
                                                    Label {
                                                        visible: modelData.deleted > 0
                                                        Layout.alignment: Qt.AlignRight
                                                        text: "-" + modelData.deleted
                                                        font.family: backend.monoFontFamily
                                                        font.pixelSize: 10
                                                        color: win.redColor
                                                    }
                                                }
                                            }

                                            MouseArea {
                                                anchors.fill: parent
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: backend.selectFile(modelData.index)
                                            }
                                        }
                                    }

                                    Label {
                                        anchors.centerIn: parent
                                        width: parent.width - 16
                                        horizontalAlignment: Text.AlignHCenter
                                        wrapMode: Text.Wrap
                                        visible: backend.changedFiles.length === 0
                                        text: qsTr("No file changes in this frame")
                                        font.pixelSize: 12
                                        color: win.mutedColor
                                    }
                                }
                            }

                            // Sidebar divider edge
                            Rectangle {
                                anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                anchors.right: parent.right
                                width: 1
                                color: win.borderColor
                            }
                        }

                        // Right stage: file toolbar + summary/notice banners + diff view
                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            spacing: 0

                            // File toolbar
                            Rectangle {
                                visible: backend.currentFilePath.length > 0
                                Layout.fillWidth: true
                                Layout.preferredHeight: 42
                                color: theme.background

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 16
                                    anchors.rightMargin: 14
                                    spacing: 10

                                    Label {
                                        objectName: "currentFileLabel"
                                        Layout.fillWidth: true
                                        text: backend.currentFilePath
                                        font.family: backend.monoFontFamily
                                        font.pixelSize: 12
                                        font.bold: true
                                        elide: Text.ElideMiddle
                                        color: theme.foreground
                                    }

                                    Label {
                                        visible: backend.hunkCount > 0
                                        text: qsTr("Hunk %1 / %2").arg(backend.currentHunkIndex + 1).arg(backend.hunkCount)
                                        font.family: backend.monoFontFamily
                                        font.pixelSize: 11
                                        color: win.mutedColor
                                    }

                                    Button {
                                        id: contextBtn
                                        text: backend.fullContext ? qsTr("Context") : qsTr("Full File")
                                        flat: true
                                        Material.roundedScale: theme.radius
                                        focusPolicy: Qt.NoFocus
                                        implicitHeight: 28
                                        topPadding: 0
                                        bottomPadding: 0
                                        leftPadding: 10
                                        rightPadding: 10
                                        onClicked: backend.toggleFullContext()
                                        contentItem: Label {
                                            text: contextBtn.text
                                            font.pixelSize: 11
                                            color: theme.foreground
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }

                                    Button {
                                        id: rewindHunkBtn
                                        visible: backend.hunkCount > 0
                                        text: qsTr("Rewind Hunk")
                                        flat: true
                                        Material.roundedScale: theme.radius
                                        focusPolicy: Qt.NoFocus
                                        implicitHeight: 28
                                        topPadding: 0
                                        bottomPadding: 0
                                        leftPadding: 10
                                        rightPadding: 10
                                        onClicked: {
                                            win.pendingRewindKind = "hunk"
                                            rewindDialog.open()
                                        }
                                        contentItem: Label {
                                            text: rewindHunkBtn.text
                                            font.pixelSize: 11
                                            color: theme.foreground
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }

                                    Button {
                                        id: rewindFileBtn
                                        objectName: "rewindFileBtn"
                                        text: qsTr("Rewind File")
                                        highlighted: true
                                        Material.roundedScale: theme.radius
                                        focusPolicy: Qt.NoFocus
                                        implicitHeight: 28
                                        topPadding: 0
                                        bottomPadding: 0
                                        leftPadding: 12
                                        rightPadding: 12
                                        onClicked: {
                                            win.pendingRewindKind = "file"
                                            rewindDialog.open()
                                        }
                                        contentItem: Label {
                                            text: rewindFileBtn.text
                                            font.pixelSize: 11
                                            font.bold: true
                                            color: theme.accentForeground
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 1
                                    color: win.borderColor
                                }
                            }

                            // Optional local-AI / structural summary bar
                            Rectangle {
                                objectName: "summaryBanner"
                                visible: backend.summaryText.length > 0 || backend.summaryBusy
                                Layout.fillWidth: true
                                Layout.preferredHeight: summaryRow.implicitHeight + 14
                                color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, theme.light ? 0.10 : 0.12)

                                RowLayout {
                                    id: summaryRow
                                    anchors.fill: parent
                                    anchors.leftMargin: 16
                                    anchors.rightMargin: 14
                                    spacing: 10

                                    Rectangle {
                                        implicitWidth: summaryTag.implicitWidth + 10
                                        implicitHeight: 20
                                        radius: Math.min(4, theme.radius)
                                        color: theme.accent

                                        Label {
                                            id: summaryTag
                                            anchors.centerIn: parent
                                            text: backend.summaryUsedAi
                                                  ? (backend.summaryModel.length > 0 ? backend.summaryModel : qsTr("Local AI"))
                                                  : qsTr("Summary")
                                            font.family: backend.monoFontFamily
                                            font.pixelSize: 10
                                            font.bold: true
                                            color: theme.accentForeground
                                        }
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        wrapMode: Text.Wrap
                                        font.pixelSize: 12
                                        text: backend.summaryBusy ? qsTr("Summarizing changes with local Ollama…") : backend.summaryText
                                        color: theme.foreground
                                    }
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 1
                                    color: win.borderColor
                                }
                            }

                            // Status / undo / error banner
                            Rectangle {
                                objectName: "noticeBanner"
                                visible: backend.statusNotice.length > 0
                                Layout.fillWidth: true
                                Layout.preferredHeight: 32
                                color: backend.statusIsError
                                       ? Qt.rgba(win.redColor.r, win.redColor.g, win.redColor.b, 0.18)
                                       : win.surfaceColor

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 16
                                    anchors.rightMargin: 14
                                    spacing: 10

                                    Label {
                                        Layout.fillWidth: true
                                        text: backend.statusNotice
                                        font.pixelSize: 12
                                        color: backend.statusIsError ? win.redColor : theme.foreground
                                        elide: Text.ElideRight
                                    }

                                    Button {
                                        id: undoBtn
                                        visible: backend.canUndoRewind && !backend.statusIsError
                                        text: qsTr("Undo")
                                        flat: true
                                        Material.roundedScale: Math.min(4, theme.radius)
                                        focusPolicy: Qt.NoFocus
                                        implicitHeight: 24
                                        topPadding: 0
                                        bottomPadding: 0
                                        leftPadding: 8
                                        rightPadding: 8
                                        onClicked: backend.undoLastRewind()
                                        contentItem: Label {
                                            text: undoBtn.text
                                            font.pixelSize: 11
                                            font.bold: true
                                            color: theme.accent
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }
                                }

                                Rectangle {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.bottom: parent.bottom
                                    height: 1
                                    color: win.borderColor
                                }
                            }

                            // Diff content area
                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true

                                ListView {
                                    id: diffList
                                    objectName: "diffList"
                                    anchors.fill: parent
                                    anchors.topMargin: 4
                                    anchors.bottomMargin: 4
                                    clip: true
                                    model: backend.diffLines

                                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                                    delegate: DiffRow {
                                        required property var modelData
                                        width: ListView.view.width
                                        kind: modelData.kind
                                        oldLine: modelData.oldLine
                                        newLine: modelData.newLine
                                        hunkIndex: modelData.hunkIndex
                                        text: modelData.text
                                        hlStart: modelData.hlStart
                                        hlLen: modelData.hlLen
                                        activeHunkIndex: backend.currentHunkIndex
                                        monoFont: backend.monoFontFamily
                                        mutedColor: win.mutedColor
                                        greenColor: win.greenColor
                                        redColor: win.redColor
                                        hunkBgColor: win.surfaceColor
                                        borderColor: win.borderColor
                                    }
                                }

                                // Empty diff placeholder (e.g. clean baseline frame)
                                ColumnLayout {
                                    anchors.centerIn: parent
                                    width: Math.min(parent.width - 64, 460)
                                    spacing: 8
                                    visible: backend.diffLines.length === 0

                                    Label {
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignHCenter
                                        text: backend.paused ? qsTr("Recording is paused") : qsTr("Listening for file saves")
                                        font.pixelSize: 16
                                        font.bold: true
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        horizontalAlignment: Text.AlignHCenter
                                        wrapMode: Text.Wrap
                                        color: win.mutedColor
                                        font.pixelSize: 12
                                        text: qsTr("Every save from your editor or coding agent appears here live on the tape. Scrub with H / L or press C to snapshot now.")
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Compact footer hint bar
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 26
                color: win.surfaceColor

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: 1
                    color: win.borderColor
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    spacing: 16

                    Label {
                        text: qsTr("H/L Scrub   J/K Files   M Compare A↔B   R Rewind   G Jump to Window   ? Shortcuts")
                        font.family: backend.monoFontFamily
                        font.pixelSize: 10
                        color: win.mutedColor
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                    }

                    Label {
                        visible: backend.repos.length > 0
                        text: backend.paused ? qsTr("PAUSED") : qsTr("INOTIFY LIVE")
                        font.family: backend.monoFontFamily
                        font.pixelSize: 10
                        font.bold: true
                        color: backend.paused ? win.yellowColor : theme.accent
                    }
                }
            }
        }
    }

    // Rewind confirmation dialog: asks before overwriting the file on disk,
    // defaults to safe cancel on Escape, and reminds that Ctrl+Z undoes.
    Dialog {
        id: rewindDialog
        objectName: "rewindDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        title: win.pendingRewindKind === "hunk" ? qsTr("Rewind selected hunk?") : qsTr("Rewind file on disk?")
        Material.roundedScale: theme.radius
        standardButtons: Dialog.Ok | Dialog.Cancel

        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        onAccepted: {
            if (win.pendingRewindKind === "hunk")
                backend.rewindCurrentHunk()
            else
                backend.rewindCurrentFile()
        }

        ColumnLayout {
            implicitWidth: 400
            spacing: 10
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.family: backend.monoFontFamily
                font.pixelSize: 12
                font.bold: true
                text: backend.currentFilePath
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                font.pixelSize: 13
                color: win.mutedColor
                text: win.pendingRewindKind === "hunk"
                      ? qsTr("Revert hunk %1 in this file atomically. A new rewind frame will be recorded so you can undo with Ctrl+Z.")
                            .arg(backend.currentHunkIndex + 1)
                      : qsTr("Write this file atomically to its earlier tape state. Your current bytes stay on the tape so Ctrl+Z restores them.")
            }
        }
    }

    // Keyboard shortcuts overlay (?)
    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 14
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Keyboard Shortcuts")
                font.pixelSize: 16
                font.bold: true
            }

            GridLayout {
                columns: 2
                columnSpacing: 32
                rowSpacing: 8

                Repeater {
                    model: [
                        { keys: "H / L", action: qsTr("Scrub backward / forward") },
                        { keys: "J / K", action: qsTr("Next / previous changed file") },
                        { keys: "Shift+H / L", action: qsTr("Jump to baseline / latest") },
                        { keys: "N / P", action: qsTr("Next / previous diff hunk") },
                        { keys: "M", action: qsTr("Pin Mark A to compare A↔B") },
                        { keys: "R / X", action: qsTr("Rewind file / selected hunk") },
                        { keys: "Ctrl+Z", action: qsTr("Undo last rewind") },
                        { keys: "G", action: qsTr("Jump to Hyprland window") },
                        { keys: "F", action: qsTr("Toggle live follow") },
                        { keys: "Space", action: qsTr("Pause or resume capture") },
                        { keys: "U", action: qsTr("Toggle context / full file") },
                        { keys: "S", action: qsTr("Summarize frame (local AI)") },
                        { keys: "C", action: qsTr("Capture snapshot now") },
                        { keys: "Tab / O", action: qsTr("Switch repo / watch folder") },
                        { keys: "B", action: qsTr("Show or hide sidebar") },
                        { keys: "? / Q", action: qsTr("Shortcuts / Quit") }
                    ]
                    delegate: RowLayout {
                        required property var modelData
                        spacing: 14

                        Label {
                            Layout.preferredWidth: 88
                            text: modelData.keys
                            font.family: backend.monoFontFamily
                            font.pixelSize: 12
                            color: theme.accent
                            font.bold: true
                        }
                        Label {
                            text: modelData.action
                            font.pixelSize: 12
                        }
                    }
                }
            }
        }
    }
}
