import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Scrubbable magnetic-tape timeline showing every captured save frame across
// the active repository, with dual green/red churn bars, actor pips, an A<->B
// compare selection band, and a smooth animated playhead.
Rectangle {
    id: root
    objectName: "tapeStrip"

    required property var frames
    required property int currentIndex
    required property int markIndex
    required property bool comparing
    required property bool followLive
    required property bool paused
    required property string currentActor
    required property string currentActorKind
    required property string currentLabel
    required property int currentFrameId
    required property int markFrameId
    required property int totalAdded
    required property int totalDeleted
    required property double currentTimestamp
    required property string monoFont
    required property color surfaceColor
    required property color borderColor
    required property color mutedColor
    required property color greenColor
    required property color redColor
    required property color cyanColor
    required property color yellowColor

    signal frameSelected(int index)

    implicitHeight: 94
    color: root.surfaceColor

    function formatTime(ms) {
        if (!ms || ms <= 0)
            return ""
        // Read translator.language so Qt re-evaluates on live language switch.
        void translator.language
        const d = new Date(ms)
        return d.toLocaleTimeString(Qt.locale(), Locale.ShortFormat)
    }

    function actorTint(kind) {
        if (kind === "agent")
            return theme.accent
        if (kind === "rewind")
            return root.cyanColor
        if (kind === "git")
            return root.mutedColor
        if (kind === "build")
            return root.yellowColor
        return theme.foreground
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.leftMargin: 16
        anchors.rightMargin: 16
        anchors.topMargin: 8
        anchors.bottomMargin: 8
        spacing: 6

        // Top metadata row for the currently focused frame / A<->B range.
        RowLayout {
            Layout.fillWidth: true
            spacing: 10

            // Frame number / compare badge
            Rectangle {
                implicitWidth: frameBadgeText.implicitWidth + 14
                implicitHeight: 22
                radius: Math.min(4, theme.radius)
                color: root.comparing ? theme.accent : theme.colors.selection

                Label {
                    id: frameBadgeText
                    objectName: "frameBadge"
                    anchors.centerIn: parent
                    text: root.comparing
                          ? qsTr("Compare #%1 ↔ #%2").arg(Math.min(root.markFrameId, root.currentFrameId))
                                .arg(Math.max(root.markFrameId, root.currentFrameId))
                          : (root.currentFrameId >= 0 ? "#" + root.currentFrameId : "—")
                    font.family: root.monoFont
                    font.pixelSize: 11
                    font.bold: true
                    color: root.comparing ? theme.accentForeground : theme.foreground
                }
            }

            // Actor chip (claude / codex / nvim / git / rewind)
            Rectangle {
                visible: root.currentActor.length > 0
                implicitWidth: actorRow.implicitWidth + 12
                implicitHeight: 22
                radius: Math.min(4, theme.radius)
                color: Qt.rgba(root.actorTint(root.currentActorKind).r,
                               root.actorTint(root.currentActorKind).g,
                               root.actorTint(root.currentActorKind).b,
                               theme.light ? 0.16 : 0.22)
                border.width: 1
                border.color: Qt.rgba(root.actorTint(root.currentActorKind).r,
                                      root.actorTint(root.currentActorKind).g,
                                      root.actorTint(root.currentActorKind).b, 0.45)

                RowLayout {
                    id: actorRow
                    anchors.centerIn: parent
                    spacing: 5

                    Rectangle {
                        Layout.preferredWidth: 6
                        Layout.preferredHeight: 6
                        radius: 3
                        color: root.actorTint(root.currentActorKind)
                    }
                    Label {
                        text: root.currentActor
                        font.family: root.monoFont
                        font.pixelSize: 11
                        font.bold: true
                        color: theme.foreground
                    }
                }
            }

            // Frame label
            Label {
                objectName: "frameLabel"
                Layout.fillWidth: true
                text: root.currentLabel
                font.pixelSize: 12
                elide: Text.ElideRight
                color: theme.foreground
            }

            // Timestamp
            Label {
                visible: root.currentTimestamp > 0
                text: root.formatTime(root.currentTimestamp)
                font.family: root.monoFont
                font.pixelSize: 11
                color: root.mutedColor
            }

            // +added / -deleted stats for this frame or A<->B range
            RowLayout {
                visible: root.totalAdded > 0 || root.totalDeleted > 0
                spacing: 6

                Label {
                    text: "+" + root.totalAdded.toLocaleString(Qt.locale(), 'f', 0)
                    font.family: root.monoFont
                    font.pixelSize: 11
                    font.bold: true
                    color: root.greenColor
                }
                Label {
                    text: "-" + root.totalDeleted.toLocaleString(Qt.locale(), 'f', 0)
                    font.family: root.monoFont
                    font.pixelSize: 11
                    font.bold: true
                    color: root.redColor
                }
            }

            // Frame position counter
            Label {
                text: root.frames.length > 0
                      ? qsTr("%1 / %2").arg(root.currentIndex + 1).arg(root.frames.length)
                      : ""
                font.family: root.monoFont
                font.pixelSize: 11
                color: root.mutedColor
            }
        }

        // The magnetic-tape ruler stays chronological left-to-right even in
        // right-to-left locales so scrubbing Left/Right matches visual direction.
        Item {
            id: rulerArea
            Layout.fillWidth: true
            Layout.fillHeight: true
            LayoutMirroring.enabled: false

            readonly property int count: root.frames.length
            readonly property real padX: 12
            readonly property real usableW: Math.max(1, width - padX * 2)

            function xForIndex(idx) {
                if (count <= 1)
                    return padX + usableW * 0.5
                return padX + (idx / (count - 1)) * usableW
            }

            function indexForX(px) {
                if (count <= 1)
                    return 0
                const t = Math.max(0, Math.min(1, (px - padX) / usableW))
                return Math.round(t * (count - 1))
            }

            // Subtle tape track background
            Rectangle {
                anchors.fill: parent
                radius: Math.min(4, theme.radius)
                color: theme.background
                border.width: 1
                border.color: root.borderColor
            }

            // Center horizon line separating green additions (up) from red deletions (down)
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 4
                anchors.rightMargin: 4
                y: Math.round(parent.height * 0.54)
                height: 1
                color: root.borderColor
            }

            // A<->B range highlight band
            Rectangle {
                visible: root.comparing && rulerArea.count > 1
                readonly property real xA: rulerArea.xForIndex(Math.min(root.markIndex, root.currentIndex))
                readonly property real xB: rulerArea.xForIndex(Math.max(root.markIndex, root.currentIndex))
                x: xA
                y: 2
                width: Math.max(4, xB - xA)
                height: parent.height - 4
                color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, theme.light ? 0.16 : 0.20)
                border.width: 1
                border.color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.5)
            }

            // Individual frame churn ticks
            Canvas {
                id: tickCanvas
                anchors.fill: parent

                onPaint: {
                    const ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    const list = root.frames
                    const n = list.length
                    if (n === 0)
                        return

                    const midY = Math.round(height * 0.54)
                    const maxUp = midY - 12
                    const maxDown = height - midY - 6
                    const slotW = n > 1 ? Math.min(16, Math.max(3, (rulerArea.usableW / (n - 1)) * 0.58)) : 12

                    // Subtle tape ruler micro-ticks along the bottom track edge
                    ctx.fillStyle = root.borderColor
                    ctx.globalAlpha = 0.7
                    const tickStep = 14
                    for (let rx = rulerArea.padX; rx <= width - rulerArea.padX; rx += tickStep)
                        ctx.fillRect(Math.round(rx), height - 4, 1, 3)

                    for (let i = 0; i < n; ++i) {
                        const f = list[i]
                        const cx = rulerArea.xForIndex(i)
                        const active = (i === root.currentIndex)
                        const marked = (i === root.markIndex)

                        const addH = f.added > 0 ? Math.max(3, Math.min(maxUp, Math.log2(f.added + 1) * 3.8)) : 0
                        const delH = f.deleted > 0 ? Math.max(3, Math.min(maxDown, Math.log2(f.deleted + 1) * 3.4)) : 0

                        // Addition bar (above center)
                        if (addH > 0) {
                            ctx.fillStyle = root.greenColor
                            ctx.globalAlpha = active ? 1.0 : (f.isBaseline ? 0.45 : 0.78)
                            ctx.fillRect(cx - slotW * 0.5, midY - addH, slotW, addH)
                        }

                        // Deletion bar (below center)
                        if (delH > 0) {
                            ctx.fillStyle = root.redColor
                            ctx.globalAlpha = active ? 1.0 : (f.isBaseline ? 0.45 : 0.78)
                            ctx.fillRect(cx - slotW * 0.5, midY + 1, slotW, delH)
                        }

                        // Baseline or empty-change notch so every frame is visible
                        if (addH === 0 && delH === 0) {
                            ctx.fillStyle = root.mutedColor
                            ctx.globalAlpha = active ? 0.95 : 0.55
                            ctx.fillRect(cx - 1.5, midY - 4, 3, 9)
                        }

                        // Top actor indicator pip
                        ctx.globalAlpha = active ? 1.0 : 0.85
                        ctx.fillStyle = root.actorTint(f.actorKind)
                        ctx.beginPath()
                        ctx.arc(cx, 6, active ? 3.0 : 2.1, 0, Math.PI * 2)
                        ctx.fill()

                        // Mark A vertical pin
                        if (marked) {
                            ctx.globalAlpha = 0.95
                            ctx.fillStyle = theme.accent
                            ctx.fillRect(cx - 1, 2, 2, height - 4)
                        }
                    }
                    ctx.globalAlpha = 1.0
                }
            }

            // Repaint ticks whenever frames, selection, or theme colors change
            Connections {
                target: root
                function onFramesChanged() { tickCanvas.requestPaint() }
                function onCurrentIndexChanged() { tickCanvas.requestPaint() }
                function onMarkIndexChanged() { tickCanvas.requestPaint() }
                function onSurfaceColorChanged() { tickCanvas.requestPaint() }
                function onGreenColorChanged() { tickCanvas.requestPaint() }
                function onRedColorChanged() { tickCanvas.requestPaint() }
            }
            onWidthChanged: tickCanvas.requestPaint()
            onHeightChanged: tickCanvas.requestPaint()

            // Animated playhead needle
            Item {
                id: playhead
                visible: rulerArea.count > 0
                x: rulerArea.xForIndex(Math.max(0, root.currentIndex))
                y: 0
                width: 2
                height: parent.height

                Behavior on x {
                    NumberAnimation {
                        duration: 110
                        easing.type: Easing.OutCubic
                    }
                }

                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 1
                    width: 2
                    height: parent.height - 2
                    color: theme.accent
                }

                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 0
                    width: 8
                    height: 3
                    radius: 1
                    color: theme.accent
                }

                Rectangle {
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: parent.height - 3
                    width: 8
                    height: 3
                    radius: 1
                    color: theme.accent
                }
            }

            // Click or drag to scrub through frames directly
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.PointingHandCursor
                onPressed: function(mouse) {
                    if (rulerArea.count > 0)
                        root.frameSelected(rulerArea.indexForX(mouse.x))
                }
                onPositionChanged: function(mouse) {
                    if (pressed && rulerArea.count > 0)
                        root.frameSelected(rulerArea.indexForX(mouse.x))
                }
            }
        }
    }

    // Bottom hairline divider
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: root.borderColor
    }
}
