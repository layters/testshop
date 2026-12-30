import QtQuick 2.12
import QtQuick.Controls 2.12
import "."

// Load only when the address can be shown. An empty amount means that sending
// the full order amount would be wrong (for example, after a partial payment).
Grid {
    id: payment
    columns: width < 400 ? 1 : 2
    horizontalItemAlignment: Grid.AlignHCenter
    verticalItemAlignment: Grid.AlignVCenter
    property string address
    property string amount
    spacing: 10

    Timer {
        id: copied
        property int buttonIndex
        interval: 1500
    }

    Column {
        width: payment.columns === 1 ? payment.width : payment.width - code.width - payment.spacing
        spacing: 12

        TextArea {
            objectName: "paymentAddress"
            Accessible.name: qsTr("Payment address")
            width: parent.width
            text: payment.address
            textFormat: TextEdit.PlainText
            readOnly: true
            selectByMouse: true
            activeFocusOnTab: true
            wrapMode: TextEdit.WrapAnywhere
            font.family: Style.fontFiraCodeRegular.name || (Qt.platform.os === "osx" ? "Menlo" : "monospace")
            font.pixelSize: 14
            color: Style.darkTheme ? "white" : "#202020"
            padding: 8
            background: Rectangle {
                radius: 6
                color: Style.darkTheme ? Style.getColorsFromTheme()[0] : "white"
                border.width: parent.activeFocus ? 2 : 0
                border.color: Style.darkTheme ? "#bca9ea" : Style.neroshopPurpleColor
            }
        }
        Flow {
            width: parent.width
            spacing: 8
            Repeater {
                model: [qsTr("Copy address"), qsTr("Copy amount")]
                EscrowButton {
                    visible: index === 0 || payment.amount.length > 0
                    compact: true
                    width: Math.min(parent.width, Math.max(110, implicitWidth))
                    text: copied.running && copied.buttonIndex === index ? qsTr("Copied") : modelData
                    Accessible.name: modelData
                    onClicked: {
                        Backend.copyTextToClipboard(index === 0 ? payment.address : payment.amount)
                        copied.buttonIndex = index
                        copied.restart()
                    }
                }
            }
        }
    }

    // The wallet provider returns 37 × 37 modules for a Monero address.
    // Scale by three and leave four white modules on each side.
    Rectangle {
        id: code
        width: 135
        height: width
        radius: 6
        color: "white"
        Image {
            objectName: "paymentQr"
            Accessible.name: qsTr("QR code for the payment address")
            Accessible.role: Accessible.Graphic
            anchors.centerIn: parent
            source: payment.address ? "image://wallet_qr/" + payment.address : ""
            sourceSize: Qt.size(111, 111)
            smooth: false
        }
    }
}
