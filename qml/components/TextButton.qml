import QtQuick 2.12
import QtQuick.Controls 2.12

import "." as NeroshopComponents

// A button with only a text on it
Button {
    id: textButton
    property string color: NeroshopComponents.Style.neroshopPurpleColor
    hoverEnabled: true
    leftPadding: 15; rightPadding: leftPadding
    topPadding: 10; bottomPadding: topPadding
    opacity: enabled ? 1.0 : 0.5
    contentItem: Text {
        text: textButton.text
        color: "#ffffff"
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        radius: 5
        color: textButton.hovered ? Qt.lighter(textButton.color, 1.2) : textButton.color
        border.color: "#ffffff"
        border.width: textButton.visualFocus ? 2 : 0
    }
    MouseArea {
        anchors.fill: parent
        onPressed: mouse.accepted = false
        cursorShape: Qt.PointingHandCursor
    }
}
