// This is the order confirmation/checkout page that is displayed before an order is placed
import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12

import "../components" as NeroshopComponents

Page {
    background: Rectangle {
        color: "transparent"
    }
    id: checkoutPage
    property color textColor: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
    readonly property bool escrowEnabled: User.isEscrowEnabled()
    // Named and numbered like PaymentOption
    readonly property var options: [
        { name: "Escrow", text: qsTr("Escrow, 2-of-3 with an arbiter (experimental)") },
        { name: "Multisig", text: qsTr("Multisig, 2-of-2, no arbiter (experimental)") },
        { name: "Finalize", text: qsTr("Finalize, pay the seller directly") }
    ]
    property var choice: null // see User.getPaymentChoice()
    property int option: -1
    property string result: ""
    property bool placed: false
    function load() {
        choice = User.getPaymentChoice()
        option = choice.problem ? -1 : options.findIndex(function(o) { return !choice.refused[o.name] })
    }
    onOptionChanged: riskAccepted.checked = false
    // Reads the listings from the network, so let the page appear first
    Timer { interval: 50; running: checkoutPage.escrowEnabled; onTriggered: checkoutPage.load() }

    ColumnLayout {
	    width: parent.width
		Label {
			visible: checkoutPage.escrowEnabled
			Layout.fillWidth: true
			wrapMode: Text.Wrap
			color: checkoutPage.textColor
			font.bold: true
			text: checkoutPage.choice ? qsTr("How do you want to pay?") : qsTr("Checking which payment options the sellers accept...")
		}
		Repeater {
			model: checkoutPage.escrowEnabled && checkoutPage.choice ? checkoutPage.options : []
			ColumnLayout {
				readonly property string refusal: checkoutPage.choice.refused[modelData.name] || ""
				Layout.fillWidth: true
				spacing: 0
				RadioButton {
					enabled: !checkoutPage.choice.problem && !parent.refusal && !checkoutPage.placed
					palette.windowText: enabled ? checkoutPage.textColor : "#909090"
					text: modelData.text
					autoExclusive: false
					checked: checkoutPage.option === index
					onClicked: {
						checkoutPage.option = index
						checked = Qt.binding(function() { return checkoutPage.option === index })
					}
				}
				Label {
					visible: text.length > 0
					Layout.fillWidth: true
					Layout.leftMargin: 40
					wrapMode: Text.Wrap
					textFormat: Text.PlainText // may name a product
					color: "#909090"
					text: parent.refusal.substring(0, 120)
				}
			}
		}
		Label {
			visible: text.length > 0
			Layout.fillWidth: true
			wrapMode: Text.Wrap
			textFormat: Text.PlainText
			color: "#e05050"
			font.bold: true
			text: checkoutPage.result || (checkoutPage.choice ? checkoutPage.choice.problem : "")
		}
		Label {
			visible: checkoutPage.option === 0 || checkoutPage.option === 1
			Layout.fillWidth: true
			wrapMode: Text.Wrap
			color: checkoutPage.textColor
			text: qsTr("Escrow is experimental, do not use it with real funds. The network fee comes out of the payout or refund.")
				+ (checkoutPage.option === 0 ? " " + qsTr("The arbiter gets 0.5% of each fully funded order from the payout or refund, even without a dispute.") : "")
		}
		Label {
			visible: checkoutPage.option === 1 || checkoutPage.option === 2
			Layout.fillWidth: true
			wrapMode: Text.Wrap
			color: "#e05050"
			font.bold: true
			text: checkoutPage.option === 1
				? qsTr("2-of-2 has no arbiter. If either side disappears or refuses to sign, the money stays locked forever and nobody can recover it.")
				: qsTr("Finalize has no protection at all. The money goes straight to the seller before anything is shipped, and nobody can get it back for you. Use it only with a seller you trust.")
		}
		CheckBox {
			id: riskAccepted
			visible: checkoutPage.option === 1 || checkoutPage.option === 2
			enabled: !checkoutPage.placed
			palette.windowText: checkoutPage.textColor
			text: checkoutPage.option === 1 ? qsTr("I accept that the money can be locked forever") : qsTr("I trust this seller and accept the risk")
		}
		Label {
			visible: checkoutPage.placed
			Layout.fillWidth: true
			wrapMode: Text.Wrap
			color: checkoutPage.textColor
			font.bold: true
			text: checkoutPage.option === 2
				? qsTr("Order placed. Your orders page shows the address and the amount to pay.")
				: qsTr("Order placed. Go to your orders page to open the escrow. Do not pay before it shows you an address.")
		}
		Button {
			Layout.fillWidth: true
			implicitHeight: 50
			text: "Place order"
			enabled: !checkoutPage.escrowEnabled || (checkoutPage.option >= 0 && !checkoutPage.placed && (!riskAccepted.visible || riskAccepted.checked))
			contentItem: Text {
				text: parent.text
				font: parent.font
				color: parent.enabled ? "#ffffff" : "#d0d0d0"
				horizontalAlignment: Text.AlignHCenter
				verticalAlignment: Text.AlignVCenter
			}
			font.pixelSize: 16
			background: Rectangle {
				color: parent.enabled ? "#8071a8" : "#555555"
			}
			onClicked: {
			    const shipping_obj = {
			        // name(first, last)
			        name: "Jack", // first, last
			        // address1(street, p.o box, company name, etc.)
			        address: "12 Robot Street",
			        // address2(apt number, suite, unit, building, floor, etc.)
		            apt_number: "",//// suite = apt_number, unit = apt_number, building = apt_number, floor = apt_number,
		            city: "Boston",
		            state: "Massachusetts",//// province: state, region: state,		            
		            zip_code: "02115",//// postal_code: zip_code,
		            // notes - should be placed outside shipping_obj
		            //notes: "" // any additional notes like delivery instructions or contact information
			    };
				const json = JSON.stringify(shipping_obj);
				const reason = User.createOrder(json, checkoutPage.escrowEnabled ? checkoutPage.option : 0)
				checkoutPage.result = reason
				checkoutPage.placed = checkoutPage.escrowEnabled && !reason
			}
		}
	}
}
