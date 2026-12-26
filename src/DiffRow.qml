import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Single unified-diff row with old/new line-number gutters, theme-aware add/del
// washes, active-hunk indicator bar, and HTML-escaped intra-line highlights.
Rectangle {
    id: row
    // Source code diffs always read left-to-right with identical gutters even in RTL locales.
    LayoutMirroring.enabled: false
    LayoutMirroring.childrenInherit: true

    required property int kind        // 0=Context, 1=Add, 2=Del, 3=HunkHeader
    required property int oldLine
    required property int newLine
    required property int hunkIndex
    required property string text
    required property int hlStart
    required property int hlLen

    required property int activeHunkIndex
    required property string monoFont
    required property color mutedColor
    required property color greenColor
    required property color redColor
    required property color hunkBgColor
    required property color borderColor

    readonly property bool isHunk: kind === 3
    readonly property bool isAdd: kind === 1
    readonly property bool isDel: kind === 2
    readonly property bool isActiveHunk: hunkIndex >= 0 && hunkIndex === activeHunkIndex

    height: isHunk ? 28 : 22

    color: {
        if (isHunk)
            return row.hunkBgColor
        if (isAdd)
            return Qt.rgba(row.greenColor.r, row.greenColor.g, row.greenColor.b, theme.light ? 0.14 : 0.16)
        if (isDel)
            return Qt.rgba(row.redColor.r, row.redColor.g, row.redColor.b, theme.light ? 0.14 : 0.16)
        return "transparent"
    }

    function escapeHtml(str) {
        return str.replace(/&/g, "&amp;")
                  .replace(/</g, "&lt;")
                  .replace(/>/g, "&gt;")
                  .replace(/"/g, "&quot;")
                  .replace(/\t/g, "&nbsp;&nbsp;&nbsp;&nbsp;")
                  .replace(/ /g, "&nbsp;")
    }

    function colorToRgbaCss(c, alpha) {
        return "rgba(" + Math.round(c.r * 255) + "," + Math.round(c.g * 255) + ","
               + Math.round(c.b * 255) + "," + alpha + ")"
    }

    readonly property string renderedCode: {
        if (hlStart >= 0 && hlLen > 0 && hlStart + hlLen <= text.length && (isAdd || isDel)) {
            const before = escapeHtml(text.slice(0, hlStart))
            const mid = escapeHtml(text.slice(hlStart, hlStart + hlLen))
            const after = escapeHtml(text.slice(hlStart + hlLen))
            const tint = isAdd
                         ? colorToRgbaCss(row.greenColor, theme.light ? 0.34 : 0.38)
                         : colorToRgbaCss(row.redColor, theme.light ? 0.34 : 0.38)
            return before + "<span style=\"background-color:" + tint + ";\">" + mid + "</span>" + after
        }
        return text
    }

    readonly property bool hasInlineHighlight: hlStart >= 0 && hlLen > 0 && hlStart + hlLen <= text.length && (isAdd || isDel)

    // Active-hunk accent rail along the left edge (code stays LTR)
    Rectangle {
        visible: row.isActiveHunk
        x: 0
        y: 0
        width: 3
        height: parent.height
        color: theme.accent
    }

    // Subtle divider above hunk headers
    Rectangle {
        visible: row.isHunk
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 1
        color: row.borderColor
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 6
        anchors.rightMargin: 12
        spacing: 0
        // Source code diffs always read left-to-right regardless of UI locale.
        LayoutMirroring.enabled: false

        // Old line number
        Label {
            Layout.preferredWidth: 42
            Layout.fillHeight: true
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignRight
            rightPadding: 8
            text: row.isHunk ? "" : (row.oldLine > 0 ? String(row.oldLine) : "")
            font.family: row.monoFont
            font.pixelSize: 11
            color: row.mutedColor
        }

        // New line number
        Label {
            Layout.preferredWidth: 42
            Layout.fillHeight: true
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignRight
            rightPadding: 10
            text: row.isHunk ? "" : (row.newLine > 0 ? String(row.newLine) : "")
            font.family: row.monoFont
            font.pixelSize: 11
            color: row.mutedColor
        }

        // Sign gutter (+ / - / blank)
        Label {
            Layout.preferredWidth: 18
            Layout.fillHeight: true
            verticalAlignment: Text.AlignVCenter
            horizontalAlignment: Text.AlignHCenter
            text: row.isAdd ? "+" : (row.isDel ? "-" : "")
            font.family: row.monoFont
            font.pixelSize: 12
            font.bold: true
            color: row.isAdd ? row.greenColor : (row.isDel ? row.redColor : row.mutedColor)
        }

        // Code or hunk header text
        Text {
            Layout.fillWidth: true
            Layout.fillHeight: true
            verticalAlignment: Text.AlignVCenter
            text: row.hasInlineHighlight ? row.renderedCode : row.text
            textFormat: row.hasInlineHighlight ? Text.RichText : Text.PlainText
            font.family: row.monoFont
            font.pixelSize: row.isHunk ? 11 : 12
            font.bold: row.isHunk
            color: row.isHunk ? theme.accent : theme.foreground
            elide: Text.ElideRight
        }
    }
}
