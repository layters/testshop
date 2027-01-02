import QtQuick 2.12
import "." as NeroshopComponents

FocusScope {
    id: root
    property int value: 1
    property int minimumValue: 1
    property int maximumValue: 100
    property bool directMode: true
    property string accessibleLabel: qsTr("Quantity")
    signal decrementRequested()
    signal incrementRequested()

    implicitWidth: 96
    implicitHeight: 28
    Accessible.role: Accessible.SpinBox
    Accessible.name: qsTr("%1: %2").arg(accessibleLabel).arg(value)

    Accessible.onIncreaseAction: step(1)
    Accessible.onDecreaseAction: step(-1)

    Keys.onPressed: {
        if (!enabled) return
        if ((event.key === Qt.Key_Plus || event.key === Qt.Key_Equal || event.key === Qt.Key_Up || event.key === Qt.Key_Right) && value < maximumValue) {
            step(1)
            event.accepted = true
        } else if ((event.key === Qt.Key_Minus || event.key === Qt.Key_Down || event.key === Qt.Key_Left) && value > minimumValue) {
            step(-1)
            event.accepted = true
        }
    }
    function step(delta) {
        if (!enabled || (delta > 0 ? value >= maximumValue : value <= minimumValue)) return
        if (directMode) value += delta
        else if (delta > 0) incrementRequested()
        else decrementRequested()
    }

    Rectangle {
        anchors.fill: parent
        radius: 4
        color: NeroshopComponents.Style.surfaceAltColor
        border.color: root.activeFocus ? NeroshopComponents.Style.neroshopPurpleColor : NeroshopComponents.Style.borderColor
        border.width: root.activeFocus ? 2 : 1
        Text {
            anchors.fill: parent
            anchors.leftMargin: 28
            anchors.rightMargin: 28
            text: String(root.value)
            textFormat: Text.PlainText
            color: root.enabled ? NeroshopComponents.Style.textColor : NeroshopComponents.Style.mutedTextColor
            font.bold: true
            font.pointSize: 9.5
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        Repeater {
            id: stepBtns
            model: [-1, 1]
            NeroshopComponents.ActionButton {
                objectName: modelData < 0 ? "stepperDecButton" : "stepperIncButton"
                anchors.left: modelData < 0 ? parent.left : undefined
                anchors.right: modelData > 0 ? parent.right : undefined
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                width: 28
                variant: "ghost"
                compact: true
                text: modelData < 0 ? "−" : "+"
                enabled: root.enabled && (modelData < 0 ? root.value > root.minimumValue : root.value < root.maximumValue)
                Accessible.name: (modelData < 0 ? qsTr("Decrease %1") : qsTr("Increase %1")).arg(root.accessibleLabel)
                Keys.forwardTo: [root]
                onEnabledChanged: {
                    const other = stepBtns.itemAt(index ^ 1)
                    if (!enabled && activeFocus && other && other.enabled) other.forceActiveFocus()
                }
                onClicked: {
                    forceActiveFocus()
                    root.step(modelData)
                }
            }
        }
        Repeater {
            model: [28, parent.width - 29]
            Rectangle {
                x: modelData
                y: 4
                width: 1
                height: parent.height - 8
                color: NeroshopComponents.Style.subtleBorderColor
            }
        }
    }
}
