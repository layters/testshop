import QtQuick 2.12
import QtQuick.Window 2.12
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
    property bool ordersFailed: User.logged && User.ordersFailed()
    property bool escrowEnabled: User.logged && User.isEscrowActive()
    property var escrows: escrowEnabled ? User.getEscrows() : []
    property string escrowMessage: ""
    onEscrowMessageChanged: if (escrowMessage) Qt.callLater(cardList.positionViewAtBeginning)

    property var backedUp: ({})
    property string backupRequest: ""
    Connections {
        target: User
        function onEscrowsChanged() {
            ordersPage.ordersFailed = User.ordersFailed()
            ordersPage.orders = User.getOrders()
            ordersPage.escrows = ordersPage.escrowEnabled ? User.getEscrows() : []
            if (ordersPage.pendingOrder) ordersPage.currentDecision()
            if (backupDialog.visible && !ordersPage.canBackUp(backupDialog.order)) backupDialog.close()
        }
        function onEscrowBackupReady(order_id, seed) {
            // Covered pages stay alive in the StackView and hear this too. Show the seed only
            // on the page that asked for it, and only while the user is still looking at it.
            if (order_id !== ordersPage.backupRequest) return
            ordersPage.backupRequest = ""
            if (!ordersPage.visible || !ordersPage.canBackUp(order_id)) return
            backupDialog.order = order_id
            backupText.text = seed
            backupDialog.open()
        }
    }

    readonly property bool dark: NeroshopComponents.Style.darkTheme
    readonly property color textColor: dark ? "#f7f7fb" : "#21212b"
    readonly property color subColor: dark ? "#c7c7d5" : "#494958"
    readonly property color warnColor: dark ? "#ffada5" : "#781d1d"
    readonly property color accentColor: dark ? "#c1b2f1" : NeroshopComponents.Style.neroshopPurpleColor
    readonly property color cardColor: dark ? NeroshopComponents.Style.getColorsFromTheme()[1] : "#fafafa"
    readonly property color lineColor: dark ? NeroshopComponents.Style.getColorsFromTheme()[2] : "#ccc9d5"

    // The seller's reference includes the buyer. An arbiter need not have an order at all.
    readonly property var cards: {
        if (ordersFailed) return []
        const byRef = Object.create(null)
        const result = []
        for (const order of orders) {
            const ref = order.role === "buyer" ? order.id : order.id + "@" + order.customer_id
            const card = { order: order, escrow: null, ref: ref, role: order.role }
            if (order.payment_option !== "Finalize") byRef[order.role + ":" + ref] = card
            result.push(card)
        }
        for (const e of escrows) {
            const match = byRef[e.role + ":" + e.order_id]
            if (match) match.escrow = e
            else result.push({ order: null, escrow: e, ref: e.order_id, role: e.role })
        }
        return result
    }

    function refresh(retryEscrow) {
        if (retryEscrow) User.refreshEscrows()
        ordersFailed = User.ordersFailed()
        orders = User.getOrders()
        run("")
    }
    function run(reason) {
        escrowMessage = reason
        escrows = escrowEnabled ? User.getEscrows() : []
    }
    function amount(value) {
        // Keep all nonzero digits, even for amounts that don't fit in a double.
        return value.indexOf(".") < 0 ? value : value.replace(/0+$/, "").replace(/\.$/, "")
    }
    function thirdStep(e) {
        if (e && (e.phase === "disputed" || e.phase === "ruling" || e.hint === "ruling")) return qsTr("Dispute")
        if (e && e.phase === "refunding") return qsTr("Refund")
        if (e && (e.phase === "broadcasting" || (e.phase === "settled" && !e.finished))) return qsTr("Payout")
        return qsTr("Receive")
    }
    function step(c) {
        const e = c.escrow
        if (!e || !e.phase || ["new", "key_exchange", "address_check", "halted"].indexOf(e.phase) >= 0) return 0
        if (["awaiting_deposit", "partly_funded", "deposit_missing"].indexOf(e.phase) >= 0) return 1
        return e.finished && e.phase === "settled" ? 3 : 2
    }
    function addressShown(e) {
        return !!e.address && !e.alarm && !e.finished && backedUp[e.order_id] === true
    }
    function canBackUp(ref) {
        return escrows.some(function(e) {
            return e.order_id === ref && e.stage === "active" && !e.finished && !e.alarm
        })
    }
    function canAccept(e) {
        return User.isEscrowEnabled() && !!e.actions && e.actions.indexOf("accept") >= 0
    }
    function busy(c) {
        return c.escrow ? c.escrow.pending : escrowEnabled && c.role === "buyer" && User.isEscrowPending(c.ref)
    }
    function canShip(e) {
        return !!e && e.role === "seller" && e.hint === "ship"
    }
    function headline(c) {
        const e = c.escrow
        const o = c.order
        if (e && e.alarm) return qsTr("Do not pay or sign anything.")
        if (busy(c)) return qsTr("Processing your request…")
        if (!e) {
            if (o.payment_option === "Finalize") {
                if (!o.signed || o.direct === "legacy")
                    return c.role === "buyer" ? qsTr("You may have already paid. Do not pay again. Ask the seller.")
                                              : qsTr("Older order. Check your wallet and ask the buyer before shipping.")
                if (o.direct === "conflict") return c.role === "buyer"
                    ? qsTr("Conflicting addresses. Do not pay. Check with the seller.")
                    : qsTr("Conflicting orders. Check with the buyer before shipping.")
                if (o.unconfirmed) return qsTr("Not confirmed as sent. Do not pay.")
                if (c.role === "buyer") {
                    if (o.direct === "sent") return qsTr("Payment sent. Don't pay again.")
                    if (o.direct === "pending") return qsTr("Paid in full. Waiting for confirmation or unlock.")
                    if (o.direct === "paid") return qsTr("Paid in full.")
                    if (!payable(o)) return qsTr("Wait for the seller’s payment address. Do not pay yet.")
                    if (o.direct === "partial") return qsTr("Received %1 XMR. %2 XMR left.").arg(amount(o.received)).arg(amount(o.pay_amount))
                    if (o.direct === "sent-partial") return qsTr("Sent %1 XMR. %2 XMR left.").arg(amount(o.received)).arg(amount(o.pay_amount))
                    return qsTr("Check with the seller before you pay.")
                }
                if (o.direct === "node") return qsTr("The wallet’s node is still syncing. New addresses are paused. Do not ship yet.")
                if (o.direct === "missing") return qsTr("Cannot restore the saved payment addresses. Check the wallet and database backups. Do not ship.")
                if (o.direct === "limit") return qsTr("Too many unpaid addresses. No address sent.")
                if (o.direct === "reserved") return qsTr("The remaining addresses are reserved for other buyers. No address sent.")
                if (o.direct === "history") return qsTr("Cannot read payment history. No address sent. Check wallet sync.")
                if (o.direct === "key") return qsTr("Waiting for the buyer’s signed key. No address sent.")
                if (o.direct === "unpaid") return qsTr("No payment received.")
                if (o.direct === "partial") return qsTr("Partial payment received.")
                if (o.direct === "pending") return qsTr("Full amount received. Waiting for confirmation or unlock.")
                if (o.direct === "paid" && o.locked) return qsTr("The order amount is unlocked. Another payment is pending.")
                if (o.direct === "paid") return qsTr("Paid in full and unlocked.")
                return qsTr("Waiting for the wallet and its node to connect and sync. Do not ship yet.")
            }
            if (!o.signed) return qsTr("This older order is unsigned.")
            // Without it the seller never sees the offer, so don't tell them to wait for one.
            if (!escrowEnabled || !User.isEscrowEnabled()) return qsTr("Enable escrow in Settings, then sign in again.")
            return c.role === "seller" ? qsTr("Wait for the buyer to open escrow.") : qsTr("Open escrow to get started.")
        }
        if (e.stage === "offered") {
            if (e.role === "buyer") return qsTr("Wait for the seller to accept. Do not pay yet.")
            return canAccept(e) ? qsTr("Accept or decline this escrow offer.")
                : qsTr("You can decline this offer. Your settings prevent acceptance.")
        }
        if (e.stage === "waiting") return qsTr("Wait for everyone to accept. Do not pay yet.")
        if (e.stage === "declined") return qsTr("The offer was declined. Do not pay.")
        if (e.address && e.role === "buyer" && !e.finished) {
            if (e.phase === "deposit_missing") return qsTr("The deposit is missing. Don’t pay again.")
            if (e.phase === "partly_funded") return qsTr("Check your wallet. The deposit is short.")
            if (e.phase === "awaiting_deposit") return addressShown(e)
                ? qsTr("Send exactly %1 XMR once.").arg(amount(e.amount))
                : qsTr("Back up the escrow wallet before you pay.")
        }
        // The worker may say not to ship or pay even in the funded or awaiting_deposit phases.
        if (e.needs_confirmation) return qsTr("Review the payout before you confirm.")
        if (e.error) return qsTr("Check the escrow wallet before you continue.")
        if (e.phase === "funded" && e.role === "buyer" && e.hint === "release")
            return qsTr("Release payment only after your order arrives.")
        if (e.phase === "funded" && canShip(e))
            return qsTr("Payment is in escrow. You can ship the order.")
        if (e.phase === "refunding") return e.role === "seller"
            ? qsTr("A refund is in progress. Do not ship.") : qsTr("Wait for the refund to finish.")
        return e.state || qsTr("Waiting for escrow to start. Do not pay yet.")
    }
    function payable(o) {
        return o.role === "buyer" && o.signed && !o.unconfirmed && ["ready", "partial", "sent-partial"].indexOf(o.direct) >= 0
            && !!o.pay_amount && !!o.pay_address && o.pay_address !== o.seller_id
    }
    function note(c) {
        const e = c.escrow
        const o = c.order
        if (!e) {
            if (o.unconfirmed) return qsTr("Ask the seller if they have this order. Do not order it again yet.")
            if (payable(o)) return qsTr("Send exactly %1 XMR once. There is no escrow protection.").arg(amount(o.pay_amount))
            if (c.role === "buyer" && o.direct === "waiting")
                return qsTr("Ask the seller to come online or update the app. Too many unpaid orders can delay replies. If your signed key is missing, restore your account keys and sign in again.")
            if (c.role === "seller" && o.direct === "limit")
                return qsTr("New addresses will be available after a payment confirms on a newer address.")
            if (c.role === "seller" && o.direct === "reserved")
                return qsTr("This buyer already has an unpaid order. Wait for a payment to confirm.")
            if (c.role === "seller" && o.direct === "key")
                return qsTr("Ask the buyer to check their account keys and sign in again.")
            if (c.role === "seller" && o.received && ["partial", "pending", "paid"].indexOf(o.direct) >= 0)
                return (o.locked ? qsTr("%1 XMR unlocked.").arg(amount(o.unlocked))
                                 : qsTr("Received %1 XMR.").arg(amount(o.received)))
                    + (o.extra ? " " + qsTr("Overpaid by %1 XMR.").arg(amount(o.extra)) : "")
                    + (o.locked ? "\n" + qsTr("%1 XMR unconfirmed or locked. Do not refund until confirmed and unlocked.").arg(amount(o.locked)) : "")
            if (o.payment_option === "Multisig") return qsTr("Both people must sign. If either stops responding, the funds can stay locked forever.")
            return ""
        }
        if (e.alarm) return e.alarm
        if (e.needs_confirmation || e.pending || e.error || e.phase === "refunding") return e.state
        if (e.role === "buyer" && addressShown(e)) {
            if (e.phase === "partly_funded") return qsTr("Send only the missing part. Never repeat the full payment.")
            if (e.phase !== "awaiting_deposit") return e.state
        }
        return ""
    }
    function warning(c) {
        const e = c.escrow
        if (!e) return escrowEnabled && c.role === "buyer" ? User.escrowError(c.ref) : ""
        const notices = e.notice ? e.notice.split("; ") : []
        return [e.error].concat(notices).filter(Boolean).join("\n")
    }
    function details(c) {
        const e = c.escrow
        const o = c.order
        const lines = [qsTr("Order %1").arg(o ? o.id : e.title)]
        if (o) lines.push(o.created_at + (e ? "" : "  ·  " + o.status))
        if (o && c.role === "buyer" && o.payment_address)
            lines.push(qsTr("Payment address: %1").arg(o.payment_address))
        if (o && c.role === "seller") lines.push(qsTr("Buyer %1").arg(o.customer_id))
        if (e && e.arbiter_id) {
            lines.push(qsTr("Arbiter %1").arg(e.arbiter_id))
            lines.push(qsTr("With the exact deposit, the seller receives %1 XMR on release. The buyer receives %2 XMR on refund.")
                       .arg(amount(e.release_amount)).arg(amount(e.refund_amount)))
            lines.push(e.arbiter_fee_always
                ? qsTr("The arbiter receives %1 XMR even without a dispute.").arg(amount(e.arbiter_fee))
                : qsTr("After a ruling, the winner receives %1 XMR and the arbiter receives %2 XMR.").arg(amount(e.ruling_amount)).arg(amount(e.arbiter_fee)))
            lines.push(qsTr("Short deposits pay no arbiter fee."))
        }
        if (e) {
            lines.push(qsTr("The network fee reduces the payout or refund."))
            lines.push(qsTr("At payout, the buyer gets back any unlocked extra of 0.001 XMR or more. Smaller amounts and late payments can be lost."))
        }
        return lines
    }

    function actions(c) {
        const e = c.escrow
        const list = []
        function add(verb, text, primary) {
            list.push({ verb: verb, text: text, primary: !!primary })
        }
        if (busy(c)) return list
        if (!e) {
            if (escrowEnabled && User.isEscrowEnabled() && c.role === "buyer" && c.order.signed
                    && ["Escrow", "Multisig"].indexOf(c.order.payment_option) >= 0)
                add("open", qsTr("Open escrow (experimental)"), true)
            if (c.order.unconfirmed) add("has_order", qsTr("Seller has the order"))
            return list
        }
        if (e.finished || e.alarm) return list
        if (e.stage === "offered" && e.role !== "buyer") {
            if (canAccept(e)) add("accept", qsTr("Accept"), true)
            add("decline", qsTr("Decline"))
        }
        if (e.stage !== "active" || !e.phase) return list
        // Only offer actions the worker allows for this attempt and balance.
        const allowed = e.actions || []
        if (e.needs_confirmation) add("confirm", qsTr("Confirm"), true)
        if (e.role === "buyer" && allowed.indexOf("release") >= 0)
            add("release", qsTr("Approve release"), !e.needs_confirmation)
        if (e.role === "seller" && allowed.indexOf("refund") >= 0) add("refund", qsTr("Refund buyer"))
        if (e.mode === "2-of-3" && e.role !== "arbiter" && allowed.indexOf("dispute") >= 0)
            add("dispute", qsTr("Open dispute"))
        if (e.role === "arbiter") {
            if (allowed.indexOf("rule_buyer") >= 0) add("rule_buyer", qsTr("Rule for buyer"))
            if (allowed.indexOf("rule_seller") >= 0) add("rule_seller", qsTr("Rule for seller"))
        }
        if (allowed.indexOf("cancel") >= 0) add("cancel", qsTr("Cancel pending payout"))
        if (["new", "key_exchange", "address_check"].indexOf(e.phase) < 0) {
            const hidden = e.address && !addressShown(e)
            add("backup", hidden ? qsTr("Back up to see the address") : qsTr("Back up"),
                hidden && e.phase === "awaiting_deposit" && !list.length)
        }
        return list
    }

    // Store the decision here. A snapshot can replace the delegate while the dialog is open.
    property string pendingAction: ""
    property string pendingOrder: ""
    property string pendingKey: ""
    function stateKey(ref) {
        const e = escrows.find(function(row) { return row.order_id === ref })
        if (!e) return ""
        return JSON.stringify([e.stage, e.phase, e.state, e.alarm, e.needs_confirmation, e.finished, e.pending,
                               e.actions, e.role, e.mode, e.amount, e.release_amount, e.refund_amount,
                               e.ruling_amount, e.arbiter_fee, e.arbiter_id, e.arbiter_fee_always, e.address])
    }
    function currentDecision() {
        if (pendingKey === stateKey(pendingOrder)) return true
        confirmDialog.close()
        escrowMessage = qsTr("The order changed while you were deciding. Check it and try again.")
        return false
    }
    function perform(c, verb) {
        if (verb === "backup") {
            const reason = User.escrowBackup(c.ref)
            backupRequest = reason ? "" : c.ref
            return run(reason)
        }
        pendingAction = verb
        pendingOrder = c.ref
        pendingKey = stateKey(c.ref)
        confirmText.text = question(c.escrow || c.order, verb)
        confirmDialog.open()
    }
    function acceptPending() {
        if (!pendingAction || !currentDecision()) return
        const verb = pendingAction
        const ref = pendingOrder
        confirmDialog.close()
        switch (verb) {
        case "has_order":
            if (!User.confirmOrder(ref)) return run(qsTr("Couldn’t save that. Try again."))
            return refresh()
        case "open": return run(User.escrowOpen(ref))
        case "accept": return run(User.escrowAccept(ref))
        case "decline": return run(User.escrowDecline(ref))
        case "release": return run(User.escrowApproveRelease(ref))
        case "refund": return run(User.escrowRequestRefund(ref))
        case "dispute": return run(User.escrowOpenDispute(ref))
        case "rule_buyer": return run(User.escrowRuleDispute(ref, true))
        case "rule_seller": return run(User.escrowRuleDispute(ref, false))
        case "confirm": return run(User.escrowConfirmRuling(ref))
        case "cancel": return run(User.escrowCancelAttempt(ref))
        }
    }

    // The seed of the main wallet cannot bring back an escrow wallet.
    Dialog {
        id: backupDialog
        property string order: ""
        anchors.centerIn: parent
        width: Math.min(parent.width - 40, 640)
        padding: 20
        modal: true
        focus: true
        closePolicy: Popup.NoAutoClose
        background: Rectangle {
            radius: 15
            color: ordersPage.cardColor
            border.color: ordersPage.lineColor
        }
        contentItem: Column {
            spacing: 14
            Label {
                textFormat: Text.PlainText
                text: qsTr("Back up this escrow wallet")
                font.pixelSize: 18
                font.bold: true
                color: ordersPage.textColor
            }
            Flickable {
                id: backupView
                width: parent.width
                height: Math.min(contentHeight, ordersPage.height - 180)
                contentWidth: width
                contentHeight: backupBody.height
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { }
                Column {
                    id: backupBody
                    width: parent.width - 12
                    spacing: 12
                    Label {
                        width: parent.width
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        text: qsTr("Write down the restore height and seed. Keep them secret. Your main wallet seed won’t work here. If you lose the wallet file without a backup, you lose your share.")
                        color: ordersPage.textColor
                    }
                    Label {
                        width: parent.width
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        text: qsTr("Never restore an older wallet file. Neroshop can’t restore this wallet from the seed yet.")
                        color: ordersPage.warnColor
                    }
                    TextEdit {
                        id: backupText
                        width: parent.width
                        readOnly: true
                        selectByMouse: true
                        activeFocusOnTab: true
                        Accessible.name: qsTr("Escrow restore height and seed")
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.WrapAnywhere
                        font.family: NeroshopComponents.Style.fontFiraCodeRegular.name || (Qt.platform.os === "osx" ? "Menlo" : "monospace")
                        font.pixelSize: 13
                        padding: 10
                        Rectangle {
                            anchors.fill: parent
                            z: -1
                            radius: 8
                            border.color: ordersPage.lineColor
                            color: "transparent"
                        }
                        color: ordersPage.textColor
                        onCursorRectangleChanged: {
                            if (!activeFocus) return
                            const top = y + cursorRectangle.y
                            if (top < backupView.contentY) backupView.contentY = top
                            else if (top + cursorRectangle.height > backupView.contentY + backupView.height)
                                backupView.contentY = top + cursorRectangle.height - backupView.height
                        }
                    }
                }
            }
            Row {
                anchors.right: parent.right
                spacing: 10
                NeroshopComponents.EscrowButton {
                    id: backupCancel
                    text: qsTr("Cancel")
                    onClicked: backupDialog.close()
                }
                NeroshopComponents.EscrowButton {
                    text: qsTr("I saved it")
                    highlighted: true
                    onClicked: {
                        const done = Object.assign({}, ordersPage.backedUp)
                        done[backupDialog.order] = true
                        ordersPage.backedUp = done
                        backupDialog.close()
                    }
                }
            }
        }
        onOpened: {
            backupView.contentY = 0
            backupCancel.forceActiveFocus(Qt.TabFocusReason)
        }
        onClosed: backupText.text = ""
    }

    // getEscrows() gives payout estimates for an exact deposit, before the network fee.
    function question(e, verb) {
        switch (verb) {
        case "has_order":
            return qsTr("Did the seller tell you they have this order? Pay only if they did.")
        case "open":
        case "accept":
            const prompt = verb === "open" ? qsTr("Open escrow for %1 XMR?") : qsTr("Accept escrow for %1 XMR?")
            const warning = e.mode === "2-of-2" || e.payment_option === "Multisig"
                ? qsTr("There’s no arbiter. Both sides must sign. If either person disappears or refuses, the money stays locked forever.")
                : qsTr("Any two participants can move the funds. Continue only if you trust the arbiter.")
            return prompt.arg(amount(e.amount || e.total)) + " " + warning
        case "decline":
            return qsTr("Decline this offer? You won’t be able to accept it later.")
        case "release":
            return qsTr("Release %1 XMR to the seller, minus the network fee? Wait until your order arrives. You can’t undo this.").arg(amount(e.release_amount))
        case "refund":
            return qsTr("Refund the buyer? You can’t undo this. Don’t ship afterwards.") + "\n\n"
                + (e.phase === "partly_funded" ? qsTr("The buyer gets the partial deposit minus the network fee.")
                    : qsTr("With an exact deposit, the buyer gets %1 XMR minus the network fee.").arg(amount(e.refund_amount)))
        case "dispute":
            return qsTr("Open a dispute? The arbiter decides who gets the money. You can’t withdraw the dispute.")
        case "rule_buyer":
        case "rule_seller":
            return (verb === "rule_buyer" ? qsTr("Rule for the buyer? You can’t undo this.") : qsTr("Rule for the seller? You can’t undo this."))
                + "\n\n" + qsTr("With an exact deposit, the winner gets %1 XMR minus the network fee. The arbiter gets %2 XMR.").arg(amount(e.ruling_amount)).arg(amount(e.arbiter_fee))
        case "confirm":
            // Only the session can describe a late deposit or a ruling made elsewhere.
            return e.state + "\n\n" + (e.phase === "ruling" ? qsTr("For a full deposit, the arbiter fee is %1 XMR. ").arg(amount(e.arbiter_fee)) : "")
                + qsTr("You can’t undo this.")
        case "cancel":
            if (e.phase === "broadcasting")
                return qsTr("Cancel and ask for a new payout with the current fee? The original transaction could still go through.")
            return qsTr("Cancel this payout attempt? If you already signed it, the other side can still complete it.")
        }
    }

    Dialog {
        id: confirmDialog
        modal: true
        focus: true
        anchors.centerIn: parent
        width: Math.min(480, ordersPage.width - 40)
        padding: 20
        background: Rectangle {
            radius: 15
            color: ordersPage.cardColor
            border.color: ordersPage.lineColor
        }
        contentItem: Column {
            spacing: 16
            Keys.onUpPressed: confirmView.contentY = Math.max(0, confirmView.contentY - 40)
            Keys.onDownPressed: confirmView.contentY = Math.min(confirmView.contentHeight - confirmView.height, confirmView.contentY + 40)
            Label {
                textFormat: Text.PlainText
                width: parent.width
                wrapMode: Text.Wrap
                text: qsTr("Order #%1").arg(ordersPage.pendingOrder.slice(0, 8))
                    + (ordersPage.pendingOrder.indexOf("@") >= 0 ? qsTr("  ·  Buyer …%1").arg(ordersPage.pendingOrder.slice(-6)) : "")
                font.pixelSize: 18
                font.bold: true
                color: ordersPage.textColor
            }
            Flickable {
                id: confirmView
                width: parent.width
                height: Math.min(contentHeight, ordersPage.height - 180)
                contentWidth: width
                contentHeight: confirmText.height
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { }
                Label {
                    id: confirmText
                    width: parent.width - 12
                    textFormat: Text.PlainText
                    color: ordersPage.textColor
                    wrapMode: Text.Wrap
                }
            }
            Row {
                anchors.right: parent.right
                spacing: 10
                NeroshopComponents.EscrowButton {
                    id: goBack
                    text: qsTr("Go back")
                    onClicked: confirmDialog.close()
                }
                NeroshopComponents.EscrowButton {
                    text: qsTr("Yes, do it")
                    highlighted: true
                    onClicked: ordersPage.acceptPending()
                }
            }
        }
        onOpened: {
            confirmView.contentY = 0
            goBack.forceActiveFocus(Qt.TabFocusReason)
        }
        onClosed: {
            ordersPage.pendingAction = ""
            ordersPage.pendingOrder = ""
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            Layout.rightMargin: 14
            spacing: 12
            Label {
                textFormat: Text.PlainText
                text: qsTr("Orders")
                color: ordersPage.textColor
                font.pixelSize: 23
                font.bold: true
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                text: ordersPage.escrowEnabled ? qsTr("Escrow is experimental. Use test funds only.") : ""
                color: ordersPage.subColor
                font.pixelSize: 14
            }
            NeroshopComponents.EscrowButton {
                text: qsTr("Refresh")
                onClicked: ordersPage.refresh(true)
            }
        }

        ListView {
            id: cardList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 12
            model: ordersPage.cards
            ScrollBar.vertical: ScrollBar {}

            Keys.onPressed: {
                if (event.key !== Qt.Key_PageUp && event.key !== Qt.Key_PageDown) return
                const y = contentY + (event.key === Qt.Key_PageUp ? -1 : 1) * height * 0.8
                contentY = Math.max(originY, Math.min(originY + contentHeight - height, y))
                event.accepted = true
            }
            // Tab may reach an action just outside the viewport.
            Connections {
                target: cardList.Window.window
                function onActiveFocusItemChanged() {
                    const item = cardList.Window.window.activeFocusItem
                    if (!item || !cardList.activeFocus) return
                    const y = item.mapToItem(cardList, 0, 0).y
                    if (y < 0) cardList.contentY += y
                    else if (y + item.height > cardList.height)
                        cardList.contentY += y + item.height - cardList.height
                }
            }

            header: Label {
                width: cardList.width - 14
                height: text ? implicitHeight + 12 : 0
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                text: ordersPage.ordersFailed ? qsTr("Could not load orders. Check the wallet and database, then refresh. Do not pay or ship.")
                                              : ordersPage.escrowMessage
                color: ordersPage.warnColor
            }
            footer: Label {
                width: cardList.width
                height: cardList.count ? 0 : implicitHeight + 40
                verticalAlignment: Text.AlignBottom
                textFormat: Text.PlainText
                horizontalAlignment: Text.AlignHCenter
                text: cardList.count || ordersPage.ordersFailed ? "" : qsTr("No orders yet.")
                color: ordersPage.subColor
            }
            delegate: Rectangle {
                id: card
                objectName: "orderCard"
                readonly property var row: modelData
                readonly property var order: row.order
                readonly property var escrow: row.escrow
                readonly property string mode: escrow ? escrow.mode : order.payment_option === "Escrow"
                    ? "2-of-3" : order.payment_option === "Multisig" ? "2-of-2" : qsTr("Direct")
                readonly property int currentStep: ordersPage.step(row)
                readonly property bool shipping: !!(order && order.shipping_address)
                width: cardList.width - 14
                height: body.implicitHeight + 36
                onHeightChanged: if (detailsButton.checked)
                    Qt.callLater(cardList.positionViewAtIndex, index, height > cardList.height ? ListView.End : ListView.Contain)
                radius: 15
                color: ordersPage.cardColor

                Column {
                    id: body
                    x: 18
                    y: 18
                    width: parent.width - 36
                    spacing: 13

                    GridLayout {
                        id: summary
                        width: parent.width
                        columnSpacing: 10
                        columns: width < title.implicitWidth + columnSpacing + total.implicitWidth ? 1 : 2
                        Column {
                            Layout.fillWidth: true
                            spacing: 4
                            Label {
                                id: title
                                objectName: "orderTitle"
                                width: parent.width
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                text: qsTr("Order #%1").arg((card.order ? card.order.id : card.escrow.title).slice(0, 8))
                                color: ordersPage.textColor
                                font.pixelSize: 16
                                font.bold: true
                            }
                            Label {
                                width: parent.width
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                text: (card.row.role === "buyer" ? qsTr("Buyer") : card.row.role === "seller" ? qsTr("Seller") : qsTr("Arbiter"))
                                    + "  ·  " + card.mode
                                    + (card.row.role === "buyer" ? "" : qsTr("  ·  Buyer …%1").arg(card.row.ref.slice(-6)))
                                color: ordersPage.subColor
                                font.pixelSize: 14
                            }
                        }
                        Label {
                            id: total
                            Layout.fillWidth: summary.columns === 1
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            objectName: "orderAmount"
                            text: ordersPage.amount(card.escrow ? card.escrow.amount : card.order.total) + " XMR"
                            horizontalAlignment: summary.columns === 1 ? Text.AlignLeft : Text.AlignRight
                            color: ordersPage.textColor
                            font.pixelSize: 18
                            font.bold: true
                        }
                    }

                    RowLayout {
                        id: steps
                        readonly property bool compact: width < 400
                        visible: card.mode !== qsTr("Direct")
                        width: parent.width
                        spacing: 8
                        Repeater {
                            model: [qsTr("Open"), qsTr("Pay"), ordersPage.thirdStep(card.escrow), qsTr("Done")]
                            GridLayout {
                                readonly property bool current: index === card.currentStep
                                Accessible.role: Accessible.StaticText
                                Accessible.name: current ? qsTr("Current step: %1").arg(modelData) : modelData
                                Layout.fillWidth: steps.compact || index > 0
                                columns: steps.compact ? 1 : 3
                                columnSpacing: 6
                                Rectangle {
                                    visible: index > 0 && !steps.compact
                                    Layout.fillWidth: true
                                    Layout.rightMargin: 2
                                    height: 2
                                    color: index <= card.currentStep ? ordersPage.accentColor : ordersPage.lineColor
                                }
                                Rectangle {
                                    Layout.alignment: Qt.AlignHCenter
                                    implicitWidth: Math.max(20, marker.implicitHeight + 2)
                                    implicitHeight: implicitWidth
                                    radius: width / 2
                                    color: index <= card.currentStep ? ordersPage.accentColor : "transparent"
                                    border.color: index <= card.currentStep ? color : ordersPage.lineColor
                                    Label {
                                        id: marker
                                        anchors.centerIn: parent
                                        textFormat: Text.PlainText
                                        text: index < card.currentStep ? "✓" : index + 1
                                        color: index <= card.currentStep ? ordersPage.cardColor : ordersPage.subColor
                                        font.pixelSize: 12
                                        font.bold: true
                                    }
                                }
                                Label {
                                    Layout.alignment: Qt.AlignHCenter
                                    textFormat: Text.PlainText
                                    text: modelData
                                    color: parent.current ? ordersPage.accentColor : ordersPage.subColor
                                    font.pixelSize: 14
                                    font.bold: parent.current
                                }
                            }
                        }
                    }

                    Label {
                        width: parent.width
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        text: ordersPage.headline(card.row)
                        color: ordersPage.textColor
                        font.pixelSize: 18
                        font.bold: true
                    }
                    Label {
                        visible: text.length > 0
                        width: parent.width
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        text: ordersPage.note(card.row)
                        color: ordersPage.subColor
                        font.pixelSize: 15
                    }
                    Label {
                        visible: text.length > 0
                        width: parent.width
                        wrapMode: Text.Wrap
                        textFormat: Text.PlainText
                        text: ordersPage.warning(card.row)
                        color: ordersPage.warnColor
                        font.pixelSize: 15
                    }
                    Column {
                        width: parent.width
                        visible: card.shipping && (detailsButton.checked || card.order.direct === "paid"
                            || ordersPage.canShip(card.escrow))
                        spacing: 3
                        Label {
                            textFormat: Text.PlainText
                            text: qsTr("Shipping address")
                            color: ordersPage.subColor
                            font.pixelSize: 14
                        }
                        TextEdit {
                            width: parent.width
                            readOnly: true
                            selectByMouse: true
                            wrapMode: TextEdit.Wrap
                            textFormat: TextEdit.PlainText
                            text: card.order && card.order.shipping_address || ""
                            color: ordersPage.textColor
                            font.pixelSize: 15
                            Accessible.name: qsTr("Shipping address")
                        }
                    }
                    Loader {
                        width: parent.width
                        active: card.escrow ? ordersPage.addressShown(card.escrow) : ordersPage.payable(card.order)
                        visible: active
                        sourceComponent: NeroshopComponents.EscrowPayment {
                            address: card.escrow ? card.escrow.address : card.order.pay_address
                            amount: !card.escrow ? card.order.pay_amount
                                : card.escrow.role === "buyer" && card.escrow.phase === "awaiting_deposit" ? card.escrow.amount : ""
                        }
                    }

                    Flow {
                        width: parent.width
                        spacing: 8
                        Repeater {
                            model: ordersPage.actions(card.row)
                            NeroshopComponents.EscrowButton {
                                text: modelData.text
                                highlighted: modelData.primary
                                Accessible.description: modelData.verb === "backup" ? qsTr("Back up the escrow wallet for this order") : ""
                                onClicked: ordersPage.perform(card.row, modelData.verb)
                            }
                        }
                        NeroshopComponents.EscrowButton {
                            id: detailsButton
                            text: qsTr("Details")
                            checkable: true
                            Accessible.description: checked ? qsTr("Hide order details") : qsTr("Show order details")
                        }
                    }
                    Column {
                        visible: detailsButton.checked
                        width: parent.width
                        spacing: 7
                        Rectangle {
                            width: parent.width
                            height: 1
                            color: ordersPage.lineColor
                        }
                        Repeater {
                            model: detailsButton.checked ? ordersPage.details(card.row) : []
                            Label {
                                width: parent.width
                                wrapMode: Text.Wrap
                                textFormat: Text.PlainText
                                text: modelData
                                color: ordersPage.subColor
                                font.pixelSize: 14
                            }
                        }
                    }
                }
            }
        }
    }
}
