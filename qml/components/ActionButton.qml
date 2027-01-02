import QtQuick 2.12
import QtQuick.Controls 2.12
import FontAwesome 1.0
import "." as NeroshopComponents

Button {
    id: root
    property string variant: "secondary" // primary | secondary | danger | link | icon | ghost
    property string iconText: ""
    property bool iconSolid: true
    property color iconColor: textColor
    property bool compact: false
    property real fontPointSize: variant === "ghost" ? 11 : (variant === "primary" ? (compact ? 9 : 11) : (compact ? 9 : 10))
    property bool boldText: variant === "primary" || variant === "link" || variant === "ghost"
    property int elideMode: Text.ElideRight
    property int maxLines: 1
    property color customTextColor: "transparent"

    readonly property bool isLink: variant === "link"
    readonly property bool isIcon: variant === "icon"
    readonly property bool borderless: isLink || variant === "ghost"
    readonly property color textColor: customTextColor.a > 0 ? customTextColor
        : variant === "primary" ? (enabled ? NeroshopComponents.Style.primaryButtonTextColor : NeroshopComponents.Style.mutedTextColor)
        : variant === "danger" ? (hovered ? NeroshopComponents.Style.errorTextColor : NeroshopComponents.Style.textColor)
        : isLink ? (enabled ? (hovered ? NeroshopComponents.Style.linkHoverColor : NeroshopComponents.Style.linkColor) : NeroshopComponents.Style.mutedTextColor)
        : isIcon ? (hovered ? "#ffffff" : NeroshopComponents.Style.textColor)
        : (enabled ? NeroshopComponents.Style.textColor : NeroshopComponents.Style.mutedTextColor)

    hoverEnabled: true
    opacity: (variant === "ghost" && !enabled) ? 0.45 : 1.0
    padding: 0
    leftPadding: isLink ? 1 : ((isIcon || borderless) ? 0 : (compact ? 10 : 14))
    rightPadding: leftPadding
    implicitHeight: isLink ? labelText.implicitHeight + 2 : (isIcon ? 34 : (compact ? 28 : 40))
    implicitWidth: isIcon ? 34 : (labelText.implicitWidth + (iconText ? (text ? 20 : 16) : 0) + leftPadding + rightPadding)
    Keys.onReturnPressed: if (enabled) clicked()
    Keys.onEnterPressed: if (enabled) clicked()

    background: Rectangle {
        radius: root.isIcon ? height / 2 : (root.compact ? 4 : 5)
        opacity: root.isIcon ? 0.92 : 1.0
        color: root.isLink ? "transparent"
            : root.variant === "ghost" ? (root.hovered && root.enabled ? NeroshopComponents.Style.surfaceColor : "transparent")
            : root.variant === "primary" ? (!root.enabled ? NeroshopComponents.Style.surfaceAltColor : (root.hovered ? NeroshopComponents.Style.primaryButtonHoverColor : NeroshopComponents.Style.primaryButtonColor))
            : root.variant === "danger" ? (root.hovered ? NeroshopComponents.Style.errorBgColor : "transparent")
            : root.isIcon ? (root.hovered ? NeroshopComponents.Style.neroshopPurpleColor : NeroshopComponents.Style.surfaceColor)
            : (root.hovered && root.enabled ? NeroshopComponents.Style.surfaceAltColor : (root.compact ? "transparent" : NeroshopComponents.Style.surfaceColor))
        border.color: root.activeFocus ? (root.variant === "primary" ? NeroshopComponents.Style.textColor : NeroshopComponents.Style.neroshopPurpleColor)
            : root.borderless ? "transparent"
            : root.variant === "primary" ? (root.enabled ? "transparent" : NeroshopComponents.Style.borderColor)
            : root.variant === "danger" ? (root.hovered ? NeroshopComponents.Style.errorColor : NeroshopComponents.Style.borderColor)
            : NeroshopComponents.Style.borderColor
        border.width: root.activeFocus ? 2 : (root.borderless ? 0 : 1)
    }
    contentItem: Item {
        Row {
            anchors.verticalCenter: parent.verticalCenter
            anchors.horizontalCenter: root.isLink ? undefined : parent.horizontalCenter
            width: root.isLink ? parent.width : undefined
            spacing: root.iconText && root.text ? 6 : 0
            Text {
                visible: root.iconText.length > 0
                anchors.verticalCenter: parent.verticalCenter
                text: root.iconText
                Accessible.ignored: true
                font.family: root.iconSolid ? FontAwesome.fontFamilySolid : FontAwesome.fontFamily
                font.weight: root.iconSolid ? Font.Black : Font.Normal
                font.pixelSize: root.isIcon ? 15 : 13
                color: root.iconColor
            }
            Text {
                id: labelText
                visible: root.text.length > 0
                width: root.isLink ? parent.width : undefined
                anchors.verticalCenter: parent.verticalCenter
                text: root.text
                textFormat: Text.PlainText
                font.pointSize: root.fontPointSize
                font.bold: root.boldText
                font.underline: root.isLink && root.enabled && (root.hovered || root.activeFocus)
                color: root.textColor
                elide: root.elideMode
                wrapMode: root.maxLines > 1 ? Text.Wrap : Text.NoWrap
                maximumLineCount: root.maxLines
            }
        }
    }
    MouseArea {
        anchors.fill: parent
        onPressed: mouse.accepted = false
        cursorShape: root.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
    }
}
