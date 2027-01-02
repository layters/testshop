import QtQuick 2.12
import QtQuick.Controls 2.12

import "." as NeroshopComponents

// A button with only a text on it. Looks like the ActionButton that comes with the shopping pages
Button {
    id: textButton
    property string variant: "secondary" // primary | secondary | danger
    property bool compact: false
    readonly property bool primary: variant === "primary"
    readonly property bool danger: variant === "danger"
    // These two are not on Style yet
    readonly property color primaryHoverColor: NeroshopComponents.Style.darkTheme ? "#7867a3" : "#5c4d84"
    readonly property color focusColor: NeroshopComponents.Style.darkTheme ? "#c4b8e8" : "#2f2259"
    hoverEnabled: true
    implicitHeight: compact ? 28 : 40
    implicitWidth: implicitContentWidth + leftPadding + rightPadding
    padding: 0
    leftPadding: compact ? 10 : 14; rightPadding: leftPadding
    font.pointSize: compact ? 9 : (primary ? 11 : 10)
    font.bold: primary
    contentItem: Text {
        text: textButton.text
        textFormat: Text.PlainText
        font: textButton.font
        color: !textButton.enabled ? NeroshopComponents.Style.mutedTextColor
            : textButton.primary ? "#ffffff"
            : textButton.danger && textButton.hovered ? NeroshopComponents.Style.errorTextColor
            : NeroshopComponents.Style.textColor
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        radius: textButton.compact ? 4 : 5
        color: textButton.primary ? (!textButton.enabled ? NeroshopComponents.Style.surfaceAltColor : textButton.hovered ? textButton.primaryHoverColor : NeroshopComponents.Style.neroshopPurpleColor)
            : textButton.danger ? (textButton.hovered ? NeroshopComponents.Style.errorBgColor : "transparent")
            : textButton.hovered ? NeroshopComponents.Style.surfaceAltColor : textButton.compact ? "transparent" : NeroshopComponents.Style.surfaceColor
        border.color: textButton.visualFocus ? textButton.focusColor
            : textButton.primary ? (textButton.enabled ? "transparent" : NeroshopComponents.Style.borderColor)
            : textButton.danger && textButton.hovered ? NeroshopComponents.Style.errorTextColor
            : NeroshopComponents.Style.borderColor
        border.width: textButton.visualFocus ? 2 : 1
    }
    MouseArea {
        anchors.fill: parent
        onPressed: mouse.accepted = false
        cursorShape: Qt.PointingHandCursor
    }
}
