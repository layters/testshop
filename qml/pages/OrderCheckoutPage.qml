// This is the order confirmation/checkout page that is displayed before an order is placed
import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12

import "../components" as NeroshopComponents

Page {
    id: checkoutPage
    background: Rectangle { color: "transparent" }
    readonly property bool dark: NeroshopComponents.Style.darkTheme
    readonly property color textColor: dark ? "#f7f7fb" : "#21212b"
    readonly property color secondary: dark ? "#c7c7d5" : "#494958"
    readonly property color accent: dark ? "#c1b2f1" : NeroshopComponents.Style.neroshopPurpleColor
    readonly property color card: dark ? NeroshopComponents.Style.getColorsFromTheme()[1] : "#fafafa"
    readonly property bool escrowEnabled: User.isEscrowEnabled()
    // Named and numbered like PaymentOption
    readonly property var options: [
        { name: "Escrow", text: qsTr("Escrow with an arbiter"),
          summary: qsTr("An arbiter can help you and the seller settle a dispute.") },
        { name: "Multisig", text: qsTr("Escrow without an arbiter"),
          summary: qsTr("You and the seller must both sign for a payout or refund.") },
        { name: "Finalize", text: qsTr("Pay the seller directly"),
          summary: qsTr("The seller gets your payment before shipping.") }
    ]
    property var choice: null // see User.getPaymentChoice()
    property int option: -1
    property string result: ""
    property bool placed: false
    function load() {
        choice = User.getPaymentChoice()
        option = choice.problem ? -1 : options.findIndex(function(o) {
            return (escrowEnabled || o.name === "Finalize") && !choice.refused[o.name]
        })
    }
    onOptionChanged: riskAccepted.checked = false
    // Reads the listings from the network, so let the page appear first
    Timer { interval: 50; running: true; onTriggered: checkoutPage.load() }

    Flickable {
        id: scroll
        anchors.fill: parent
        clip: true
        contentWidth: width
        contentHeight: form.height + 40
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        function reveal(item) {
            const top = item.mapToItem(contentItem, 0, 0).y
            if (top < contentY || top + item.height > contentY + height)
                contentY = Math.max(0, Math.min(top - 16, contentHeight - height))
        }

        ColumnLayout {
            id: form
            y: 20
            width: Math.min(680, parent.width - 40)
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: 10

            Label {
                Layout.fillWidth: true
                Layout.bottomMargin: 4
                wrapMode: Text.Wrap
                color: checkoutPage.textColor
                font.pixelSize: 22
                font.bold: true
                text: checkoutPage.placed ? qsTr("Order placed.")
                    : !checkoutPage.escrowEnabled ? qsTr("Checkout")
                    : checkoutPage.choice ? qsTr("How do you want to pay?") : qsTr("Checking payment options…")
            }
            Repeater {
                model: checkoutPage.escrowEnabled && checkoutPage.choice && !checkoutPage.placed ? checkoutPage.options : []
                NeroshopComponents.RadioButton {
                    id: method
                    readonly property string refusal: checkoutPage.choice.refused[modelData.name] || ""
                    readonly property string detail: !refusal ? modelData.summary
                        : refusal === "no arbiter is configured" ? qsTr("Unavailable — %1. Add one in Settings.").arg(refusal)
                        : qsTr("Unavailable — %1").arg(refusal)
                    Layout.fillWidth: true
                    padding: 12
                    leftPadding: 16
                    hoverEnabled: true
                    enabled: !checkoutPage.choice.problem && !refusal
                    text: modelData.text
                    Accessible.name: text
                    Accessible.description: checkoutPage.choice.problem || detail
                    autoExclusive: false
                    checked: checkoutPage.option === index
                    onClicked: {
                        checkoutPage.option = index
                        checked = Qt.binding(function() { return checkoutPage.option === index })
                    }
                    onActiveFocusChanged: if (activeFocus) scroll.reveal(this)
                    color: checkoutPage.accent
                    innerColor: "transparent"
                    borderColor: checked ? checkoutPage.accent : checkoutPage.secondary
                    background: Rectangle {
                        radius: 10
                        color: !method.enabled ? "transparent" : !method.checked ? checkoutPage.card
                            : checkoutPage.dark ? NeroshopComponents.Style.neroshopPurpleShadedColor : "#f3effd"
                        border.color: !method.enabled ? NeroshopComponents.Style.getColorsFromTheme()[checkoutPage.dark ? 2 : 1]
                            : method.visualFocus ? checkoutPage.textColor : checkoutPage.accent
                        border.width: method.visualFocus ? 3 : method.checked ? 2 : (!method.enabled || method.hovered) ? 1 : 0
                    }
                    contentItem: ColumnLayout {
                        spacing: 3
                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: 30
                            font.bold: true
                            font.pixelSize: 16
                            color: enabled ? checkoutPage.textColor : checkoutPage.secondary
                            text: method.text
                            wrapMode: Text.Wrap
                        }
                        Label {
                            Layout.fillWidth: true
                            Layout.leftMargin: 30
                            font.pixelSize: 14
                            color: checkoutPage.secondary
                            textFormat: Text.PlainText // The reason can include a product name.
                            text: method.detail
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
            Label {
                visible: !checkoutPage.escrowEnabled && !!(checkoutPage.choice && checkoutPage.choice.refused.Finalize)
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: checkoutPage.textColor
                text: qsTr("Enable escrow in Settings, then sign in again.")
            }
            Label {
                // The arbiter refusal hides whether the listing accepts escrow with an arbiter, so it counts as a maybe.
                visible: !checkoutPage.escrowEnabled && !checkoutPage.placed && checkoutPage.option === 2
                    && (!checkoutPage.choice.refused.Multisig || !/^not accepted/.test(checkoutPage.choice.refused.Escrow || ""))
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: checkoutPage.textColor
                font.pixelSize: 15
                text: qsTr("Escrow is turned off, so you can only pay the seller directly. To see the escrow options, turn it on in Settings → Escrow, then sign out and in again before you order.")
            }
            Label {
                visible: !checkoutPage.placed && checkoutPage.option >= 0
                Layout.fillWidth: true
                Layout.topMargin: 4
                wrapMode: Text.Wrap
                color: checkoutPage.textColor
                font.bold: true
                font.pixelSize: 15
                text: checkoutPage.option === 2 ? qsTr("Direct payments have no escrow protection.")
                                                : qsTr("Escrow is experimental. Use test funds only.")
            }
            Label {
                visible: !checkoutPage.placed && checkoutPage.option >= 0
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: checkoutPage.textColor
                font.pixelSize: 15
                text: checkoutPage.option === 2 ? qsTr("You can’t reverse the payment. Only pay a seller you trust.")
                    : checkoutPage.option === 1 ? qsTr("If either of you disappears or refuses to sign, the money can stay locked forever.")
                    : qsTr("Any two of the three participants can move the funds. Choose an arbiter you trust.")
            }
            Label {
                visible: !checkoutPage.placed && (checkoutPage.option === 0 || checkoutPage.option === 1)
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: checkoutPage.textColor
                font.pixelSize: 14
                text: checkoutPage.option === 0
                    ? qsTr("The arbiter gets 0.5% of each fully funded order, even without a dispute. This fee and the network fee come out of the payout or refund.")
                    : qsTr("The network fee comes out of the payout or refund.")
            }
            CheckBox {
                id: riskAccepted
                Layout.fillWidth: true
                visible: !checkoutPage.placed && (checkoutPage.option === 1 || checkoutPage.option === 2)
                text: checkoutPage.option === 1 ? qsTr("I accept that the money can be locked forever") : qsTr("I trust this seller and accept the risk")
                Accessible.name: text
                spacing: 10
                leftPadding: 0
                onActiveFocusChanged: if (activeFocus) scroll.reveal(this)
                indicator: Rectangle {
                    implicitWidth: 20
                    implicitHeight: 20
                    anchors.verticalCenter: parent.verticalCenter
                    radius: 4
                    color: riskAccepted.checked ? checkoutPage.accent : checkoutPage.card
                    border.color: riskAccepted.visualFocus ? checkoutPage.textColor : checkoutPage.accent
                    border.width: riskAccepted.visualFocus ? 3 : 1
                    Text {
                        anchors.centerIn: parent
                        visible: riskAccepted.checked
                        text: "✓"
                        color: checkoutPage.dark ? "#21212b" : "white"
                        font.bold: true
                    }
                }
                contentItem: Text {
                    leftPadding: riskAccepted.indicator.width + riskAccepted.spacing
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.Wrap
                    font.pixelSize: 15
                    color: checkoutPage.textColor
                    text: riskAccepted.text
                }
            }
            Label {
                id: feedback
                visible: text.length > 0
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                color: checkoutPage.dark ? "#ffada5" : "#781d1d"
                font.bold: true
                text: checkoutPage.result || (checkoutPage.choice ? checkoutPage.choice.problem : "")
            }
            Label {
                visible: checkoutPage.placed
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: checkoutPage.textColor
                text: checkoutPage.option === 2
                    ? qsTr("Wait for the seller’s payment address in Orders. The seller may need to come online or update the app. Do not pay yet.")
                    : qsTr("Open escrow in Orders. Wait for the payment address before you pay.")
            }
            NeroshopComponents.EscrowButton {
                Layout.alignment: Qt.AlignRight
                Layout.topMargin: 4
                Layout.minimumWidth: 140
                highlighted: true
                text: qsTr("Place order")
                readonly property bool ready: checkoutPage.option >= 0 && (!riskAccepted.visible || riskAccepted.checked)
                visible: !checkoutPage.placed && (!checkoutPage.escrowEnabled || ready)
                enabled: visible && ready
                opacity: enabled ? 1 : 0.5
                onActiveFocusChanged: if (activeFocus) scroll.reveal(this)
                onClicked: {
                    const shipping_obj = {
                        name: "Jack",
                        address: "12 Robot Street",
                        apt_number: "",
                        city: "Boston",
                        state: "Massachusetts",
                        zip_code: "02115"
                    }
                    const json = JSON.stringify(shipping_obj)
                    const reason = User.createOrder(json, checkoutPage.option)
                    checkoutPage.result = reason
                    checkoutPage.placed = !reason
                    if (reason) Qt.callLater(scroll.reveal, feedback)
                    else scroll.contentY = 0
                }
            }
        }
    }
}
