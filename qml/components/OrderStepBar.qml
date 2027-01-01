import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import "." as NeroshopComponents

// Four-step progress indicator for escrow orders.
// All Labels use PlainText because step text is rendered alongside order state.
RowLayout {
    id: root
    property var steps: []
    property int currentStep: 0
    property bool alertTone: false
    property bool completed: false

    readonly property bool compact: width < 400
    readonly property color doneColor: completed ? NeroshopComponents.Style.borderColor
        : NeroshopComponents.Style.neroshopPurpleColor
    readonly property color currentColor: alertTone ? NeroshopComponents.Style.errorTextColor
        : completed ? NeroshopComponents.Style.borderColor
        : NeroshopComponents.Style.neroshopPurpleColor
    readonly property color currentTextColor: alertTone ? NeroshopComponents.Style.errorTextColor
        : completed ? NeroshopComponents.Style.mutedTextColor
        : NeroshopComponents.Style.linkColor
    readonly property color inactiveLineColor: NeroshopComponents.Style.darkTheme
        ? NeroshopComponents.Style.subtleBorderColor
        : NeroshopComponents.Style.borderColor
    readonly property color badgeTextColor: completed ? NeroshopComponents.Style.textColor : "#ffffff"

    spacing: compact ? 4 : 6

    Repeater {
        model: root.steps
        GridLayout {
            readonly property bool isCurrent: index === root.currentStep
            readonly property bool isReached: index <= root.currentStep
            readonly property bool isPast: index < root.currentStep
            readonly property color nodeColor: isCurrent ? root.currentColor : root.doneColor

            Accessible.role: Accessible.StaticText
            Accessible.name: isCurrent ? qsTr("Current step: %1").arg(modelData) : modelData
            Layout.fillWidth: root.compact || index > 0
            columns: root.compact ? 1 : 3
            columnSpacing: 6
            rowSpacing: 3

            Rectangle {
                visible: index > 0 && !root.compact
                Layout.fillWidth: true
                Layout.rightMargin: 2
                height: 2
                color: !isReached ? root.inactiveLineColor
                    : (isCurrent && root.alertTone ? root.currentColor : root.doneColor)
            }

            Rectangle {
                Layout.alignment: Qt.AlignHCenter | Qt.AlignVCenter
                implicitWidth: 18
                implicitHeight: 18
                radius: 9
                color: isReached ? nodeColor : "transparent"
                border.width: 1
                border.color: isReached ? nodeColor : NeroshopComponents.Style.borderColor

                Label {
                    anchors.centerIn: parent
                    textFormat: Text.PlainText
                    text: isPast || (root.completed && isCurrent) ? "\u2713" : String(index + 1)
                    color: isCurrent && root.alertTone && NeroshopComponents.Style.darkTheme ? "#20202b"
                        : isReached ? root.badgeTextColor : NeroshopComponents.Style.mutedTextColor
                    font.pixelSize: 10
                    font.bold: true
                }
            }

            Label {
                Layout.alignment: Qt.AlignHCenter | Qt.AlignVCenter
                textFormat: Text.PlainText
                text: modelData
                color: isCurrent ? root.currentTextColor
                    : isPast ? NeroshopComponents.Style.textColor
                    : NeroshopComponents.Style.mutedTextColor
                font.pointSize: root.compact ? 8.5 : 9
                font.bold: isCurrent
            }
        }
    }
}
