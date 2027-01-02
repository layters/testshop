import QtQuick 2.12
import QtQuick.Layouts 1.12
import "." as NeroshopComponents

Rectangle {
    id: root
    property string title: ""
    property int cardPadding: 16
    property int contentSpacing: 10
    default property alias content: body.data

    implicitWidth: body.implicitWidth + cardPadding * 2
    implicitHeight: body.implicitHeight + cardPadding * 2
    radius: 6
    color: NeroshopComponents.Style.surfaceColor
    border.color: NeroshopComponents.Style.borderColor

    ColumnLayout {
        id: body
        anchors.fill: parent
        anchors.margins: root.cardPadding
        spacing: root.contentSpacing
        Text {
            visible: root.title.length > 0
            text: root.title
            textFormat: Text.PlainText
            font.bold: true
            font.pointSize: 13
            color: NeroshopComponents.Style.textColor
            Accessible.role: Accessible.Heading
        }
    }
}
