import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import FontAwesome 1.0
import neroshop 1.0
import neroshop.CurrencyExchangeRates 1.0
import neroshop.ListingsModel 1.0
import "../components" as C
import "../components/PriceFormat.js" as PriceFormat

Page {
    id: page
    background: Rectangle { color: "transparent" }
    readonly property bool stacked: width <= 1024
    readonly property string fiat: PriceFormat.preferredFiat(Settings.getString("preferred_currency"), "", Backend)
    property bool escrowEnabled: false
    readonly property bool multipleSellers: summary.groups.length > 1
    // Named and numbered like PaymentOption
    readonly property var options: [
        { name: "Escrow", text: qsTr("Escrow with an arbiter"),
          summary: page.multipleSellers ? qsTr("An arbiter can help you settle disputes with each seller.")
              : qsTr("An arbiter can help you and the seller settle a dispute.") },
        { name: "Multisig", text: qsTr("Escrow without an arbiter"),
          summary: page.multipleSellers ? qsTr("For each order, you and that seller must both sign for a payout or refund.")
              : qsTr("You and the seller must both sign for a payout or refund.") },
        { name: "Finalize", text: page.multipleSellers ? qsTr("Pay the sellers directly")
              : qsTr("Pay the seller directly"),
          summary: page.multipleSellers ? qsTr("Each seller gets your payment before shipping.")
              : qsTr("The seller gets your payment before shipping.") }
    ]
    property var choice: null
    property int option: -1
    property bool attempted: false
    property bool busy: false
    property bool addressTooLong: false
    property string result: ""
    property var outcomes: []
    property string expiredKey: ""
    property var changes: Object.create(null)
    property var items: []
    property bool suspended: false
    readonly property bool placed: result === "ok"
    readonly property bool empty: !User.logged || items.length === 0
    readonly property bool canSubmit: !empty && !busy && !placed && !suspended && !summary.issue && !settling.running
        && option >= 0 && (option === 0 || riskAccepted.checked)
    onOptionChanged: riskAccepted.checked = false

    CartListings {
        id: listings
        objectName: "cartListings"
    }
    Connections {
        target: C.CheckoutSession
        function onGenerationChanged() {
            page.reset()
            page.refresh()
        }
    }
    Connections {
        target: User
        function onCartQuantityChanged() {
            // A change before dispatch invalidates the review. The synchronous
            // checkout itself also emits this signal before returning its result.
            if (send.running) {
                send.stop()
                send.address = ""
                page.busy = false
            }
            if (!page.busy && !page.suspended) page.refresh()
        }
    }
    Component.onCompleted: refresh()
    StackView.onDeactivating: {
        suspended = true
        send.stop()
        send.address = ""
        loadChoice.stop()
        busy = false
        fields.model = []
        listings.keys = []
    }
    StackView.onActivating: if (suspended) {
        suspended = false
        refresh()
    }

    function reset() {
        send.stop()
        send.address = ""
        settling.stop()
        busy = false
        attempted = false
        addressTooLong = false
        result = ""
        outcomes = []
        option = -1
        fields.model = []
        scroll.contentY = 0
    }

    function refresh() {
        loadChoice.stop()
        if (suspended) return
        const account = User.logged ? User.getId() : ""
        if (account !== C.CheckoutSession.owner) {
            C.CheckoutSession.reset()
            return
        }
        if (account !== listings.sessionKey) {
            listings.keys = []
            listings.sessionKey = account
        }
        items = account ? User.cartItems : []
        listings.keys = items.map(function(item) { return item.key })
        if (account && !placed && !fields.count) fields.model = addressFields
        expiredKey = ""
        changes = Object.create(null)
        choice = null
        escrowEnabled = User.logged && User.isEscrowEnabled()
        option = -1
        if (!empty) loadChoice.restart()
    }

    Timer {
        id: loadChoice
        interval: 50
        onTriggered: {
            const generation = C.CheckoutSession.generation
            const next = User.getPaymentChoice()
            if (generation !== C.CheckoutSession.generation || page.suspended) return
            page.choice = next
            if (page.choice.problem) return
            const saved = C.CheckoutSession.option
            const allowed = function(o) { return (page.escrowEnabled || o.name === "Finalize") && !page.choice.refused[o.name] }
            page.option = saved >= 0 && allowed(page.options[saved]) ? saved : page.options.findIndex(allowed)
        }
    }

    function reason(code) {
        switch (code) {
        case "stock": return qsTr("There isn’t enough stock. Update the quantity in your cart.")
        case "unavailable": return qsTr("A listing is no longer available. Remove it from your cart.")
        case "rate": return qsTr("An exchange rate is missing. Wait for rates to update and try again.")
        case "wallet": return qsTr("Open your wallet before placing an order.")
        case "node": return qsTr("Connect your wallet to a node first.")
        case "sync": return qsTr("Wait for your wallet to finish syncing, then try again.")
        case "network": return qsTr("The connection to neroshop was lost. Reconnect and try again.")
        case "seller": return multipleSellers ? qsTr("We couldn’t verify a seller’s encryption key. Try again later.")
            : qsTr("We couldn’t verify the seller’s encryption key. Try again later.")
        case "payment": return escrowEnabled ? qsTr("The payment options changed. Review your selection.")
            : qsTr("A listing couldn’t be verified. Check your cart.")
        case "changed": return multipleSellers ? qsTr("Your orders changed. Check the highlighted items, then click Place orders again.")
            : qsTr("Your order changed. Check the highlighted items, then click Place order again.")
        case "address": return qsTr("Check your shipping address and shorten it if needed.")
        case "loading": return qsTr("Checking prices and stock…")
        default: return result !== "partial" && multipleSellers
            ? qsTr("Orders not confirmed. We couldn’t find out why. Check Orders before trying again.")
            : qsTr("Order not confirmed. We couldn’t find out why. Check Orders before trying again.")
        }
    }

    readonly property var summary: {
        const tick = CurrencyExchangeRatesProvider.reevaluate
        const data = listings.listings, states = listings.states
        let groups = [], bySeller = Object.create(null), reviewed = []
        let total = 0, issue = "", count = 0
        for (const item of items) {
            const id = item.seller_id, key = item.key, listing = data[key] || {}
            let group = bySeller[id]
            if (!group) {
                group = { display: Backend.getDisplayNameByUserId(id) || id, items: [], total: 0, priced: true, subtotals: Object.create(null) }
                bySeller[id] = group
                groups.push(group)
            }
            const change = changes[key]
            const quote = change || listing
            const price = Number(quote.price), stock = Number(quote.quantity)
            const currency = String(quote.currency || "")
            const rate = currency.toUpperCase() === "XMR" ? 1 : currency ? CurrencyExchangeRates.getXmrPrice(currency) : 0
            const qty = item.quantity
            let problem = ""
            if (key === expiredKey || states[key] === "unavailable") problem = "unavailable"
            else if (states[key] === "unknown") problem = "unknown"
            else if (states[key] !== "ready") problem = "loading"
            else if (listing.seller_id !== id || !(price > 0) || !isFinite(price) ||
                     !currency || !isFinite(stock) || !(qty > 0)) problem = "unknown"
            else if (stock < qty) problem = "stock"
            else if (!(rate > 0) || !isFinite(rate)) problem = "rate"
            issue = issue || problem
            const xmr = problem !== "unavailable" && price > 0 && rate > 0 ? price / rate : 0
            let note = ""
            if (problem === "stock") note = stock ? qsTr("Only %1 in stock").arg(stock) : qsTr("Out of stock")
            else if (problem === "rate") note = qsTr("%1 %2 each · XMR rate unavailable").arg(price).arg(currency)
            else if (problem === "unknown") note = qsTr("Couldn’t check this listing")
            else if (problem === "unavailable") note = qsTr("Listing expired")
            else if (problem) note = reason(problem)
            else if (change) note = change.note
            const photos = listing.product_images
            group.items.push({
                key: key, title: listing.product_name || item.name, quantity: qty, xmr: xmr,
                highlight: key === expiredKey || (!!change && change.first), note: note,
                listing: listing, image: photos && photos.length ? photos[0].name : listing.product_thumbnail || ""
            })
            reviewed.push({ key: key, seller_id: id, quantity: qty, stock: stock, price: price, currency: currency,
                            rate: rate, listing_uuid: listing.listing_uuid, product_name: listing.product_name })
            count += qty
            if (problem) group.priced = false
            // Match Order's arithmetic: sum in the listing currency before conversion.
            if (!problem) {
                if (!group.subtotals[currency]) group.subtotals[currency] = { amount: 0, rate: rate }
                group.subtotals[currency].amount += qty * price
            }
        }
        for (const seller of groups) {
            for (const code of Object.keys(seller.subtotals).sort()) {
                const part = seller.subtotals[code]
                seller.total += part.amount / part.rate
            }
            // Each seller receives a separate order rounded to whole piconero.
            seller.total = Math.round(seller.total * 1e12) / 1e12
            if (!isFinite(seller.total)) {
                seller.priced = false
                issue = issue || "unknown"
            }
            total += seller.total
        }
        return { groups: groups, reviewed: reviewed, total: total, count: count, issue: issue }
    }

    readonly property var addressFields: [
        ["name", qsTr("Full name")], ["address", qsTr("Street address")],
        ["apt_number", qsTr("Apt, suite, unit (optional)"), true], ["city", qsTr("City")],
        ["state", qsTr("State or province (optional)"), true], ["zip_code", qsTr("Postal code")],
        ["country", qsTr("Country")]
    ]
    function shipping() {
        let address = {}
        for (let i = 0; i < fields.count; ++i) {
            const field = fields.itemAt(i)
            if (field.missing) {
                field.input.forceActiveFocus()
                scroll.reveal(field)
                return ""
            }
            address[field.input.objectName] = field.input.text.trim()
        }
        const json = JSON.stringify(address)
        // Two RSA blocks, 470 UTF-8 bytes apiece (order_seal).
        try {
            addressTooLong = encodeURIComponent(json).replace(/%../g, "x").length > 940
        } catch (_) {
            addressTooLong = true
        }
        if (addressTooLong) {
            scroll.reveal(shippingHint)
            return ""
        }
        return json
    }

    function submit() {
        if (!canSubmit) return
        attempted = true
        const address = shipping()
        if (!address) return
        send.address = address
        send.paymentOption = option
        send.reviewed = summary.reviewed
        busy = true
        send.start()
    }

    // A double-click must never accept a new price or retry an unconfirmed order.
    Timer { id: settling; interval: Qt.styleHints.mouseDoubleClickInterval }

    // Paint the disabled button before entering the synchronous wallet call.
    Timer {
        id: send
        property var reviewed
        property string address
        property int paymentOption
        interval: 80
        onTriggered: {
            const generation = C.CheckoutSession.generation
            const note = address
            address = ""
            if (!note || paymentOption !== page.option || page.empty || page.summary.issue || page.suspended || listings.sessionKey !== User.getId()) {
                page.busy = false
                return
            }
            let reply
            try {
                reply = User.checkout(note, paymentOption, reviewed)
            } catch (_) {
                reply = { code: "unknown" }
            }
            if (generation !== C.CheckoutSession.generation || page.suspended) return
            settling.restart()
            page.busy = false
            page.result = reply.code || "unknown"
            page.outcomes = reply.sellers || []
            if (page.placed) {
                C.CheckoutSession.draft = {}
                C.CheckoutSession.option = -1
                fields.model = []
            } else if (page.result === "partial" || page.result === "payment") {
                page.refresh()
            } else if (page.result === "unavailable") {
                summaryView.revealPending = true
                page.expiredKey = reply.key
            } else if (reply.changes && reply.changes.length) {
                const updated = Object.create(null)
                for (const key in page.changes) {
                    updated[key] = page.changes[key]
                    updated[key].first = false
                }
                for (const row of reply.changes) {
                    const before = reviewed.find(function(r) { return r.key === row.key })
                    if (!before) continue
                    const notes = []
                    if (row.price !== before.price || row.currency !== before.currency)
                        notes.push(qsTr("Price %1 %2 → %3 %4").arg(before.price).arg(before.currency).arg(row.price).arg(row.currency))
                    if (row.quantity !== before.stock)
                        notes.push(qsTr("Stock %1 → %2").arg(before.stock).arg(row.quantity))
                    updated[row.key] = { price: row.price, currency: row.currency, quantity: row.quantity,
                        first: row.key === reply.changes[0].key,
                        note: notes.length ? notes.join(" · ") : qsTr("Exchange rate updated") }
                }
                summaryView.revealPending = true
                page.changes = updated
                if (page.summary.issue === "rate") page.result = ""
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 18
        spacing: page.stacked ? 8 : 12
        RowLayout {
            Layout.fillWidth: true
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: qsTr("Checkout")
                    font.pointSize: 17
                    font.bold: true
                    color: C.Style.textColor
                    Accessible.role: Accessible.Heading
                }
                Text {
                    visible: !page.empty && !page.placed
                    text: page.summary.count === 1 ? qsTr("1 item · 1 order")
                        : qsTr("%1 items · One order per seller").arg(page.summary.count)
                    font.pointSize: 9.5
                    color: C.Style.mutedTextColor
                }
            }
            Item { Layout.fillWidth: true }
            C.ActionButton {
                text: qsTr("Back to cart")
                compact: true
                visible: !page.placed
                enabled: !page.busy
                onClicked: pageStack.goBack()
            }
        }
        Item {
            visible: page.empty || page.placed
            Layout.fillWidth: true
            Layout.fillHeight: true
            C.SectionCard {
                anchors.centerIn: parent
                width: Math.min(440, parent.width)
                cardPadding: 24
                title: !page.placed ? (User.logged ? qsTr("Your cart is empty") : qsTr("Sign in to check out"))
                    : page.outcomes.length > 1 ? qsTr("%1 orders placed.").arg(page.outcomes.length) : qsTr("Order placed.")
                Text {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: C.Style.mutedTextColor
                    font.pointSize: 10
                    text: {
                        if (!User.logged) return qsTr("Open your wallet to load your cart.")
                        if (!page.placed) return qsTr("Add items to your cart before checking out.")
                        const multiple = page.outcomes.length > 1
                        if (page.option === 2) return multiple
                            ? qsTr("Go to Orders for each seller’s address and the exact amount to pay.") + " "
                                + qsTr("Wait for each order’s payment address. Sellers may need to come online or update the app. Do not pay yet.")
                            : qsTr("Wait for the seller’s payment address in Orders. The seller may need to come online or update the app. Do not pay yet.")
                        return multiple ? qsTr("Open escrow for each order in Orders. Wait for its payment address before you pay.")
                            : qsTr("Open escrow in Orders. Wait for the payment address before you pay.")
                    }
                }
                C.ActionButton {
                    visible: User.logged
                    variant: "primary"
                    text: page.placed ? qsTr("View orders") : qsTr("Browse Home")
                    onClicked: pageStack.pushPage(page.placed ? "qrc:/qml/pages/subpages/OrdersPage.qml" : "qrc:/qml/pages/HomePage.qml", StackView.Immediate)
                }
            }
        }
        Item {
            id: area
            visible: !page.empty && !page.placed
            Layout.fillWidth: true
            Layout.fillHeight: true
            readonly property real rightWidth: page.stacked ? width : Math.round(width * 0.45)
            Flickable {
                id: scroll
                objectName: "checkoutScroll"
                width: page.stacked ? area.width : area.width - area.rightWidth - 16
                height: page.stacked ? footer.y - 10 : area.height
                contentWidth: width
                contentHeight: form.height + (page.stacked ? summaryView.height + 12 : 0)
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                ScrollBar.vertical: ScrollBar {}
                function reveal(item) {
                    const top = item.mapToItem(contentItem, 0, 0).y
                    if (top < contentY || top + item.height > contentY + height)
                        contentY = Math.max(0, Math.min(top - 12, contentHeight - height))
                }

                Column {
                    id: form
                    width: scroll.width
                    spacing: 12
                    enabled: !page.busy
                    C.SectionCard {
                        width: form.width
                        title: qsTr("Shipping address")
                        cardPadding: page.stacked ? 12 : 16
                        contentSpacing: page.stacked ? 6 : 10
                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: 14
                            rowSpacing: page.stacked ? 6 : 10
                            Repeater {
                                id: fields
                                model: []
                                ColumnLayout {
                                    id: field
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    Layout.alignment: Qt.AlignTop
                                    Layout.columnSpan: index === 0 ? 2 : 1
                                    spacing: 4
                                    property alias input: editor
                                    readonly property bool missing: !modelData[2] && !editor.text.trim()
                                    readonly property bool invalid: page.attempted && missing
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Text {
                                            Layout.fillWidth: true
                                            text: modelData[1]
                                            font.pointSize: 9.5
                                            color: C.Style.mutedTextColor
                                            wrapMode: Text.Wrap
                                        }
                                        Text {
                                            visible: field.invalid
                                            color: C.Style.errorTextColor
                                            text: qsTr("Required")
                                            font.pointSize: 9
                                        }
                                    }
                                    TextField {
                                        id: editor
                                        objectName: modelData[0]
                                        Layout.fillWidth: true
                                        Layout.minimumWidth: 0
                                        implicitHeight: page.stacked ? 32 : 35
                                        leftPadding: 10
                                        rightPadding: 10
                                        selectByMouse: true
                                        inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText
                                        font.pointSize: 10.5
                                        color: C.Style.textColor
                                        Accessible.name: modelData[1]
                                        text: C.CheckoutSession.draft[objectName] || ""
                                        onTextChanged: {
                                            C.CheckoutSession.draft[objectName] = text
                                            page.addressTooLong = false
                                        }
                                        onActiveFocusChanged: if (activeFocus) scroll.reveal(field)
                                        background: Rectangle {
                                            radius: 4
                                            color: C.Style.darkTheme ? C.Style.getColorsFromTheme()[0] : "#ffffff"
                                            border.width: editor.activeFocus ? 2 : 1
                                            border.color: field.invalid ? C.Style.errorColor
                                                : editor.activeFocus ? C.Style.linkHoverColor : C.Style.borderColor
                                        }
                                    }
                                }
                            }
                        }
                        Text {
                            id: shippingHint
                            Layout.fillWidth: true
                            text: page.addressTooLong ? qsTr("Shorten your address so it fits in each encrypted order.")
                                : qsTr("Your address is encrypted for each seller.")
                            wrapMode: Text.Wrap
                            color: page.addressTooLong ? C.Style.errorTextColor : C.Style.mutedTextColor
                            font.pointSize: 9.5
                        }
                    }
                    C.SectionCard {
                        width: form.width
                        title: !page.choice ? qsTr("Checking payment options…") : qsTr("Payment · Monero (XMR)")
                        contentSpacing: 7
                        Repeater {
                            model: page.escrowEnabled && page.choice && !page.placed ? page.options : []
                            C.RadioButton {
                                id: method
                                objectName: "payment" + index
                                readonly property string refusal: page.choice.refused[modelData.name] || ""
                                readonly property string detail: !refusal ? modelData.summary
                                    : refusal === "no arbiter is configured" ? qsTr("Unavailable — %1. Add one in Settings.").arg(refusal)
                                    : qsTr("Unavailable — %1").arg(refusal)
                                Layout.fillWidth: true
                                padding: 9
                                leftPadding: 16
                                hoverEnabled: true
                                enabled: !page.choice.problem && !refusal
                                text: modelData.text
                                Accessible.name: text
                                Accessible.description: page.choice.problem || detail
                                autoExclusive: false
                                checked: page.option === index
                                onClicked: {
                                    page.option = index
                                    C.CheckoutSession.option = index
                                    checked = Qt.binding(function() { return page.option === index })
                                }
                                onActiveFocusChanged: if (activeFocus) scroll.reveal(this)
                                color: C.Style.linkHoverColor
                                innerColor: "transparent"
                                borderColor: checked ? C.Style.linkHoverColor : C.Style.mutedTextColor
                                background: Rectangle {
                                    radius: 5
                                    color: !method.enabled ? "transparent" : !method.checked ? C.Style.surfaceAltColor
                                        : C.Style.darkTheme ? C.Style.neroshopPurpleShadedColor : "#f3effd"
                                    border.color: !method.enabled ? C.Style.borderColor
                                        : method.visualFocus ? C.Style.textColor : C.Style.linkHoverColor
                                    border.width: method.visualFocus ? 3 : method.checked ? 2 : (!method.enabled || method.hovered) ? 1 : 0
                                }
                                contentItem: ColumnLayout {
                                    spacing: 3
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 30
                                        font.bold: true
                                        font.pointSize: 10.5
                                        color: enabled ? C.Style.textColor : C.Style.mutedTextColor
                                        text: method.text
                                        wrapMode: Text.Wrap
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 30
                                        font.pointSize: 9.5
                                        color: C.Style.mutedTextColor
                                        textFormat: Text.PlainText // The reason can include a product name.
                                        text: method.detail
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }
                        }
                        Label {
                            visible: !page.escrowEnabled && !!(page.choice && page.choice.refused.Finalize)
                            font.pointSize: 10
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: C.Style.textColor
                            text: qsTr("Enable escrow in Settings, then sign in again.")
                        }
                        Label {
                            // The arbiter refusal hides whether the listing accepts escrow with an arbiter, so it counts as a maybe.
                            objectName: "escrowOffHint"
                            visible: !page.escrowEnabled && !page.placed && page.option === 2 && !!page.choice
                                && (!page.choice.refused.Multisig || !/^not accepted/.test(page.choice.refused.Escrow || ""))
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: C.Style.textColor
                            font.pointSize: 10
                            text: (page.multipleSellers ? qsTr("Escrow is turned off, so you can only pay the sellers directly.")
                                : qsTr("Escrow is turned off, so you can only pay the seller directly."))
                                + " " + qsTr("To see the escrow options, turn it on in Settings → Escrow, then sign out and in again before you order.")
                        }
                        Label {
                            visible: page.option >= 0
                            Layout.fillWidth: true
                            Layout.topMargin: 4
                            wrapMode: Text.Wrap
                            color: C.Style.textColor
                            font.bold: true
                            font.pointSize: 10
                            text: page.option === 2 ? qsTr("Direct payments have no escrow protection.")
                                                            : qsTr("Escrow is experimental. Use test funds only.")
                        }
                        Label {
                            visible: page.option >= 0
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: C.Style.textColor
                            font.pointSize: 10
                            text: {
                                if (page.option === 2) return page.multipleSellers
                                    ? qsTr("You can’t reverse these payments. Only pay sellers you trust.")
                                    : qsTr("You can’t reverse the payment. Only pay a seller you trust.")
                                if (page.option === 1) return page.multipleSellers
                                    ? qsTr("For each order, the money can stay locked forever if either party disappears or refuses to sign.")
                                    : qsTr("If either of you disappears or refuses to sign, the money can stay locked forever.")
                                return qsTr("Any two of the three participants can move the funds. Choose an arbiter you trust.")
                            }
                        }
                        Label {
                            visible: page.escrowEnabled && (page.option === 0 || page.option === 1)
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            color: C.Style.textColor
                            font.pointSize: 9.5
                            text: page.option === 0
                                ? qsTr("The arbiter gets 0.5% of each fully funded order, even without a dispute. This fee and the network fee come out of the payout or refund.")
                                : qsTr("The network fee comes out of the payout or refund.")
                        }
                        CheckBox {
                            id: riskAccepted
                            objectName: "riskAccepted"
                            Layout.fillWidth: true
                            visible: page.option === 1 || page.option === 2
                            text: page.option === 1 ? qsTr("I accept that the money can be locked forever")
                                : page.multipleSellers ? qsTr("I trust these sellers and accept the risk")
                                : qsTr("I trust this seller and accept the risk")
                            Accessible.name: text
                            spacing: 10
                            leftPadding: 0
                            onActiveFocusChanged: if (activeFocus) scroll.reveal(this)
                            indicator: Rectangle {
                                implicitWidth: 20
                                implicitHeight: 20
                                anchors.verticalCenter: parent.verticalCenter
                                radius: 4
                                color: riskAccepted.checked ? C.Style.linkHoverColor : C.Style.surfaceColor
                                border.color: riskAccepted.visualFocus ? C.Style.textColor : C.Style.linkHoverColor
                                border.width: riskAccepted.visualFocus ? 3 : 1
                                Text {
                                    anchors.centerIn: parent
                                    visible: riskAccepted.checked
                                    text: "✓"
                                    color: C.Style.darkTheme ? "#21212b" : "white"
                                    font.bold: true
                                }
                            }
                            contentItem: Text {
                                leftPadding: riskAccepted.indicator.width + riskAccepted.spacing
                                verticalAlignment: Text.AlignVCenter
                                wrapMode: Text.Wrap
                                font.pointSize: 10
                                color: C.Style.textColor
                                text: riskAccepted.text
                            }
                        }
                    }
                }
            }
            Flickable {
                id: summaryView
                property bool revealPending: false
                parent: page.stacked ? scroll.contentItem : area
                x: page.stacked ? 0 : area.width - width
                y: page.stacked ? form.height + 12 : 0
                width: page.stacked ? form.width : area.rightWidth
                height: page.stacked ? contentHeight : Math.min(contentHeight, Math.max(0, area.height - footer.height - 12))
                contentWidth: width
                contentHeight: summaryCard.height
                clip: true
                interactive: !page.stacked
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                C.CheckoutSummary {
                    id: summaryCard
                    implicitWidth: summaryView.width
                    preferredFiat: page.fiat
                    groups: page.summary.groups
                    compact: page.stacked
                    onShowChange: Qt.callLater(function() {
                        if (!row || !summaryView.revealPending) return
                        summaryView.revealPending = false
                        if (page.stacked) scroll.reveal(row)
                        else summaryView.contentY = Math.max(0, Math.min(row.mapToItem(summaryCard, 0, 0).y - 44,
                                                                          summaryView.contentHeight - summaryView.height))
                    })
                }
            }
            C.SectionCard {
                id: footer
                implicitWidth: area.rightWidth
                x: area.width - width
                y: page.stacked ? area.height - height : summaryView.height + 12
                cardPadding: page.stacked ? 10 : 14
                Flickable {
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(128, contentHeight)
                    contentWidth: width
                    contentHeight: feedback.height
                    visible: !!feedback.text && !page.busy
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    C.NoticeBanner {
                        id: feedback
                        objectName: "checkoutFeedback"
                        width: parent.width
                        readonly property bool needsReview: page.option > 0 && !riskAccepted.checked
                            && !page.result && !page.summary.issue && !retry
                        tone: needsReview || page.result === "changed" || page.result === "partial" || page.summary.issue === "loading" ? "warning" : "error"
                        iconText: FontAwesome.circleExclamation
                        text: {
                            if (needsReview) return qsTr("Review the payment risks before placing your order.")
                            if (page.result === "partial") {
                                const statuses = page.outcomes.map(function(o) {
                                    const label = Backend.getDisplayNameByUserId(o.seller_id) || o.seller_id
                                    const name = label.length > 36 ? label.slice(0, 12) + "…" + label.slice(-12) : label
                                    return o.code === "ok" ? qsTr("%1 · Order placed").arg(name)
                                        : qsTr("%1 · In cart. %2").arg(name).arg(page.reason(o.code))
                                })
                                if (page.choice && page.choice.problem) statuses.push(page.choice.problem)
                                return statuses.join("\n")
                            }
                            if (page.choice && page.choice.problem) return page.choice.problem
                            if (page.summary.issue === "unknown") return qsTr("We couldn’t check every listing. Try again.")
                            const code = page.summary.issue || page.result
                            return code ? page.reason(code) : ""
                        }
                        readonly property bool retry: !!(page.choice && page.choice.problem) || page.summary.issue === "unknown"
                        actionText: needsReview ? qsTr("Review payment") : retry ? qsTr("Retry") : page.result === "partial" || page.result === "unknown" ? qsTr("View orders") : ""
                        actionVariant: "secondary"
                        onActionClicked: {
                            if (needsReview) {
                                riskAccepted.forceActiveFocus()
                                scroll.reveal(riskAccepted)
                            } else if (retry) {
                                page.refresh()
                                listings.refresh()
                            } else {
                                pageStack.pushPage("qrc:/qml/pages/subpages/OrdersPage.qml", StackView.Immediate)
                            }
                        }
                    }
                }
                GridLayout {
                    id: totalRow
                    // The button moves below the total when both don't fit side by side.
                    readonly property bool wrapped: !page.summary.issue
                        && total.primaryWidth + 220 + columnSpacing > area.rightWidth - 2 * footer.cardPadding
                    Layout.fillWidth: true
                    columns: wrapped ? 1 : 2
                    columnSpacing: 12
                    rowSpacing: 8
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        Text {
                            Layout.fillWidth: true
                            text: page.summary.issue ? qsTr("Total unavailable")
                                : page.multipleSellers ? qsTr("Combined total") : qsTr("Order total")
                            font.pointSize: 10
                            font.bold: true
                            color: C.Style.mutedTextColor
                        }
                        C.PriceDisplay {
                            id: total
                            Layout.fillWidth: true
                            visible: !page.summary.issue
                            amount: page.summary.total
                            currency: "XMR"
                            preferredFiat: page.fiat
                            emphasized: true
                        }
                    }
                    C.ActionButton {
                        objectName: "placeOrder"
                        Layout.preferredWidth: page.stacked ? 220 : 184
                        Layout.fillWidth: totalRow.wrapped
                        implicitHeight: 44
                        variant: "primary"
                        enabled: page.canSubmit
                        text: page.multipleSellers
                            ? (page.busy ? qsTr("Placing orders…") : qsTr("Place orders"))
                            : (page.busy ? qsTr("Placing order…") : qsTr("Place order"))
                        Accessible.name: text
                        onClicked: page.submit()
                    }
                }
            }
        }
    }
}
