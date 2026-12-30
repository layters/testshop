import QtQuick 2.12
import QtQuick.Controls 2.12

import "." as NeroshopComponents

// A text that opens something
Button {
    id: linkButton
    property string color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
    hoverEnabled: true
    padding: 0; leftPadding: 0; rightPadding: 0
    contentItem: Text {
        text: linkButton.text
        textFormat: Text.PlainText
        color: linkButton.color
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
