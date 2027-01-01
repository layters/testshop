import QtQuick 2.12
import QtQuick.Controls 2.12

Button {
    id: control
    readonly property color ink: Style.darkTheme ? "#f7f7fb" : "#21212b"
    property bool compact: false
    property bool danger: false
    hoverEnabled: true
    Accessible.name: text
    function pressKey(event) {
        if (event.isAutoRepeat) return
        if (checkable) {
            toggle()
            toggled()
        }
        clicked()
    }
    Keys.onReturnPressed: pressKey(event)
    Keys.onEnterPressed: pressKey(event) // keypad
    horizontalPadding: compact ? 9 : 12
    implicitHeight: compact ? Math.max(28, implicitContentHeight + 8) : Math.max(36, implicitContentHeight + 14)
    font.pixelSize: compact ? 13 : 14
    font.weight: highlighted ? Font.DemiBold : Font.Medium
    contentItem: Text {
        text: control.checkable ? control.text + (control.checked ? "  ▴" : "  ▾") : control.text
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        color: control.highlighted ? "white" : control.danger ? Style.errorTextColor : control.ink
    }
    background: Rectangle {
        radius: control.compact ? 5 : 8
        color: control.highlighted
            ? (control.down ? Style.neroshopPurpleShadedColor : control.hovered ? Qt.darker(Style.neroshopPurpleTintedColor, 1.05) : Style.neroshopPurpleColor)
            : control.down || control.checked || control.hovered ? (Style.darkTheme ? "#454253" : "#e4deef") : "transparent"
        border.width: control.visualFocus ? 2 : control.highlighted ? 0 : 1
        border.color: control.visualFocus ? control.ink : control.danger ? Style.errorTextColor : (Style.darkTheme ? "#77778a" : "#908d9d")
    }
}
