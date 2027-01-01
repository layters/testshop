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
    readonly property bool escrowEnabled: User.logged && User.isEscrowActive()
    property var snapshot: readOrders()
    readonly property bool ordersFailed: snapshot.failed
    property string escrowMessage: ""

    function readOrders() {
        return { failed: User.logged && User.ordersFailed(), orders: User.logged ? User.getOrders() : [],
                 escrows: escrowEnabled ? User.getEscrows() : [] }
    }

    property string selectedRole: "buyer"
    property string selectedFilter: "all"
    property var expandedRefs: ({})
    property string lastViewKey: ""
    ListModel { id: cardsModel }
    Component.onCompleted: syncListModel()

    property var backedUp: ({})
    property string backupRequest: ""
    Connections {
        target: User
        function onEscrowsChanged() {
            ordersPage.snapshot = ordersPage.readOrders()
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

    readonly property bool stackedControls: width < 800

    // The seller's reference includes the buyer. An arbiter need not have an order at all.
    readonly property var cards: {
        const data = snapshot
        if (data.failed) return []
        const byRef = Object.create(null)
        const escrowOrders = Object.create(null)
        const result = []
        for (const order of data.orders) {
            const ref = order.role === "buyer" ? order.id : order.id + "@" + order.customer_id
            const id = order.role + ":" + ref
            const card = { order: order, escrow: null, ref: ref, role: order.role,
                           key: id + ":" + (order.content_id || JSON.stringify(order)) }
            // Opening escrow and acknowledging an order both take just a reference.
            // Never apply either decision to an arbitrary version of a conflicting order.
            if (byRef[id]) card.duplicate = byRef[id].duplicate = true
            byRef[id] = card
            if (order.payment_option !== "Finalize")
                escrowOrders[id] = id in escrowOrders ? null : card
            result.push(card)
        }
        for (const e of data.escrows) {
            const key = e.role + ":" + e.order_id
            const match = escrowOrders[key]
            if (match) {
                match.escrow = e
                match.duplicate = false
            } else result.push({ order: null, escrow: e, ref: e.order_id, role: e.role, key: key })
        }
        for (const c of result) {
            if (!c.order) c.buyer = c.escrow.buyer_id || c.ref.split("@")[1]
            else if (c.role === "seller") c.buyer = c.order.customer_id
            c.shipped = !!c.order && c.order.shippingStatus === "shipped"
            c.paymentWarning = shippedPaymentWarning(c)
            c.bucket = orderBucket(c)
            c.actions = actions(c)
            c.meta = statusMeta(c)
            c.warning = warning(c)
            c.attention = c.bucket === "active" && !(c.escrow && c.escrow.finished)
                && (c.meta.tone === "action" || c.meta.tone === "error")
        }
        return result
    }

    readonly property var cardByKey: {
        const map = Object.create(null)
        for (const c of cards) map[c.key] = c
        return map
    }
    readonly property var roles: [
        { key: "buyer", label: qsTr("Purchases") }, { key: "seller", label: qsTr("Sales") },
        { key: "arbiter", label: qsTr("Arbiter") }
    ]
    readonly property var roleCounts: {
        const counts = {}
        for (const role of roles) counts[role.key] = { total: 0, attention: 0 }
        for (const c of cards) {
            counts[c.role].total++
            if (c.attention || (c.bucket === "active" && c.warning)) counts[c.role].attention++
        }
        return counts
    }
    readonly property var availableRoles: roles.filter(function(r) { return roleCounts[r.key].total })
    readonly property string effectiveRole: roleCounts[selectedRole].total ? selectedRole
        : availableRoles.length ? availableRoles[0].key : "buyer"
    readonly property var roleCards: cards.filter(function(c) { return c.role === effectiveRole })
    readonly property var filterCounts: {
        const counts = { all: roleCards.length, active: 0, completed: 0, cancelled: 0, action: 0 }
        for (const c of roleCards) {
            counts[c.bucket]++
            if (c.attention) counts.action++
        }
        return counts
    }
    readonly property var filteredCards: selectedFilter === "all" ? roleCards
        : roleCards.filter(function(c) { return c.bucket === selectedFilter })
    readonly property bool currentListHasEscrow: filteredCards.some(function(c) {
        return !!c.escrow || (c.order && c.order.payment_option !== "Finalize")
    })
    onFilteredCardsChanged: syncListModel()

    function refresh(retryEscrow) {
        if (retryEscrow) User.refreshEscrows()
        escrowMessage = ""
        snapshot = readOrders()
    }
    function run(reason, shipping) {
        escrowMessage = reason
        // Shipping reserves the order immediately, before the worker's queued signal.
        if (shipping) snapshot = readOrders()
        else if (escrowEnabled) snapshot = { failed: snapshot.failed, orders: snapshot.orders, escrows: User.getEscrows() }
    }
    function amount(value) {
        // Keep all nonzero digits, even for amounts that don't fit in a double.
        return value.indexOf(".") < 0 ? value : value.replace(/0+$/, "").replace(/\.$/, "")
    }
    function thirdStep(c) {
        const e = c.escrow
        if (e && (e.phase === "disputed" || e.phase === "ruling" || e.hint === "ruling")) return qsTr("Dispute")
        if (e && (e.refunded || e.phase === "refunding")) return qsTr("Refund")
        if (c.role === "arbiter" || (e && ["broadcasting", "releasing", "signed_away"].indexOf(e.phase) >= 0)) return qsTr("Payout")
        if (c.role === "seller") return qsTr("Delivery")
        if (e && !e.finished && e.phase === "settled") return qsTr("Payout")
        return qsTr("Receive")
    }
    function step(c) {
        const e = c.escrow
        if (!e || !e.phase || ["new", "key_exchange", "address_check", "halted"].indexOf(e.phase) >= 0) return 0
        if (["awaiting_deposit", "partly_funded", "deposit_missing"].indexOf(e.phase) >= 0) return 1
        return e.finished && e.phase === "settled" ? 3 : 2
    }
    function depositAvailable(e) {
        return e.stage === "active" && e.role === "buyer" && !!e.address && !e.alarm && !e.error
            && !e.finished && !e.pending && !e.needs_confirmation
            && ["awaiting_deposit", "partly_funded"].indexOf(e.phase) >= 0
    }
    function addressShown(e) {
        return depositAvailable(e) && backedUp[e.order_id] === true
    }
    function canBackUp(ref) {
        return snapshot.escrows.some(function(e) {
            return e.order_id === ref && e.stage === "active" && !e.finished && !e.alarm
        })
    }
    function canAccept(e) {
        return User.isEscrowEnabled() && !!e.actions && e.actions.indexOf("accept") >= 0
    }
    function busy(c) {
        if (c.order && c.order.shippingBusy) return true
        return c.escrow ? c.escrow.pending : c.order.payment_option !== "Finalize" && escrowEnabled && c.role === "buyer" && User.isEscrowPending(c.ref)
    }
    function canShip(e) {
        return !!e && e.role === "seller" && e.stage === "active" && e.hint === "ship"
            && (e.phase === "funded" || e.phase === "releasing")
            && !e.error && !e.pending && !e.alarm && !e.finished && !e.needs_confirmation
    }
    function readyToShip(c) {
        if (c.order && (c.order.shippingStatus || c.order.canShip === false)) return false
        if (c.escrow) return canShip(c.escrow)
        const o = c.order
        return c.role === "seller" && o.signed && !recordedStatus(o)
            && o.payment_option === "Finalize" && o.direct === "paid"
    }
    function shippedPaymentWarning(c) {
        if (!c.shipped || c.role !== "seller" || c.order.payment_option !== "Finalize") return ""
        if (c.order.direct === "missing")
            return qsTr("Cannot restore the saved payment addresses. Check the wallet and database backups.")
        if (["unpaid", "partial", "pending"].indexOf(c.order.direct) >= 0)
            return qsTr("The full payment is no longer confirmed and unlocked. Check your wallet.")
        return ""
    }
    function headline(c) {
        const e = c.escrow
        const o = c.order
        if (e && e.alarm) return qsTr("Do not pay or sign anything.")
        if (busy(c)) return qsTr("Processing your request…")
        if (!e) {
            if (c.duplicate) return qsTr("Duplicate order ID. Check the orders before you pay or ship.")
            const status = recordedStatus(o)
            if (status) return status
            if (o.payment_option === "Finalize") {
                if (!o.signed || o.direct === "legacy")
                    return c.role === "buyer" ? qsTr("You may have already paid. Do not pay again. Ask the seller.")
                                              : qsTr("Older order. Check your wallet and ask the buyer before shipping.")
                if (o.direct === "conflict") return c.role === "buyer"
                    ? qsTr("Conflicting addresses. Do not pay. Check with the seller.")
                    : qsTr("Conflicting orders. Check with the buyer before shipping.")
                if (o.shippingStatus === "completed") return c.role === "buyer"
                    ? qsTr("You confirmed delivery.") : qsTr("The buyer confirmed delivery.")
                if (c.paymentWarning) return c.paymentWarning
                if (c.shipped && c.role === "buyer" && !o.canReceive)
                    return qsTr("Waiting for payment confirmation. Don’t pay again.")
                if (c.shipped) return c.role === "buyer"
                    ? qsTr("Confirm once your order arrives.") : qsTr("Waiting for the buyer to confirm delivery.")
                if (o.unconfirmed) return qsTr("Not confirmed as sent. Do not pay.")
                if (c.role === "buyer") {
                    if (o.direct === "sent") return qsTr("Payment sent. Don't pay again.")
                    if (o.direct === "pending") return qsTr("Paid in full. Waiting for confirmation or unlock.")
                    if (o.direct === "paid") return qsTr("Paid in full.")
                    if (!payable(o)) return qsTr("Wait for the seller’s payment address. Do not pay yet.")
                    if (o.direct === "partial") return qsTr("Received %1 XMR. %2 XMR left.").arg(amount(o.received)).arg(amount(o.pay_amount))
                    if (o.direct === "sent-partial") return qsTr("Sent %1 XMR. %2 XMR left.").arg(amount(o.received)).arg(amount(o.pay_amount))
                    return qsTr("Payment address ready. Check with the seller before you pay.")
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
            if (["Escrow", "Multisig"].indexOf(o.payment_option) < 0)
                return qsTr("Unknown payment method. Do not pay or ship.")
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
        if (depositAvailable(e)) {
            if (e.phase === "partly_funded") return qsTr("Check your wallet. The deposit is short.")
            if (e.phase === "awaiting_deposit") return addressShown(e)
                ? qsTr("Send exactly %1 XMR once.").arg(amount(e.amount))
                : qsTr("Back up the escrow wallet before you pay.")
        }
        // The worker may say not to ship or pay even in the funded or awaiting_deposit phases.
        if (e.error) return qsTr("Check the escrow wallet before you continue.")
        if (e.needs_confirmation) return qsTr("Review the payout before you confirm.")
        if (e.phase === "funded" && e.role === "buyer" && e.hint === "release")
            return qsTr("Release payment only after your order arrives.")
        if (e.phase === "funded" && canShip(e)) {
            if (c.shipped) return qsTr("Waiting for the buyer to release payment.")
            if (readyToShip(c)) return qsTr("Payment is in escrow. You can ship the order.")
        }
        if (e.phase === "refunding") return e.role === "seller"
            ? qsTr("A refund is in progress. Do not ship.") : qsTr("Wait for the refund to finish.")
        return e.state || qsTr("Waiting for escrow to start. Do not pay yet.")
    }
    // Stored status is a snapshot, never evidence of funds. Sellers get "New"
    // even if the buyer wrote "Paid". A live escrow has its own state.
    function recordedStatus(o) {
        switch (o.status) {
        case "New": case "Pending": return ""
        case "Processing": return qsTr("Order being prepared.")
        case "Paid": return qsTr("Payment recorded. Check your wallet. Do not pay again.")
        case "Shipped": return qsTr("Order shipped.")
        case "Ready For Pickup": return qsTr("Ready for pickup.")
        case "Delivered": return qsTr("Order delivered.")
        case "Completed": return qsTr("Order completed.")
        case "Cancelled": return qsTr("Order cancelled.")
        case "Expired": return qsTr("Order expired.")
        case "Declined": return qsTr("Order declined.")
        case "Failed": return qsTr("Order failed.")
        case "Returned": return qsTr("Order returned.")
        case "Disputed": return qsTr("Order disputed.")
        default: return qsTr("Unknown order status. Check the order before proceeding.")
        }
    }
    function payable(o) {
        return o.payment_option === "Finalize" && !o.shippingStatus && !recordedStatus(o) && o.role === "buyer" && o.signed && !o.unconfirmed && ["ready", "partial", "sent-partial"].indexOf(o.direct) >= 0
            && !!o.pay_amount && !!o.pay_address && o.pay_address !== o.seller_id
    }
    function note(c) {
        const o = c.order
        const payment = paymentNote(c)
        if (!o || !o.shippingPending) return payment
        const waiting = c.role === "seller" ? qsTr("No reply from the buyer’s app yet. It may be offline or out of date.")
                                           : qsTr("No reply from the seller’s app yet. It may be offline or out of date.")
        return [payment, waiting].filter(Boolean).join("\n")
    }
    function paymentNote(c) {
        const e = c.escrow
        const o = c.order
        if (!e) {
            if (c.duplicate) return qsTr("Order #%1").arg(shortId(c.ref))
            if (recordedStatus(o)) return ""
            if (o.shippingStatus && c.role === "buyer") return ""
            if (o.unconfirmed) return qsTr("Ask the seller if they have this order. Do not order it again yet.")
            if (c.role === "buyer" && o.direct === "paid")
                return qsTr("No shipping update yet. Older apps can’t send one.")
            if (payable(o)) return qsTr("Check your wallet first. Send exactly %1 XMR once. There is no escrow protection.").arg(amount(o.pay_amount))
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
        if (e.alarm && e.alarm !== e.state) return [e.alarm, e.state].filter(Boolean).join("\n")
        if (e.alarm || e.error || e.pending || e.needs_confirmation || e.phase === "refunding") return e.state
        if (e.role === "buyer" && addressShown(e)) {
            if (e.phase === "partly_funded") return qsTr("Send only the missing part. Never repeat the full payment.")
            if (e.phase !== "awaiting_deposit") return e.state
        }
        return ""
    }
    function warning(c) {
        const e = c.escrow
        const shippingError = c.order && c.order.shippingError
        const error = e ? e.error : c.order.payment_option !== "Finalize" && escrowEnabled && c.role === "buyer"
            ? User.escrowError(c.ref) : ""
        const notices = e && e.notice ? e.notice.split("; ") : []
        return [shippingError, error].concat(notices).filter(Boolean).join("\n")
    }
    function details(c) {
        const e = c.escrow
        const o = c.order
        const lines = [qsTr("Order %1").arg(o ? o.id : e.title)]
        if (o) lines.push(qsTr("Placed %1").arg(o.created_at) + (e ? "" : qsTr("  ·  Original status: %1").arg(o.status)))
        if (o && c.role === "buyer" && o.payment_address && ["paid", "pending", "sent"].indexOf(o.direct) >= 0)
            lines.push(qsTr("Address used for payment: %1").arg(o.payment_address))
        if (o && c.role === "buyer") lines.push(qsTr("Seller %1").arg(o.seller_id))
        if (c.buyer) lines.push(qsTr("Buyer %1").arg(c.buyer))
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
        function add(verb, text, primary, inDetails) {
            list.push({ verb: verb, text: text, primary: !!primary, inDetails: !!inDetails })
        }
        if (c.duplicate || busy(c)) return list
        const o = c.order
        if (o && o.content_id && o.signed && c.bucket === "active" && !recordedStatus(o)) {
            if (c.role === "seller" && o.canShip && (e ? canShip(e) : o.payment_option === "Finalize" && o.direct === "paid"))
                add("ship", c.shipped ? qsTr("Edit tracking") : qsTr("Mark as shipped"), !c.shipped)
            if (!e && c.role === "buyer" && o.payment_option === "Finalize" && o.direct === "paid" && c.shipped && o.canReceive)
                add("receive", qsTr("I received it"))
        }
        if (!e) {
            if (recordedStatus(o) || o.shippingStatus) return list
            if (escrowEnabled && User.isEscrowEnabled() && c.role === "buyer" && c.order.signed
                    && ["Escrow", "Multisig"].indexOf(c.order.payment_option) >= 0)
                add("open", qsTr("Open escrow (experimental)"), true)
            if (c.role === "buyer" && c.order.payment_option === "Finalize" && c.order.unconfirmed) add("has_order", qsTr("Seller has the order"))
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
        if (e.needs_confirmation) add("confirm", qsTr("Confirm"), !e.error)
        if (e.role === "buyer" && allowed.indexOf("release") >= 0)
            add("release", qsTr("Approve release"))
        if (e.role === "seller" && allowed.indexOf("refund") >= 0) add("refund", qsTr("Refund buyer"))
        if (e.mode === "2-of-3" && e.role !== "arbiter" && allowed.indexOf("dispute") >= 0)
            add("dispute", qsTr("Open dispute"))
        if (e.role === "arbiter") {
            if (allowed.indexOf("rule_buyer") >= 0) add("rule_buyer", qsTr("Rule for buyer"))
            if (allowed.indexOf("rule_seller") >= 0) add("rule_seller", qsTr("Rule for seller"))
        }
        if (allowed.indexOf("cancel") >= 0) add("cancel", qsTr("Cancel pending payout"))
        if (["new", "key_exchange", "address_check"].indexOf(e.phase) < 0) {
            const hidden = depositAvailable(e) && !addressShown(e)
            add("backup", hidden ? qsTr("Back up to see the address") : qsTr("Back up"),
                hidden && e.phase === "awaiting_deposit" && !list.length,
                !hidden && (e.role === "buyer" || backedUp[e.order_id] === true))
        }
        return list
    }

    function isCardExpanded(c) {
        return expandedRefs[c.key] === true
    }
    function toggleCardExpanded(c, nowExpanded) {
        const next = Object.assign({}, expandedRefs)
        if (nowExpanded) next[c.key] = true
        else delete next[c.key]
        expandedRefs = next
    }
    function orderBucket(c) {
        const e = c.escrow
        if (e) {
            if (e.refunded || e.stage === "declined" || (e.finished && e.phase === "halted")) return "cancelled"
            if (e.finished && e.phase === "settled") return "completed"
        } else {
            if (["Cancelled", "Expired", "Failed", "Returned", "Declined"].indexOf(c.order.status) >= 0) return "cancelled"
            if (c.order.shippingStatus === "completed" || ["Delivered", "Completed"].indexOf(c.order.status) >= 0) return "completed"
        }
        return "active"
    }
    function statusMeta(c) {
        const e = c.escrow
        const o = c.order
        const bucket = c.bucket
        if (c.duplicate) return { badge: qsTr("Conflict"), tone: "error" }
        if (e && (e.alarm || e.phase === "deposit_missing" || e.phase === "halted")) return { badge: qsTr("Alert"), tone: "error" }
        if (!e && recordedStatus(o)) {
            if (o.status === "Disputed") return { badge: qsTr("Dispute"), tone: "error" }
            if (bucket === "completed") return { badge: qsTr("Completed"), tone: "completed" }
            if (bucket === "cancelled") return { badge: qsTr("Closed"), tone: "neutral" }
            if (o.status === "Shipped") return { badge: qsTr("Shipped"), tone: "neutral" }
            return { badge: qsTr("Order update"), tone: "neutral" }
        }
        if (!e && o.unconfirmed && !o.shippingStatus) return { badge: qsTr("Unconfirmed"), tone: "action" }
        if (o && !e && o.direct === "conflict") return { badge: qsTr("Conflict"), tone: "error" }
        if (busy(c)) return { badge: qsTr("Processing"), tone: "neutral" }
        if (e && e.refunded) return { badge: qsTr("Refunded"), tone: "neutral" }
        if (bucket === "cancelled") return { badge: e && e.stage === "declined" ? qsTr("Declined") : qsTr("Cancelled"), tone: "neutral" }
        if (bucket === "completed") return { badge: qsTr("Completed"), tone: "completed" }
        if (e && (e.phase === "disputed" || e.phase === "ruling" || e.hint === "ruling"))
            return { badge: qsTr("Dispute"), tone: "error" }
        if (e && e.error) return { badge: qsTr("Attention"), tone: "error" }
        if (e && e.phase === "refunding" && !e.needs_confirmation) return { badge: qsTr("Refunding"), tone: "neutral" }
        if (c.paymentWarning) return { badge: qsTr("Shipped"), tone: "error" }
        if (c.shipped && (!e || (!e.needs_confirmation && (e.phase === "funded" || e.phase === "releasing"))))
            return { badge: qsTr("Shipped"), tone: "neutral" }
        if (!e && o && payable(o)) return { badge: qsTr("Action needed"), tone: "action" }
        if (readyToShip(c))
            return { badge: qsTr("Ready to ship"), tone: "action" }
        if (c.actions.some(function(a) { return a.primary })) return { badge: qsTr("Action needed"), tone: "action" }
        if (e && e.role === "buyer" && e.phase === "funded") return { badge: qsTr("In escrow"), tone: "neutral" }
        if (e && depositAvailable(e))
            return { badge: qsTr("Action needed"), tone: "action" }
        if (!e && o.payment_option === "Finalize") {
            if (o.direct === "paid") return { badge: qsTr("Paid"), tone: "completed" }
            if (o.direct === "sent") return { badge: qsTr("Sent"), tone: "neutral" }
            if (o.direct === "pending") return { badge: qsTr("Confirming"), tone: "neutral" }
        }
        return { badge: qsTr("In progress"), tone: "neutral" }
    }
    function compareCards(a, b) {
        if (a.attention !== b.attention) return a.attention ? -1 : 1
        const left = a.order ? a.order.created_at : ""
        const right = b.order ? b.order.created_at : ""
        return left === right ? a.key.localeCompare(b.key) : left > right ? -1 : 1
    }
    function syncListModel() {
        const viewKey = effectiveRole + "|" + selectedFilter
        const viewChanged = viewKey !== lastViewKey
        lastViewKey = viewKey

        // Keep existing delegates (and their focus) when the worker sends a new snapshot.
        const wanted = Object.create(null)
        for (const c of filteredCards) wanted[c.key] = c
        const present = Object.create(null)
        for (let i = cardsModel.count - 1; i >= 0; --i) {
            const key = cardsModel.get(i).cardKey
            if (viewChanged || !wanted[key]) cardsModel.remove(i)
            else present[key] = true
        }
        // Merge new rows in order without moving existing cards under the pointer.
        const added = filteredCards.filter(function(c) { return !present[c.key] }).sort(compareCards)
        let i = 0
        for (const c of added) {
            while (i < cardsModel.count && compareCards(wanted[cardsModel.get(i).cardKey], c) <= 0) ++i
            cardsModel.insert(i++, { cardKey: c.key })
        }
        if (viewChanged) cardList.positionViewAtBeginning()
    }
    function counterpartyLabel(c) {
        const id = c.buyer || (c.order && c.order.seller_id)
        if (!id) return ""
        const raw = c.order && c.role !== "arbiter" && c.order.counterparty_name
        const name = typeof raw === "string" && raw !== id
            ? raw.slice(0, 60).replace(/[\u0000-\u001f\u007f-\u009f\u061c\u200b-\u200f\u2028-\u202e\u2060-\u206f\ufeff]/g, " ").trim()
            : ""
        const tail = "…" + id.slice(-6)
        if (!name) return c.buyer ? qsTr("Buyer %1").arg(tail) : qsTr("Seller %1").arg(tail)
        const label = name.slice(0, 30).replace(/[\ud800-\udbff]$/, "") + " " + tail
        return c.buyer ? qsTr("Buyer %1").arg(label) : label
    }
    function shortId(ref) {
        const id = ref.split("@")[0]
        return id.length > 14 ? id.slice(0, 8) + "…" + id.slice(-5) : id
    }
    function shortDate(c) {
        const raw = c.order && c.order.created_at ? String(c.order.created_at) : ""
        return raw.length >= 10 ? raw.slice(0, 10) : raw
    }
    // Checkout saves the address as JSON. Show anything unexpected exactly as it was sent.
    function shippingText(raw) {
        const known = ["name", "address", "apt_number", "city", "state", "zip_code", "country"]
        let a = null
        try { a = JSON.parse(raw) } catch (_) { return raw }
        if (!a || typeof a !== "object" || Array.isArray(a)) return raw
        for (const key of Object.keys(a)) {
            if (known.indexOf(key) < 0 || typeof a[key] !== "string") return raw
            a[key] = a[key].replace(/[\u0000-\u001f\u007f-\u009f\u061c\u200e\u200f\u2028-\u202e\u2066-\u2069]/g, " ").trim()
        }
        if (!a.address) return raw
        const join = function(parts, gap) { return parts.filter(Boolean).join(gap) }
        return join([a.name, join([a.address, a.apt_number], ", "),
                     join([a.city, join([a.state, a.zip_code], " ")], ", "), a.country], "\n")
    }
    function cardItems(c) {
        const items = c.order && c.order.items
        if (!Array.isArray(items)) return []
        const out = []
        for (const item of items.slice(0, 10)) {
            if (!item || typeof item.key !== "string" || !item.key || item.key.length > 128) continue
            // Match Cart::get_max_quantity() and avoid coercing strings to numbers.
            const qty = item.quantity
            if (typeof qty !== "number" || qty !== Math.floor(qty) || qty < 1 || qty > 100) continue
            let name = typeof item.name === "string"
                ? item.name.slice(0, 161).replace(/[\u0000-\u001f\u007f-\u009f\u2028-\u202e\u2066-\u2069]/g, " ").trim() : ""
            if (name.length > 160) name = name.slice(0, 159).replace(/[\ud800-\udbff]$/, "") + "…"
            // Only pass simple path components to the listing provider.
            const image = typeof item.image === "string" && item.image.length <= 128
                && /^[A-Za-z0-9_-]{1,128}$/.test(item.key) && /^[A-Za-z0-9_-]+\.(png|jpe?g)$/i.test(item.image)
                ? item.image : ""
            out.push({ key: item.key, image: image, name: name || qsTr("Item %1 (unavailable)").arg(item.key.slice(0, 12)),
                       quantity: qty, quantityText: qsTr("×%1").arg(String(qty)) })
        }
        return out
    }
    function cardTitle(c, items) {
        return items.length ? items[0].name : qsTr("Order #%1").arg(shortId(c.ref))
    }
    function cardQuantity(items) {
        const total = items.reduce(function(n, item) { return n + item.quantity }, 0)
        if (!total) return ""
        return (items.length > 1 ? qsTr("+%1 more  ·  ").arg(items.length - 1) : "") + qsTr("Qty %1").arg(total)
    }

    // Store the decision here. A snapshot can replace the delegate while the dialog is open.
    property string pendingAction: ""
    property string pendingOrder: ""
    property string pendingKey: ""
    property string pendingCard: ""
    function stateKey(key) {
        const c = cardByKey[key]
        if (!c) return ""
        const e = c.escrow
        if (pendingAction === "ship" || pendingAction === "receive")
            return JSON.stringify([c.key, c.order.shippingStatus, c.order.tracking, c.actions, e && e.phase])
        if (!e) return JSON.stringify([c.key, c.order.status, c.order.direct, c.order.unconfirmed, c.actions])
        return JSON.stringify([e.stage, e.phase, e.state, e.alarm, e.error, e.needs_confirmation, e.finished, busy(c),
                               e.actions, e.role, e.mode, e.amount, e.release_amount, e.refund_amount,
                               e.ruling_amount, e.arbiter_fee, e.arbiter_id, e.arbiter_fee_always, e.address])
    }
    function currentDecision() {
        if (pendingKey === stateKey(pendingCard)) return true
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
        pendingCard = c.key
        pendingKey = stateKey(c.key)
        if (verb === "ship") trackingEditor.text = c.order.tracking || ""
        confirmText.text = question(c.escrow || c.order, verb)
        confirmDialog.open()
    }
    function acceptPending() {
        if (!pendingAction || !currentDecision() || (pendingAction === "ship" && !trackingEditor.valid)) return
        const verb = pendingAction
        const ref = pendingOrder
        const order = cardByKey[pendingCard].order
        const tracking = trackingEditor.text
        confirmDialog.close()
        switch (verb) {
        case "ship": return run(User.markAsShipped(order.content_id, tracking), true)
        case "receive": return run(User.confirmReceived(order.content_id), true)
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
            radius: 6
            color: NeroshopComponents.Style.surfaceColor
            border.color: NeroshopComponents.Style.borderColor
        }
        contentItem: Column {
            spacing: 14
            Label {
                textFormat: Text.PlainText
                text: qsTr("Back up this escrow wallet")
                font.pointSize: 13
                font.bold: true
                color: NeroshopComponents.Style.textColor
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
                        color: NeroshopComponents.Style.textColor
                    }
                    Label {
                        width: parent.width
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        text: qsTr("Never restore an older wallet file. Neroshop can’t restore this wallet from the seed yet.")
                        color: NeroshopComponents.Style.errorTextColor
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
                            radius: 5
                            border.color: NeroshopComponents.Style.borderColor
                            color: NeroshopComponents.Style.surfaceAltColor
                        }
                        color: NeroshopComponents.Style.textColor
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
                    compact: true
                    text: qsTr("Cancel")
                    Accessible.name: text
                    onClicked: backupDialog.close()
                }
                NeroshopComponents.EscrowButton {
                    compact: true
                    highlighted: true
                    text: qsTr("I saved it")
                    Accessible.name: text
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
        case "ship":
            return qsTr("Tracking (optional). Only the buyer can read this update.")
        case "receive":
            return qsTr("Did your order arrive? Payment is complete. This only tells the seller you received it.")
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
        readonly property bool compact: ordersPage.height < 360
        padding: compact ? 10 : 20
        background: Rectangle {
            radius: 6
            color: NeroshopComponents.Style.surfaceColor
            border.color: NeroshopComponents.Style.borderColor
        }
        contentItem: Column {
            id: confirmBody
            spacing: confirmDialog.compact ? 8 : 16
            // Reserve the measured title and buttons before sharing space between prompt and editor.
            readonly property real bodySpace: ordersPage.height - 2 * confirmDialog.padding
                - confirmTitle.height - confirmButtons.height - spacing * (trackingInput.visible ? 3 : 2)
            Keys.onUpPressed: confirmView.contentY = Math.max(0, confirmView.contentY - 40)
            Keys.onDownPressed: confirmView.contentY = Math.min(confirmView.contentHeight - confirmView.height, confirmView.contentY + 40)
            Label {
                id: confirmTitle
                textFormat: Text.PlainText
                width: parent.width
                wrapMode: Text.Wrap
                text: qsTr("Order #%1").arg(ordersPage.shortId(ordersPage.pendingOrder))
                    + (ordersPage.pendingOrder.indexOf("@") >= 0 ? qsTr("  ·  Buyer …%1").arg(ordersPage.pendingOrder.slice(-6)) : "")
                font.pointSize: 13
                font.bold: true
                color: NeroshopComponents.Style.textColor
            }
            Flickable {
                id: confirmView
                width: parent.width
                height: Math.max(0, Math.min(contentHeight, confirmBody.bodySpace - (trackingInput.visible ? trackingInput.height : 0)))
                contentWidth: width
                contentHeight: confirmText.height
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { }
                Label {
                    id: confirmText
                    width: parent.width - 12
                    textFormat: Text.PlainText
                    color: NeroshopComponents.Style.textColor
                    wrapMode: Text.Wrap
                }
            }
            Column {
                id: trackingInput
                visible: ordersPage.pendingAction === "ship"
                width: parent.width
                spacing: 4
                ScrollView {
                    width: parent.width
                    height: Math.max(40, Math.min(90, confirmBody.bodySpace - confirmView.contentHeight
                                                  - trackingHint.height - trackingInput.spacing))
                    clip: true
                    TextArea {
                        id: trackingEditor
                        objectName: "trackingEditor"
                        // Qt 5 may expose the placeholder instead of the accessible description.
                        Accessible.name: valid ? qsTr("Tracking (optional)") : qsTr("Tracking (optional). %1").arg(trackingHint.text)
                        Accessible.description: trackingHint.text
                        function tabFocus(forward) {
                            nextItemInFocusChain(forward).forceActiveFocus(forward ? Qt.TabFocusReason : Qt.BacktabFocusReason)
                        }
                        Keys.onTabPressed: tabFocus(!(event.modifiers & Qt.ShiftModifier))
                        Keys.onBacktabPressed: tabFocus(false)
                        placeholderText: qsTr("Carrier and tracking number")
                        placeholderTextColor: NeroshopComponents.Style.mutedTextColor
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        color: NeroshopComponents.Style.textColor
                        background: Rectangle {
                            radius: 4
                            color: NeroshopComponents.Style.surfaceAltColor
                            border.color: trackingEditor.activeFocus ? NeroshopComponents.Style.linkColor : NeroshopComponents.Style.borderColor
                        }
                        // Count UTF-8 bytes, including non-ASCII tracking details.
                        readonly property bool valid: {
                            if (text.length > 512) return false
                            try { return encodeURIComponent(text).replace(/%../g, "_").length <= 512 }
                            catch (_) { return false }
                        }
                    }
                }
                Label {
                    id: trackingHint
                    Accessible.role: trackingEditor.valid ? Accessible.StaticText : Accessible.AlertMessage
                    width: parent.width
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    text: trackingEditor.valid ? qsTr("Up to 512 bytes.") : qsTr("Shorten the text to 512 bytes or less.")
                    color: trackingEditor.valid ? NeroshopComponents.Style.mutedTextColor : NeroshopComponents.Style.errorTextColor
                }
            }
            Row {
                id: confirmButtons
                anchors.right: parent.right
                spacing: 10
                NeroshopComponents.EscrowButton {
                    id: goBack
                    compact: true
                    text: qsTr("Go back")
                    Accessible.name: text
                    onClicked: confirmDialog.close()
                }
                NeroshopComponents.EscrowButton {
                    compact: true
                    highlighted: true
                    text: ordersPage.pendingAction === "ship" ? qsTr("Send update")
                        : ordersPage.pendingAction === "receive" ? qsTr("Confirm receipt") : qsTr("Yes, do it")
                    enabled: !trackingInput.visible || trackingEditor.valid
                    Accessible.name: text
                    onClicked: ordersPage.acceptPending()
                }
            }
        }
        onOpened: {
            confirmView.contentY = 0
            if (trackingInput.visible) trackingEditor.forceActiveFocus(Qt.TabFocusReason)
            else goBack.forceActiveFocus(Qt.TabFocusReason)
        }
        onClosed: {
            ordersPage.pendingAction = ""
            ordersPage.pendingOrder = ""
            ordersPage.pendingKey = ""
            trackingEditor.clear()
        }
    }

    Component {
        id: tabButton
        Button {
            id: tab
            readonly property var role: ordersPage.roleCounts[modelData.key]
            readonly property bool active: (role ? ordersPage.effectiveRole : ordersPage.selectedFilter) === modelData.key
            readonly property int attention: role ? role.attention : 0
            objectName: (role ? "roleTab_" : "filterTab_") + modelData.key
            visible: !role || role.total > 0
            checkable: true
            checked: active
            hoverEnabled: true
            text: qsTr("%1 (%2)").arg(modelData.label).arg(role ? role.total : ordersPage.filterCounts[modelData.key])
            implicitHeight: Math.max(28, implicitContentHeight + 8)
            implicitWidth: Math.ceil(implicitContentWidth) + 18
            horizontalPadding: 8
            Accessible.role: Accessible.RadioButton
            Accessible.checked: active
            Accessible.name: attention ? qsTr("%1, needs attention").arg(text) : text
            Keys.onReturnPressed: clicked()
            Keys.onEnterPressed: clicked()
            onClicked: {
                if (role) ordersPage.selectedRole = modelData.key
                else ordersPage.selectedFilter = modelData.key
            }
            background: Rectangle {
                radius: 4
                color: tab.active ? (NeroshopComponents.Style.darkTheme ? NeroshopComponents.Style.neroshopPurpleShadedColor : "#e5dff2")
                    : tab.hovered ? NeroshopComponents.Style.surfaceAltColor : "transparent"
                border.width: tab.activeFocus ? 2 : 1
                border.color: tab.activeFocus ? NeroshopComponents.Style.textColor
                    : tab.active ? NeroshopComponents.Style.linkColor : NeroshopComponents.Style.borderColor
            }
            contentItem: Row {
                spacing: 5
                Label {
                    textFormat: Text.PlainText
                    text: tab.text
                    font.pointSize: 9.5
                    font.bold: tab.active
                    color: tab.active ? NeroshopComponents.Style.textColor : NeroshopComponents.Style.mutedTextColor
                }
                Rectangle {
                    visible: tab.attention > 0
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14
                    height: 14
                    radius: 7
                    color: NeroshopComponents.Style.errorTextColor
                    Label {
                        anchors.centerIn: parent
                        text: "!"
                        font.pixelSize: 11
                        font.bold: true
                        color: NeroshopComponents.Style.darkTheme ? "#20202b" : "white"
                    }
                }
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: ordersPage.width < 760 ? 12 : 18
        spacing: 10

        // Page header
        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 2

                Label {
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    text: qsTr("Orders")
                    color: NeroshopComponents.Style.textColor
                    font.pointSize: 17
                    font.bold: true
                    Accessible.role: Accessible.Heading
                }

                Label {
                    objectName: "ordersSubtitle"
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    textFormat: Text.PlainText
                    font.pointSize: 9.5
                    color: NeroshopComponents.Style.mutedTextColor
                    visible: text.length > 0
                    text: {
                        const parts = []
                        if (User.logged && !ordersPage.ordersFailed && ordersPage.roleCards.length > 0) {
                            if (ordersPage.availableRoles.length === 1) parts.push(ordersPage.availableRoles[0].label)
                            const n = ordersPage.roleCards.length
                            parts.push(n === 1 ? qsTr("1 order") : qsTr("%1 orders").arg(n))
                            if (ordersPage.filterCounts.action > 0)
                                parts.push(ordersPage.filterCounts.action === 1
                                    ? qsTr("1 needs attention")
                                    : qsTr("%1 need attention").arg(ordersPage.filterCounts.action))
                        }
                        if (ordersPage.escrowEnabled && ordersPage.currentListHasEscrow)
                            parts.push(qsTr("Escrow is experimental. Use test funds only."))
                        return parts.join("  ·  ")
                    }
                }
            }

            NeroshopComponents.EscrowButton {
                objectName: "refreshButton"
                compact: true
                text: qsTr("Refresh")
                Accessible.name: qsTr("Refresh orders")
                onClicked: ordersPage.refresh(true)
            }
        }

        GridLayout {
            visible: User.logged && !ordersPage.ordersFailed && ordersPage.cards.length > 0
            Layout.fillWidth: true
            columns: ordersPage.stackedControls ? 1 : 2
            columnSpacing: 12
            rowSpacing: 8

            Flow {
                objectName: "roleToggleBar"
                visible: ordersPage.availableRoles.length > 1
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 5
                Repeater {
                    model: ordersPage.roles
                    delegate: tabButton
                }
            }
            Flow {
                objectName: "filterBar"
                Layout.fillWidth: ordersPage.stackedControls || ordersPage.availableRoles.length < 2
                spacing: 5
                Repeater {
                    model: [{ key: "all", label: qsTr("All") }, { key: "active", label: qsTr("Active") },
                            { key: "completed", label: qsTr("Completed") }, { key: "cancelled", label: qsTr("Closed") }]
                    delegate: tabButton
                }
            }
        }
        // Non-blocking escrow action error banner
        RowLayout {
            visible: !ordersPage.ordersFailed && ordersPage.escrowMessage.length > 0
            Layout.fillWidth: true
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                color: NeroshopComponents.Style.errorTextColor
                text: ordersPage.escrowMessage
            }
            NeroshopComponents.EscrowButton {
                compact: true
                text: qsTr("Dismiss")
                onClicked: ordersPage.escrowMessage = ""
            }
        }

        Item {
            visible: !User.logged || ordersPage.ordersFailed || ordersPage.filteredCards.length === 0
            Layout.fillWidth: true
            Layout.fillHeight: true

            Column {
                objectName: "ordersStateCard"
                anchors.centerIn: parent
                width: Math.min(parent.width, 460)
                spacing: 10

                Label {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    textFormat: Text.PlainText
                    wrapMode: Text.WordWrap
                    font.bold: true
                    font.pointSize: 13
                    color: ordersPage.ordersFailed ? NeroshopComponents.Style.errorTextColor : NeroshopComponents.Style.textColor
                    text: !User.logged ? qsTr("Sign in to view your orders")
                        : ordersPage.ordersFailed ? qsTr("Could not load orders")
                        : ordersPage.cards.length === 0 ? qsTr("No orders yet.")
                        : qsTr("No matching orders")
                }

                Label {
                    width: parent.width
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    textFormat: Text.PlainText
                    font.pointSize: 9.5
                    color: NeroshopComponents.Style.mutedTextColor
                    text: !User.logged ? qsTr("Open your wallet to see your purchases, sales, and escrow status.")
                        : ordersPage.ordersFailed ? qsTr("Could not load orders. Check the wallet and database, then refresh. Do not pay or ship.")
                        : ordersPage.cards.length === 0 ? qsTr("Orders you place or receive will appear here.")
                        : qsTr("There are no orders in this status filter.")
                }

                NeroshopComponents.EscrowButton {
                    visible: ordersPage.ordersFailed || (User.logged && ordersPage.cards.length > 0 && ordersPage.filteredCards.length === 0)
                    anchors.horizontalCenter: parent.horizontalCenter
                    highlighted: ordersPage.ordersFailed
                    compact: true
                    text: ordersPage.ordersFailed ? qsTr("Refresh") : qsTr("Show all")
                    Accessible.name: ordersPage.ordersFailed ? qsTr("Refresh orders") : qsTr("Show all orders")
                    onClicked: {
                        if (ordersPage.ordersFailed) ordersPage.refresh(true)
                        else ordersPage.selectedFilter = "all"
                    }
                }
            }
        }

        // Order cards list backed by a stable ListModel so updates keep scroll and focus intact
        ListView {
            id: cardList
            objectName: "ordersList"
            visible: User.logged && !ordersPage.ordersFailed && ordersPage.filteredCards.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 10
            boundsBehavior: Flickable.StopAtBounds
            model: cardsModel
            // Following the first row on insert would scroll a focused button out of view.
            currentIndex: -1
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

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

            delegate: NeroshopComponents.OrderCard {
                id: card
                readonly property var row: ordersPage.cardByKey[model.cardKey] || null
                readonly property var order: row ? row.order : null
                readonly property var escrow: row ? row.escrow : null
                readonly property string mode: !row ? "" : escrow ? escrow.mode : order.payment_option === "Escrow"
                    ? "2-of-3" : order.payment_option === "Multisig" ? "2-of-2" : ""
                readonly property var meta: row ? row.meta : ({ badge: "", tone: "neutral" })
                readonly property bool shipping: !!(order && order.role === "seller" && order.shipping_address)
                readonly property bool autoShip: shipping && !row.duplicate && ordersPage.readyToShip(row)
                property bool _scrollOnExpand: false

                cardKey: model.cardKey
                width: cardList.width - (cardList.ScrollBar.vertical.visible ? 12 : 2)
                onHeightChanged: if (_scrollOnExpand && expanded) {
                    _scrollOnExpand = false
                    Qt.callLater(cardList.positionViewAtIndex, index, height > cardList.height ? ListView.End : ListView.Contain)
                }

                showPhoto: !!order && order.role !== "arbiter" && detailItems.length > 0
                titleText: row ? ordersPage.cardTitle(row, detailItems) : ""
                quantityText: ordersPage.cardQuantity(detailItems)
                counterpartyText: row ? ordersPage.counterpartyLabel(row) : ""
                modeText: mode === "2-of-2" ? qsTr("Multisig · 2-of-2") : mode ? qsTr("Escrow · %1").arg(mode)
                    : order && order.payment_option === "Finalize" ? qsTr("Direct") : ""
                dateText: row ? ordersPage.shortDate(row) : ""
                amountText: row ? ordersPage.amount(escrow ? escrow.amount : order.total) + " XMR" : ""
                statusBadgeText: meta.badge
                statusTone: meta.tone
                showSteps: !!mode && (escrow ? escrow.stage !== "declined" && escrow.phase !== "halted"
                                            : order.signed && !ordersPage.recordedStatus(order))
                stepLabels: row ? [qsTr("Setup"), qsTr("Deposit"), ordersPage.thirdStep(row), qsTr("Done")] : []
                currentStep: row ? ordersPage.step(row) : 0
                stepAlert: !stepCompleted && !!(escrow && (escrow.alarm || escrow.phase === "disputed" || escrow.phase === "ruling" || escrow.hint === "ruling"))
                stepCompleted: !!(escrow && escrow.finished && escrow.phase === "settled")
                headlineText: row ? ordersPage.headline(row) : ""
                noteText: row ? ordersPage.note(row) : ""
                warningText: row ? row.warning : ""
                alarmActive: !!(escrow && (escrow.alarm || escrow.error))
                backupReminder: !!escrow && escrow.role !== "buyer" && primaryBarActions.some(function(a) { return a.verb === "backup" })
                showPayment: row && !row.duplicate ? (escrow ? ordersPage.addressShown(escrow) : ordersPage.payable(order)) : false
                paymentAddress: escrow ? escrow.address : (order && order.pay_address ? order.pay_address : "")
                paymentAmount: !escrow ? (order && order.pay_amount ? order.pay_amount : "")
                    : (escrow.role === "buyer" && escrow.phase === "awaiting_deposit" ? escrow.amount : "")
                hasShipping: shipping
                autoShowShipping: autoShip
                shippingAddress: shipping ? ordersPage.shippingText(order.shipping_address) : ""
                trackingText: order && order.tracking && (row.shipped || expanded) ? order.tracking : ""
                actionList: row ? row.actions : []
                detailItems: row ? ordersPage.cardItems(row) : []
                detailLines: row ? ordersPage.details(row) : []
                expanded: row ? ordersPage.isCardExpanded(row) : false

                onActionRequested: if (row) ordersPage.perform(row, verb)
                onExpandedToggled: {
                    if (!row) return
                    _scrollOnExpand = nowExpanded
                    ordersPage.toggleCardExpanded(row, nowExpanded)
                }
            }
        }
    }
}
