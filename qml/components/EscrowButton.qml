import QtQuick 2.12
import QtQuick.Controls 2.12

Button {
    id: control
    readonly property color ink: Style.darkTheme ? "#f7f7fb" : "#21212b"
    hoverEnabled: true
    Accessible.name: text
    horizontalPadding: 12
    implicitHeight: Math.max(36, implicitContentHeight + 14)
    font.pixelSize: 14
    font.weight: highlighted ? Font.DemiBold : Font.Medium
    contentItem: Text {
        text: control.checkable ? control.text + (control.checked ? "  ▴" : "  ▾") : control.text
        textFormat: Text.PlainText
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        color: control.highlighted ? "white" : control.ink
    }
    background: Rectangle {
        radius: 8
        color: control.highlighted
            ? (control.down ? Style.neroshopPurpleShadedColor : control.hovered ? Qt.darker(Style.neroshopPurpleTintedColor, 1.05) : Style.neroshopPurpleColor)
            : control.down || control.checked || control.hovered ? (Style.darkTheme ? "#454253" : "#e4deef") : "transparent"
        border.width: control.visualFocus ? 2 : control.highlighted ? 0 : 1
        border.color: control.visualFocus ? control.ink : (Style.darkTheme ? "#77778a" : "#908d9d")
    }
}
