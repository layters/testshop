import QtQuick 2.12
import QtQuick.Layouts 1.12
import FontAwesome 1.0
import "." as NeroshopComponents

Rectangle {
    id: root
    property string tone: "warning"
    property string iconText: ""
    property string text: ""
    property string actionText: ""
    property string actionVariant: "primary"
    property bool compact: false
    signal actionClicked()

    readonly property bool isError: tone === "error"
    readonly property color fgColor: isError ? NeroshopComponents.Style.errorTextColor : NeroshopComponents.Style.warningTextColor
    implicitWidth: row.implicitWidth + (compact ? 12 : 16)
    implicitHeight: row.implicitHeight + (compact ? 12 : 16)
    radius: compact ? 4 : 5
    color: isError ? NeroshopComponents.Style.errorBgColor : NeroshopComponents.Style.warningBgColor
    border.color: isError ? NeroshopComponents.Style.errorColor : NeroshopComponents.Style.warningColor
    border.width: compact ? 0 : 1

    RowLayout {
        id: row
        anchors.fill: parent
        anchors.margins: root.compact ? 6 : 8
        spacing: 8
        Text {
            visible: root.iconText.length > 0
            text: root.iconText
            Accessible.ignored: true
            font.family: FontAwesome.fontFamilySolid
            font.weight: Font.Black
            font.pixelSize: root.compact ? 12 : 14
            color: root.fgColor
            Layout.alignment: Qt.AlignTop
        }
        Text {
            Layout.fillWidth: true
            text: root.text
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            font.pointSize: root.compact ? 8.5 : 9.5
            font.bold: root.compact
            color: root.fgColor
            Accessible.role: Accessible.AlertMessage
        }
        NeroshopComponents.ActionButton {
            visible: root.actionText.length > 0
            text: root.actionText
            variant: root.actionVariant
            compact: true
            implicitHeight: 24
            fontPointSize: 8
            onClicked: root.actionClicked()
        }
    }
}
