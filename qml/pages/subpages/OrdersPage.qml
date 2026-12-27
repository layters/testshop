import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12

import "../../components" as NeroshopComponents

// Orders and escrow terms are written by strangers. Every Label here is plain text: with the default
// format Qt would render markup in them and load <img> from any server, past Tor.

Page {
    id: ordersPage
    background: Rectangle {
        color: "transparent"
    }
    property var orders: User.logged ? User.getOrders() : []
    property bool escrowEnabled: User.logged && User.isEscrowActive()
    property var escrows: escrowEnabled ? User.getEscrows() : []
    property string escrowMessage: ""
    property int escrowTick: 0 // bumped when the background worker reports a change

    Connections {
        target: User
        function onEscrowsChanged() {
            ordersPage.escrows = User.getEscrows()
            ordersPage.escrowTick++
            // The question on screen may no longer be true
            if (ordersPage.pendingOrder && ordersPage.stateKey(ordersPage.pendingOrder) !== ordersPage.pendingKey) {
                confirmDialog.close()
                ordersPage.escrowMessage = qsTr("The order changed while you were deciding. Check it and try again.")
            }
        }
        function onEscrowBackupReady(order_id, seed) {
            backupDialog.order = order_id
            backupText.text = seed
            backupDialog.open()
        }
    }

    property var backedUp: ({}) // orders whose escrow wallet the user backed up since this page was opened

    // The seed of the main wallet cannot bring back an escrow wallet
    Dialog {
        id: backupDialog
        property string order: ""
        anchors.centerIn: parent
        width: Math.min(parent.width - 40, 700)
        modal: true
        closePolicy: Popup.NoAutoClose
        title: qsTr("Escrow wallet backup")
        Column {
            width: parent.width
            spacing: 10
            Label {
                textFormat: Text.PlainText
                width: parent.width
                wrapMode: Text.WordWrap
                text: qsTr("Write this down and keep it secret. The seed of your main wallet does not restore this escrow wallet. If its file is lost without this backup, your share of the escrow is lost. Never put back an older copy of the file. Neroshop cannot restore a wallet from this seed yet.")
            }
            TextEdit {
                id: backupText
                width: parent.width
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.WrapAnywhere
                color: "#000000"
            }
            Row {
                spacing: 6
                Button {
                    text: qsTr("I saved it")
                    onClicked: {
                        const done = Object.assign({}, ordersPage.backedUp)
                        done[backupDialog.order] = true
                        ordersPage.backedUp = done
                        backupDialog.close()
                    }
                }
                Button {
                    text: qsTr("Cancel")
                    onClicked: backupDialog.close()
                }
            }
        }
        onClosed: backupText.text = ""
    }

    // Default control colors are unreadable on the dark themes
    property color textColor: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"

    function statusText(escrow) {
        if (escrow.state) return escrow.state
        if (escrow.stage === "offered") return escrow.role === "buyer"
            ? qsTr("Offer sent, waiting for the seller. Do not pay yet.")
            : canAccept(escrow) ? qsTr("You have an escrow offer. Accept or decline it.")
                : qsTr("This offer cannot be accepted with the current settings. You can still decline it.")
        if (escrow.stage === "waiting") return qsTr("Accepted, waiting for the other participants. Do not pay yet.")
        if (escrow.stage === "declined") return qsTr("The offer was declined. Do not pay.")
        return escrow.stage === "active" ? qsTr("Starting escrow. Do not pay yet.") : qsTr("Escrow status unavailable.")
    }

    function refresh() {
        orders = User.getOrders()
        escrows = escrowEnabled ? User.getEscrows() : []
    }
    function run(reason) {
        escrowMessage = reason
        escrows = escrowEnabled ? User.getEscrows() : [] // the orders did not change, reading them blocks on the network
    }

    function canAccept(escrow) {
        return User.isEscrowEnabled() && !!escrow.actions && escrow.actions.indexOf("accept") >= 0
    }
    // Decisions depend on the live attempt and balance as well as the phase.
    function allowed(escrow, action) {
        return !!escrow.phase && !!escrow.actions && escrow.actions.indexOf(action) >= 0
    }
    // Paying is offered only after the wallet was backed up
    function addressShown(escrow) {
        return escrow.address.length > 0 && !escrow.alarm && backedUp[escrow.order_id] === true
    }

    // Actions that move money or cannot be undone ask first
    property var pendingAction: null
    property string pendingOrder: ""
    property string pendingKey: ""
    function stateKey(order_id) {
        const found = escrows.filter(function(e) { return e.order_id === order_id })
        return found.length ? JSON.stringify([found[0].stage, found[0].phase, found[0].alarm, found[0].needs_confirmation, found[0].finished]) : ""
    }
    // Built here and not in the delegate: a list rebuild destroys the delegate while the
    // question is still open, and a function made there would do nothing
    function action(method, order_id, buyerWins) {
        return function() {
            run(buyerWins === undefined ? User[method](order_id) : User[method](order_id, buyerWins))
        }
    }
    function confirm(question, action, order_id) {
        pendingAction = action
        pendingOrder = order_id
        pendingKey = stateKey(order_id)
        confirmText.text = question
        confirmDialog.open()
    }
    function describe(escrow) {
        return "\n\n" + qsTr("Order %1, %2 XMR, %3").arg(escrow.title).arg(escrow.amount).arg(escrow.mode)
            + (escrow.arbiter_id ? "\n" + money(escrow) : "")
    }
    // Who gets how much. The numbers come from the code that builds and checks the payout
    function money(escrow) {
        return qsTr("With the exact deposit, the seller receives %1 XMR on release or the buyer receives %2 XMR on refund.").arg(escrow.release_amount).arg(escrow.refund_amount) + " "
            + (escrow.arbiter_fee_always ? qsTr("The arbiter receives %1 XMR even without a dispute.").arg(escrow.arbiter_fee)
                : qsTr("After a ruling the winner receives %1 XMR and the arbiter %2 XMR.").arg(escrow.ruling_amount).arg(escrow.arbiter_fee)) + " "
            + qsTr("Short deposits pay no arbiter fee. Excess may stay locked. The network fee reduces the buyer's or seller's payout.")
    }

    Dialog {
        id: confirmDialog
        modal: true
        anchors.centerIn: parent
        width: Math.min(480, ordersPage.width - 40)
        title: qsTr("Please confirm")
        onClosed: {
            ordersPage.pendingAction = null
            ordersPage.pendingOrder = ""
        }
        Label {
            textFormat: Text.PlainText
            id: confirmText
            width: parent.width
            wrapMode: Text.Wrap
        }
        footer: DialogButtonBox {
            Button {
                text: qsTr("Go back")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
            Button {
                text: qsTr("Yes, do it")
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            }
            onAccepted: {
                const action = ordersPage.pendingAction
                confirmDialog.close()
                if (action) action()
            }
            onRejected: confirmDialog.close()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 20
        spacing: 10

        Button {
            text: qsTr("Refresh")
            onClicked: ordersPage.refresh()
        }
        Label {
            textFormat: Text.PlainText
            visible: ordersPage.escrowMessage.length > 0
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: ordersPage.escrowMessage
            color: "#e05050"
        }
        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: !ordersPage.escrowEnabled
            Layout.preferredHeight: Math.min(contentHeight, ordersPage.height * 0.3)
            clip: true
            spacing: 8
            model: ordersPage.orders
            delegate: Column {
                width: ListView.view.width
                Label {
                    textFormat: Text.PlainText
                    width: parent.width
                    wrapMode: Text.Wrap
                    color: ordersPage.textColor
                    text: (modelData.role === "seller" ? qsTr("Sale") : qsTr("Purchase")) + "  " + modelData.id
                    font.bold: true
                }
                Label {
                    textFormat: Text.PlainText
                    width: parent.width
                    wrapMode: Text.Wrap
                    color: ordersPage.textColor
                    text: modelData.total + " XMR  |  " + modelData.payment_option + "  |  " + modelData.status + "  |  " + modelData.created_at
                        + (modelData.signed ? "" : qsTr("  |  unsigned (old format)"))
                }
                TextEdit {
                    width: parent.width
                    wrapMode: TextEdit.Wrap
                    visible: !!modelData.shipping_address
                    readOnly: true
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    color: ordersPage.textColor
                    text: modelData.shipping_address || ""
                }
                // Direct payment ("Finalize"): no escrow, and neroshop does not follow the payment
                Label {
                    textFormat: Text.PlainText
                    width: parent.width
                    wrapMode: Text.Wrap
                    visible: !!modelData.pay_amount
                    color: ordersPage.textColor
                    text: !visible ? "" : modelData.role === "buyer"
                        ? qsTr("Direct payment without any protection. Send exactly %1 XMR, once, to the seller's address. neroshop does not track this payment and cannot tell whether the seller has the order yet, so ask the seller before you pay:").arg(modelData.pay_amount)
                        : qsTr("Direct payment. The buyer sends %1 XMR to your main address. neroshop does not track this payment, so check your wallet before you ship.").arg(modelData.pay_amount)
                }
                TextEdit {
                    width: parent.width
                    wrapMode: TextEdit.WrapAnywhere
                    visible: !!modelData.pay_address
                    readOnly: true
                    selectByMouse: true
                    textFormat: TextEdit.PlainText
                    color: ordersPage.textColor
                    text: modelData.pay_address || ""
                }
                Label {
                    textFormat: Text.PlainText
                    width: parent.width
                    wrapMode: Text.Wrap
                    visible: text.length > 0
                    color: "#e05050"
                    text: ordersPage.escrowTick >= 0 && ordersPage.escrowEnabled ? User.escrowError(modelData.id) : ""
                }
                Button {
                    property bool busy: ordersPage.escrowTick >= 0 && ordersPage.escrowEnabled && User.isEscrowPending(modelData.id)
                    enabled: !busy
                    visible: ordersPage.escrowEnabled && User.isEscrowEnabled() && modelData.role === "buyer" && modelData.signed
                        && (modelData.payment_option === "Escrow" || modelData.payment_option === "Multisig")
                        && !ordersPage.escrows.some(function(e) { return e.order_id === modelData.id })
                    text: busy ? qsTr("Processing...") : qsTr("Open escrow (experimental)")
                    onClicked: {
                        const id = modelData.id
                        const open = ordersPage.action("escrowOpen", id)
                        if (modelData.payment_option === "Multisig")
                            ordersPage.confirm(qsTr("2-of-2 has no arbiter. If either side disappears or refuses to sign, the money stays locked forever. Open this escrow?"), open, id)
                        else open()
                    }
                }
            }
        }

        Label {
            textFormat: Text.PlainText
            visible: ordersPage.escrowEnabled
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: ordersPage.textColor
            font.bold: true
            text: qsTr("Escrow is experimental, do not use it with real funds. With 2-of-2, if either side disappears the funds stay locked forever.")
        }
        ListView {
            visible: ordersPage.escrowEnabled
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 8
            model: ordersPage.escrows
            delegate: Column {
                width: ListView.view.width
                Label {
                    textFormat: Text.PlainText
                    width: parent.width
                    wrapMode: Text.Wrap
                    color: ordersPage.textColor
                    text: modelData.title + "  |  " + modelData.mode + "  |  " + modelData.role + "  |  " + modelData.amount + " XMR"
                        + (modelData.arbiter_id ? qsTr("  |  agreed arbiter fee %1 XMR, arbiter %2").arg(modelData.arbiter_fee).arg(modelData.arbiter_id.substring(0, 8)) : "")
                }
                Label {
                    textFormat: Text.PlainText
                    width: parent.width
                    wrapMode: Text.Wrap
                    visible: !!modelData.arbiter_id && !modelData.finished
                    color: ordersPage.textColor
                    text: visible ? ordersPage.money(modelData) : ""
                }
                Label {
                    textFormat: Text.PlainText
                    width: parent.width
                    wrapMode: Text.Wrap
                    color: ordersPage.textColor
                    text: ordersPage.statusText(modelData) + (modelData.pending ? "  |  " + qsTr("Processing...") : "")
                }
                Label {
                    textFormat: Text.PlainText
                    visible: ordersPage.addressShown(modelData)
                    width: parent.width
                    wrapMode: Text.Wrap
                    color: ordersPage.textColor
                    text: {
                        if (modelData.role !== "buyer") return qsTr("Escrow address:")
                        if (modelData.phase === "awaiting_deposit")
                            return qsTr("Send exactly %1 XMR to this escrow address only once.").arg(modelData.amount)
                        if (modelData.phase === "partly_funded")
                            return qsTr("Less than %1 XMR has arrived. Check your wallet first. Send only the missing part to this escrow address.").arg(modelData.amount)
                        return qsTr("Escrow address. Do not send more money to it.")
                    }
                }
                TextEdit {
                    width: parent.width
                    wrapMode: TextEdit.WrapAnywhere
                    visible: ordersPage.addressShown(modelData)
                    readOnly: true
                    selectByMouse: true
                    color: ordersPage.textColor
                    text: modelData.address
                }
                Label {
                    textFormat: Text.PlainText
                    visible: text.length > 0
                    width: parent.width
                    wrapMode: Text.Wrap
                    color: "#e05050"
                    text: modelData.alarm ? qsTr("ALARM, do not pay or sign: ") + modelData.alarm
                        : [modelData.notice, modelData.error].filter(Boolean).join("; ")
                }
                Flow {
                    width: parent.width
                    spacing: 6
                    enabled: !modelData.pending
                    visible: !modelData.finished
                    Button {
                        visible: modelData.stage === "active" && !modelData.alarm
                            && ["", "new", "key_exchange", "address_check"].indexOf(modelData.phase) < 0
                        text: modelData.address.length > 0 && !ordersPage.addressShown(modelData)
                            ? qsTr("Back up to see the address") : qsTr("Back up escrow wallet")
                        onClicked: ordersPage.run(User.escrowBackup(modelData.order_id))
                    }
                    Button {
                        visible: modelData.stage === "offered" && modelData.role !== "buyer" && ordersPage.canAccept(modelData)
                        text: qsTr("Accept")
                        onClicked: {
                            const id = modelData.order_id
                            const accept = ordersPage.action("escrowAccept", id)
                            if (modelData.mode === "2-of-2")
                                ordersPage.confirm(qsTr("2-of-2 has no arbiter. If either side disappears or refuses to sign, the money stays locked forever. Accept?") + ordersPage.describe(modelData), accept, id)
                            else accept()
                        }
                    }
                    Button {
                        visible: modelData.stage === "offered" && modelData.role !== "buyer"
                        text: qsTr("Decline")
                        onClicked: {
                            const id = modelData.order_id
                            ordersPage.confirm(qsTr("Decline this escrow offer?") + ordersPage.describe(modelData),
                                ordersPage.action("escrowDecline", id), id)
                        }
                    }
                    Button {
                        visible: modelData.stage === "active" && modelData.role === "buyer" && !modelData.alarm
                        text: qsTr("Approve release")
                        enabled: ordersPage.allowed(modelData, "release")
                        onClicked: {
                            const id = modelData.order_id
                            ordersPage.confirm(qsTr("Release the money to the seller? Only do this after the order has arrived. The network fee is taken from the payout. It cannot be undone.") + ordersPage.describe(modelData),
                                ordersPage.action("escrowApproveRelease", id), id)
                        }
                    }
                    Button {
                        visible: modelData.stage === "active" && modelData.role === "seller" && !modelData.alarm
                        text: qsTr("Request refund")
                        enabled: ordersPage.allowed(modelData, "refund")
                        onClicked: {
                            const id = modelData.order_id
                            ordersPage.confirm(qsTr("Send the money back to the buyer? The network fee is taken from the refund. It cannot be undone. Do not ship afterwards.") + ordersPage.describe(modelData),
                                ordersPage.action("escrowRequestRefund", id), id)
                        }
                    }
                    Button {
                        visible: modelData.stage === "active" && modelData.mode === "2-of-3" && modelData.role !== "arbiter" && !modelData.alarm
                        text: qsTr("Open dispute")
                        enabled: ordersPage.allowed(modelData, "dispute")
                        onClicked: {
                            const id = modelData.order_id
                            ordersPage.confirm(qsTr("Open a dispute? The arbiter decides who gets the money. A dispute cannot be withdrawn.") + ordersPage.describe(modelData),
                                ordersPage.action("escrowOpenDispute", id), id)
                        }
                    }
                    Button {
                        visible: modelData.stage === "active" && modelData.role === "arbiter" && !modelData.alarm
                        text: qsTr("Rule for buyer")
                        enabled: ordersPage.allowed(modelData, "rule_buyer")
                        onClicked: {
                            const id = modelData.order_id
                            ordersPage.confirm(qsTr("Rule for the BUYER, so the money goes back to the buyer? It cannot be undone.") + ordersPage.describe(modelData),
                                ordersPage.action("escrowRuleDispute", id, true), id)
                        }
                    }
                    Button {
                        visible: modelData.stage === "active" && modelData.role === "arbiter" && !modelData.alarm
                        text: qsTr("Rule for seller")
                        enabled: ordersPage.allowed(modelData, "rule_seller")
                        onClicked: {
                            const id = modelData.order_id
                            ordersPage.confirm(qsTr("Rule for the SELLER, so the money is paid to the seller? It cannot be undone.") + ordersPage.describe(modelData),
                                ordersPage.action("escrowRuleDispute", id, false), id)
                        }
                    }
                    Button {
                        visible: modelData.needs_confirmation
                        text: qsTr("Confirm")
                        onClicked: {
                            const id = modelData.order_id
                            ordersPage.confirm(modelData.state + "\n\n" + qsTr("This cannot be undone.") + ordersPage.describe(modelData),
                                ordersPage.action("escrowConfirmRuling", id), id)
                        }
                    }
                    Button {
                        visible: modelData.stage === "active" && !modelData.alarm
                        enabled: ordersPage.allowed(modelData, "cancel")
                        text: qsTr("Cancel pending payout")
                        onClicked: {
                            const id = modelData.order_id
                            ordersPage.confirm(qsTr("Cancel the pending payout? A payout that you already signed can still be completed by the other side.") + ordersPage.describe(modelData),
                                ordersPage.action("escrowCancelAttempt", id), id)
                        }
                    }
                }
            }
        }
    }
}
