import QtQuick 2.12
import QtQuick.Layouts 1.12
import FontAwesome 1.0
import "." as NeroshopComponents

RowLayout {
    id: root
    property real average: 0
    property int count: 0
    property int starSize: 13
    property bool showLabel: true

    spacing: 6
    Accessible.role: Accessible.StaticText
    Accessible.name: count <= 0 ? qsTr("No reviews yet")
        : qsTr("Rating: %1 out of 5, %2 reviews").arg(average.toFixed(1)).arg(count)

    Row {
        spacing: 2
        Repeater {
            model: 5
            Text {
                readonly property bool lit: root.count > 0 && root.average > index
                readonly property bool half: lit && root.average < index + 1
                text: half ? FontAwesome.starHalfStroke : FontAwesome.star
                Accessible.ignored: true
                font.family: lit ? FontAwesome.fontFamilySolid : FontAwesome.fontFamily
                font.weight: lit ? Font.Black : Font.Normal
                font.pixelSize: root.starSize
                color: lit ? NeroshopComponents.Style.starColor : NeroshopComponents.Style.starEmptyColor
            }
        }
    }
    Text {
        visible: root.showLabel
        textFormat: Text.PlainText
        font.pointSize: 10
        color: NeroshopComponents.Style.mutedTextColor
        text: root.count <= 0 ? qsTr("No reviews yet")
            : qsTr("%1 (%2 %3)").arg(root.average.toFixed(1)).arg(root.count).arg(root.count === 1 ? qsTr("review") : qsTr("reviews"))
    }
}
