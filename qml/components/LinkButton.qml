import QtQuick 2.12
import QtQuick.Controls 2.12

import "." as NeroshopComponents

// A text that opens something
Button {
    id: linkButton
    // Not on Style yet
    readonly property color hoverColor: NeroshopComponents.Style.darkTheme ? "#c4b8e8" : "#2f2259"
    hoverEnabled: true
    padding: 0; leftPadding: 0; rightPadding: 0
    font.pointSize: 10
    contentItem: Text {
        text: linkButton.text
        textFormat: Text.PlainText
        color: !linkButton.enabled ? NeroshopComponents.Style.mutedTextColor : linkButton.hovered ? linkButton.hoverColor : NeroshopComponents.Style.linkColor
        font.pointSize: linkButton.font.pointSize
        font.bold: true
        font.underline: linkButton.enabled && (linkButton.hovered || linkButton.visualFocus)
        elide: Text.ElideRight
    }
    background: Item {}
    MouseArea {
        anchors.fill: parent
        enabled: linkButton.enabled
        onPressed: mouse.accepted = false
        cursorShape: Qt.PointingHandCursor
    }
}
