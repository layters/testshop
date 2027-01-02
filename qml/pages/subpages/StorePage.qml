import QtQml 2.12 // Instantiator
import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import QtGraphicalEffects 1.12 // ColorOverlay
import Qt.labs.platform 1.1 // FileDialog

import FontAwesome 1.0

//import neroshop.namespace 1.0
import neroshop.ListingsModel 1.0

import "../../components" as NeroshopComponents

Page {
    id: sellerHub
    background: Rectangle {
        color: "transparent"
    }

    // Orders, listings and reviews are written by strangers, so every Text that shows them is plain text
    property var orders: []
    property var escrows: []
    property var saleStatuses: ({}) // set by the seller
    property var products: []
    property var storeRatings: []
    property var productReviews: []
    readonly property var reviews: storeRatings.concat(productReviews).sort(function(a, b) { return time(b.timestamp) - time(a.timestamp) })
    property bool ordersLoaded: false
    property bool productsLoaded: false
    property bool reviewsLoaded: false

    readonly property bool dark: NeroshopComponents.Style.darkTheme
    // Look of the page. Style has no token on main yet for the ones with a colour written out
    readonly property color textColor: NeroshopComponents.Style.textColor
    readonly property color subColor: NeroshopComponents.Style.mutedTextColor
    readonly property color accentColor: NeroshopComponents.Style.linkColor
    readonly property color goodColor: NeroshopComponents.Style.successColor
    readonly property color warnColor: NeroshopComponents.Style.errorTextColor
    readonly property color cardColor: NeroshopComponents.Style.surfaceColor
    readonly property color panelColor: NeroshopComponents.Style.surfaceAltColor
    readonly property color borderColor: NeroshopComponents.Style.borderColor
    readonly property color lineColor: NeroshopComponents.Style.subtleBorderColor
    readonly property color inputColor: dark ? NeroshopComponents.Style.getColorsFromTheme()[0] : "#ffffff"
    readonly property color focusColor: dark ? "#c4b8e8" : "#2f2259"
    readonly property color errorColor: dark ? "#f27474" : "#8c1616"
    readonly property color primaryHoverColor: dark ? "#7867a3" : "#5c4d84"
    readonly property color starColor: dark ? "#f2b84b" : "#8f5b00"
    readonly property int pageMargin: width < 1024 ? 12 : 18
    // Gives an EscrowButton the compact look of the ActionButton that comes with the shopping pages
    function skin(button) {
        button.compact = true
        button.horizontalPadding = 10
        button.font.pixelSize = 12
        button.font.weight = Qt.binding(function() { return button.highlighted ? Font.Bold : Font.Normal })
        button.contentItem.color = Qt.binding(function() { return !button.enabled ? subColor : button.highlighted ? "#ffffff" : button.ink })
        button.background.radius = 4
        button.background.color = Qt.binding(function() {
            if (button.highlighted) return button.hovered ? primaryHoverColor : NeroshopComponents.Style.neroshopPurpleColor
            return button.hovered || button.down ? panelColor : "transparent"
        })
        button.background.border.color = Qt.binding(function() { return button.visualFocus ? focusColor : button.highlighted ? "transparent" : borderColor })
        button.background.border.width = Qt.binding(function() { return button.visualFocus ? 2 : 1 })
    }

    // Incoming orders with their status, newest first. Their group is "open", "completed" or "cancelled"
    readonly property var customerOrders: {
        const byRef = Object.create(null)
        for (const e of escrows) if (e.role === "seller") byRef[e.order_id] = e
        const result = []
        for (const o of orders) {
            if (o.role !== "seller") continue
            const ref = o.id + "@" + o.customer_id // the same reference as on the orders page
            result.push(Object.assign({}, o, { ref: ref, tracked: !!byRef[ref] }, orderStatus(saleStatuses[ref], byRef[ref], o)))
            delete byRef[ref]
        }
        for (const ref in byRef) { // the order itself could not be downloaded
            const parts = ref.split("@")
            result.push(Object.assign({ ref: ref, tracked: true, id: parts[0], customer_id: parts[1] || "", created_at: "", total: byRef[ref].amount, items: [] },
                                      orderStatus("", byRef[ref], {})))
        }
        return result.sort(function(a, b) { return time(b.created_at) - time(a.created_at) })
    }
    readonly property string reputation: storeRatings.length > 0 ? Backend.getSellerReputation(storeRatings) + "%" : "-"
    readonly property var sales: customerOrders.filter(function(o) { return o.group !== "cancelled" })
    readonly property int completedSales: ordersIn("completed").length
    readonly property int soldOutProducts: products.filter(function(product) { return product.quantity <= 0 }).length
    readonly property var productsByKey: {
        const result = Object.create(null)
        for (const product of products) result[product.key] = product
        return result
    }
    readonly property var bestSellers: {
        const sold = Object.create(null)
        for (const o of sales) for (const item of o.items) {
            if (productsByKey[item.listing_key] && item.quantity > 0) sold[item.listing_key] = (sold[item.listing_key] || 0) + item.quantity
        }
        return Object.keys(sold).sort(function(a, b) { return sold[b] - sold[a] }).map(function(key) {
            return { product: productsByKey[key], quantity: sold[key] }
        })
    }

    readonly property var saleStatusChoices: [
        { status: "New", text: qsTr("New"), color: accentColor, group: "open" },
        { status: "Paid", text: qsTr("Paid"), color: goodColor, group: "open" },
        { status: "Shipped", text: qsTr("Shipped"), color: goodColor, group: "open" },
        { status: "Completed", text: qsTr("Completed"), color: goodColor, group: "completed" },
        { status: "Refunded", text: qsTr("Refunded"), color: subColor, group: "cancelled" },
        { status: "Cancelled", text: qsTr("Cancelled"), color: subColor, group: "cancelled" }
    ]
    function ordersIn(group) {
        return group === "all" ? customerOrders : customerOrders.filter(function(o) { return o.group === group })
    }
    function setSaleStatus(ref, status) {
        if (!User.setSaleStatus(ref, status)) {
            messageBox.text = qsTr("The status could not be saved.")
            messageBox.open()
            return
        }
        keepPlace(function() { saleStatuses = User.getSaleStatuses() })
    }
    // A new list of orders starts at the top again
    function keepPlace(change) {
        const y = customerOrderList.contentY
        change()
        customerOrderList.forceLayout()
        customerOrderList.contentY = y
        customerOrderList.returnToBounds()
    }

    // In whole piconero, so that the sum is exact
    function piconero(value) {
        const parts = value.split(".")
        return Number(parts[0]) * 1e12 + Number(((parts[1] || "") + "000000000000").slice(0, 12))
    }
    function xmr(piconeros) {
        return amount(Math.floor(piconeros / 1e12) + "." + ("00000000000" + piconeros % 1e12).slice(-12))
    }
    readonly property var salesPeriods: [
        { text: qsTr("7 days"), days: 7 },
        { text: qsTr("30 days"), days: 30 },
        { text: qsTr("12 months"), months: 12 }
    ]
    property int salesPeriod: 1
    // The sales of the chosen period, one bar for each day or month
    readonly property var salesStats: {
        const period = salesPeriods[salesPeriod], now = new Date(), count = period.days || period.months
        const start = function(i) {
            return period.days ? new Date(now.getFullYear(), now.getMonth(), now.getDate() - count + 1 + i)
                               : new Date(now.getFullYear(), now.getMonth() - count + 1 + i, 1)
        }
        const bars = [], customers = Object.create(null)
        for (let i = 0; i < count; i++) bars.push({
            from: start(i).getTime(), to: start(i + 1).getTime(), orders: 0, piconero: 0,
            text: Qt.formatDate(start(i), period.days ? "MMM d" : "MMM yyyy"), shortText: Qt.formatDate(start(i), period.days ? "MMM d" : "MMM")
        })
        let orders = 0, items = 0, total = 0
        for (const o of sales) {
            const t = time(o.created_at)
            const bar = bars.find(function(b) { return t >= b.from && t < b.to })
            if (!bar) continue
            const value = piconero(o.total)
            bar.orders++
            bar.piconero += value
            orders++
            total += value
            customers[o.customer_id] = true
            for (const item of o.items) items += Math.max(0, item.quantity)
        }
        return { bars: bars, orders: orders, items: items, value: xmr(total), customers: Object.keys(customers).length,
                 most: bars.reduce(function(most, b) { return Math.max(most, b.orders) }, 0) }
    }

    // What buyer and seller told each other about the delivery. It goes before what only the seller noted
    function delivery(o) {
        return { shipped: "Shipped", completed: "Completed", refunded: "Refunded" }[o.shippingStatus] || ""
    }
    function orderStatus(saved, e, o) {
        function result(text, color, group) { return { statusText: text, statusColor: color, group: group || "open" } }
        function choice(status) { return saleStatusChoices.find(function(c) { return c.status === status }) }
        if (!e) {
            let known = choice(saved)
            if (delivery(o) && (!known || known.group === "open")) known = choice(delivery(o))
            if (known) return result(known.text, known.color, known.group)
            switch (o.direct) { // from the wallet
            case "unpaid": return result(qsTr("Awaiting payment"), subColor)
            case "partial": return result(qsTr("Partly paid"), subColor)
            case "pending": return result(qsTr("Payment pending"), subColor)
            case "paid": return result(qsTr("Paid"), goodColor)
            case "conflict":
            case "missing": return result(qsTr("Needs attention"), warnColor)
            }
            known = choice(o.status)
            return known ? result(known.text, known.color, known.group) : result(o.status, accentColor)
        }
        // The state says who got the money, also once the escrow wallet is closed
        const refunded = /\((Refund to|Ruling for) the buyer\)/.test(e.state)
        if (e.stage === "declined") return result(qsTr("Declined"), subColor, "cancelled")
        if (e.alarm) return result(qsTr("Stopped"), warnColor, "cancelled")
        if (e.error || e.needs_confirmation) return result(qsTr("Needs attention"), warnColor)
        if (e.stage === "offered") return result(qsTr("Escrow offered"), accentColor)
        if (delivery(o) === "Shipped" && (e.phase === "funded" || e.phase === "releasing")) return result(qsTr("Shipped"), goodColor)
        if (e.hint === "ship") return result(qsTr("Ready to ship"), goodColor)
        switch (e.phase) {
        case "awaiting_deposit": return result(qsTr("Awaiting payment"), subColor)
        case "partly_funded": return result(qsTr("Partly paid"), subColor)
        case "deposit_missing": return result(qsTr("Deposit missing"), warnColor)
        case "funded": return result(qsTr("Paid"), goodColor)
        case "disputed":
        case "ruling": return result(qsTr("Dispute"), warnColor)
        case "refunding": return result(qsTr("Refunding"), warnColor)
        case "releasing":
        case "signed_away":
        case "broadcasting": return result(qsTr("Payout pending"), subColor)
        case "settled":
            if (refunded) return e.finished ? result(qsTr("Refunded"), subColor, "cancelled") : result(qsTr("Refunding"), warnColor)
            return e.finished ? result(qsTr("Completed"), goodColor, "completed") : result(qsTr("Payout pending"), subColor)
        }
        return result(qsTr("Escrow starting"), subColor)
    }
    function time(timestamp) {
        return new Date(timestamp || "").getTime() || 0
    }
    function date(timestamp) {
        return time(timestamp) ? Qt.formatDate(new Date(timestamp), "MMM d, yyyy") : ""
    }
    function amount(value) {
        // Keep all nonzero digits, even for amounts that don't fit in a double
        return value.indexOf(".") < 0 ? value : value.replace(/0+$/, "").replace(/\.$/, "")
    }
    function itemsText(items) {
        return items.map(function(item) {
            const product = productsByKey[item.listing_key]
            return qsTr("%1 × %2").arg(item.quantity).arg(product ? product.product_name : qsTr("(no longer listed)"))
        }).join("  ·  ")
    }
    function loadOrders() {
        orders = User.getOrders()
        escrows = User.isEscrowActive() ? User.getEscrows() : []
        saleStatuses = User.getSaleStatuses()
        ordersLoaded = true
    }
    function loadProducts() {
        products = User.inventory
        productsLoaded = true
    }
    function refresh() {
        User.refreshEscrows()
        loader.step = 0
        reviewsLoaded = false
    }

    // Reviews arrive in the background. The old ones stay until then
    SellerProfile {
        id: store
        onRatingsChanged: if (ratings.length > 0) sellerHub.storeRatings = ratings
    }
    Instantiator {
        id: productRatings
        model: sellerHub.products
        onObjectRemoved: Qt.callLater(sellerHub.collectProductReviews)
        ProductRatings {
            listingUuid: modelData.listing_uuid
            onRatingsChanged: Qt.callLater(sellerHub.collectProductReviews)
        }
    }
    function collectProductReviews() {
        let found = []
        for (let i = 0; i < productRatings.count; i++) {
            const product = products[i], item = productRatings.objectAt(i)
            if (product && item) found = found.concat(item.ratings.map(function(rating) {
                return Object.assign({ product_name: product.product_name }, rating)
            }))
        }
        productReviews = found
    }

    // These wait for the network, so they are loaded one after another once the page is shown
    Timer {
        id: loader
        property int step: 0
        property int tries: 0
        interval: 50
        repeat: true
        running: User.logged && !sellerHub.reviewsLoaded
        onTriggered: {
            if (step === 0) {
                // getOrders() stops after two seconds and has the rest the next time
                const before = tries > 0 ? sellerHub.orders.length : 0
                sellerHub.keepPlace(sellerHub.loadOrders)
                if (sellerHub.orders.length > before && ++tries < 20) return
                tries = 0
            } else if (step === 1) {
                sellerHub.loadProducts()
                store.sellerId = "" // ask again
                store.sellerId = User.getId()
            } else if (sellerHub.reviews.length > 0 || step > 20) { // they arrive one by one
                sellerHub.reviewsLoaded = true
            }
            step++
        }
    }
    Connections {
        target: User
        function onEscrowsChanged() { sellerHub.keepPlace(sellerHub.loadOrders) }
        function onInventoryChanged() { if (sellerHub.productsLoaded) Qt.callLater(sellerHub.loadProducts) }
    }
        
    Text {
        anchors.left: parent.left; anchors.leftMargin: sellerHub.pageMargin
        anchors.verticalCenter: tabBar.verticalCenter
        text: qsTr("Store")
        textFormat: Text.PlainText
        font.bold: true
        font.pointSize: 17
        color: sellerHub.textColor
        Accessible.role: Accessible.Heading
    }
    NeroshopComponents.TabBar {
        id: tabBar
        anchors.top: parent.top
        anchors.topMargin: sellerHub.pageMargin
        anchors.right: parent.right; anchors.rightMargin: sellerHub.pageMargin
        model: ["Overview", "Inventory", "Customers"]
        buttonWidth: 120; buttonHeight: 34
        radius: 5
        color0: NeroshopComponents.Style.neroshopPurpleColor
        color1: sellerHub.cardColor
        Component.onCompleted: {
            buttonAt(0).checked = true //TODO: make "Inventory" default tab for quicker access to listing products
            for (let i = 0; i < 3; i++) styleTab(buttonAt(i))
        }
        function styleTab(button) {
            button.contentItem.color = Qt.binding(function() { return button.checked ? "#ffffff" : sellerHub.textColor })
            button.background.border.color = Qt.binding(function() { return button.visualFocus ? sellerHub.focusColor : button.checked ? "transparent" : sellerHub.borderColor })
            button.background.border.width = Qt.binding(function() { return button.visualFocus ? 2 : 1 })
        }
    }
            
    StackLayout { // TODO: stackview (dashboard) with sections: overview (stats and analytics), inventory management (listing and delisting products), customer order management, reports, etc.
        id: dashboard
        // The anchors set the size. With a height as well, the tabs were too tall after the window was resized
        anchors.top: tabBar.bottom
        anchors.left: parent.left; anchors.right: parent.right // margins can now be applied horizontally
        anchors.bottom: parent.bottom
        anchors.margins: 20 // the bottom one; the page test finds this layout by it
        anchors.topMargin: 12
        anchors.leftMargin: sellerHub.pageMargin; anchors.rightMargin: sellerHub.pageMargin
        currentIndex: tabBar.currentIndex
            
        Item {
            id: overviewTab
                // StackLayout child Items' Layout.fillWidth and Layout.fillHeight properties default to true
            ScrollView {
                id: overviewTabScrollable
                anchors.fill: parent
                contentWidth: availableWidth
                contentHeight: overviewColumn.height
                ScrollBar.vertical.policy: ScrollBar.AsNeeded
                clip: true
                
                ColumnLayout {
                    id: overviewColumn
                    x: (overviewTabScrollable.availableWidth - width) / 2
                    width: Math.min(overviewTabScrollable.availableWidth, 1400)
                    spacing: stats.spacing
                    RowLayout {
                        id: stats
                        Layout.alignment: Qt.AlignHCenter | Qt.AlignTop// <- this is not working :/
                        property real boxWidth: Math.floor((overviewColumn.width - spacing * 2) / 3)
                        property real boxHeight: 76
                        spacing: 12
                        Repeater {
                            model: [
                                // Products (listed)
                                { name: qsTr("Products: %1, %2 sold out").arg(User.productsCount).arg(sellerHub.soldOutProducts),
                                  value: User.productsCount, icon: "qrc:/assets/images/open_parcel.png", iconColor: sellerHub.accentColor,
                                  title: sellerHub.soldOutProducts > 0 ? qsTr("Products  ·  %1 sold out").arg(sellerHub.soldOutProducts) : qsTr("Products") },
                                // Sales (the number of incoming orders that were not cancelled or refunded, and how many of them are completed)
                                { name: qsTr("Sales: %1, %2 completed").arg(sellerHub.sales.length).arg(sellerHub.completedSales),
                                  value: sellerHub.ordersLoaded ? sellerHub.sales.length : "-", icon: "qrc:/assets/images/increase.png", iconColor: sellerHub.goodColor,
                                  title: sellerHub.ordersLoaded ? qsTr("Sales  ·  %1 completed").arg(sellerHub.completedSales) : qsTr("Sales") },
                                // Ratings/Feedback/Reputation
                                { name: qsTr("Reputation: %1").arg(sellerHub.reputation),
                                  value: sellerHub.reputation, icon: "qrc:/assets/images/rating.png", iconColor: sellerHub.starColor,
                                  title: sellerHub.storeRatings.length === 0 ? qsTr("Reputation") : sellerHub.storeRatings.length === 1 ? qsTr("Reputation  ·  1 rating")
                                      : qsTr("Reputation  ·  %1 ratings").arg(sellerHub.storeRatings.length) }
                            ]
                            delegate: Rectangle {
                                Accessible.role: Accessible.StaticText
                                Accessible.name: modelData.name
                                Layout.preferredWidth: stats.boxWidth
                                Layout.preferredHeight: stats.boxHeight
                                color: sellerHub.cardColor
                                border.color: sellerHub.borderColor
                                radius: 6

                                Rectangle {
                                    id: figureCircle
                                    x: 16
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 44; height: 44
                                    radius: height / 2
                                    color: sellerHub.panelColor
                                    Image {
                                        id: figureIcon
                                        source: modelData.icon
                                        width: 22; height: 22
                                        anchors.centerIn: parent
                                        mipmap: true
                                    }
                                    ColorOverlay {
                                        anchors.fill: figureIcon
                                        source: figureIcon
                                        color: modelData.iconColor
                                    }
                                }
                                Column {
                                    anchors.left: figureCircle.right; anchors.leftMargin: 12
                                    anchors.right: parent.right; anchors.rightMargin: 16
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 2
                                    Text {
                                        width: parent.width
                                        text: modelData.value
                                        elide: Text.ElideRight
                                        font.bold: true
                                        font.pointSize: 15
                                        color: sellerHub.textColor
                                    }
                                    Text {
                                        width: parent.width
                                        text: modelData.title
                                        elide: Text.ElideRight
                                        font.pointSize: 9
                                        color: sellerHub.subColor
                                    }
                                }
                            }
                        }
                    } // Row
                    // Sales of the last days or months
                    Rectangle {
                        id: salesCard
                        Layout.fillWidth: true
                        Layout.preferredHeight: 290
                        color: sellerHub.cardColor
                        border.color: sellerHub.borderColor
                        radius: 6

                        RowLayout {
                            id: salesHeader
                            anchors.top: parent.top; anchors.topMargin: 16
                            anchors.left: parent.left; anchors.leftMargin: 16
                            anchors.right: parent.right; anchors.rightMargin: 16
                            spacing: 8
                            Text {
                                Layout.fillWidth: true
                                text: qsTr("Sales")
                                font.bold: true
                                font.pointSize: 13
                                color: sellerHub.textColor
                            }
                            Repeater {
                                model: sellerHub.salesPeriods
                                NeroshopComponents.EscrowButton {
                                    text: modelData.text
                                    highlighted: sellerHub.salesPeriod === index
                                    onClicked: sellerHub.salesPeriod = index
                                    id: periodButton
                                    Component.onCompleted: sellerHub.skin(periodButton)
                                }
                            }
                            NeroshopComponents.EscrowButton {
                                id: salesRefresh
                                Component.onCompleted: sellerHub.skin(salesRefresh)
                                Layout.leftMargin: 8
                                text: qsTr("Refresh")
                                enabled: sellerHub.reviewsLoaded
                                onClicked: sellerHub.refresh()
                            }
                        }
                        RowLayout {
                            id: salesNumbers
                            anchors.top: salesHeader.bottom; anchors.topMargin: 10
                            anchors.left: salesHeader.left
                            anchors.right: salesHeader.right
                            Repeater {
                                model: [
                                    { title: qsTr("Orders"), value: sellerHub.salesStats.orders },
                                    { title: qsTr("Items sold"), value: sellerHub.salesStats.items },
                                    { title: qsTr("Customers"), value: sellerHub.salesStats.customers },
                                    { title: qsTr("Order value"), value: qsTr("%1 XMR").arg(sellerHub.salesStats.value) }
                                ]
                                Column {
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: modelData.title + ": " + modelData.value
                                    Layout.fillWidth: true
                                    Layout.preferredWidth: 1
                                    spacing: 3
                                    Text {
                                        width: parent.width
                                        text: sellerHub.ordersLoaded ? modelData.value : "-"
                                        fontSizeMode: Text.HorizontalFit; minimumPixelSize: 9
                                        font.bold: true
                                        font.pixelSize: 20
                                        color: sellerHub.textColor
                                    }
                                    Text {
                                        text: modelData.title
                                        font.pointSize: 9
                                        color: sellerHub.subColor
                                    }
                                }
                            }
                        }
                        Item {
                            id: salesChart
                            anchors.top: salesNumbers.bottom; anchors.topMargin: 12
                            anchors.bottom: salesNote.top; anchors.bottomMargin: 8
                            anchors.left: salesHeader.left
                            anchors.right: salesHeader.right
                            readonly property var bars: sellerHub.salesStats.bars
                            readonly property real plotHeight: height - 38 // the number is above the bar, the date below it
                            Accessible.role: Accessible.Chart
                            Accessible.name: qsTr("Orders by date") + ": " + (bars.filter(function(b) { return b.orders > 0 }).map(function(b) { return b.text + ": " + b.orders }).join(", ") || qsTr("none"))

                            Text {
                                anchors.centerIn: parent
                                visible: sellerHub.salesStats.orders === 0
                                text: sellerHub.ordersLoaded ? qsTr("No orders in this time") : qsTr("Loading...")
                                font.pointSize: 10
                                color: sellerHub.subColor
                            }
                            Rectangle {
                                y: salesChart.height - 20
                                width: parent.width; height: 1
                                color: sellerHub.lineColor
                            }
                            Row {
                                anchors.fill: parent
                                Repeater {
                                    model: salesChart.bars
                                    Item {
                                        id: salesBar
                                        width: salesChart.width / salesChart.bars.length; height: salesChart.height
                                        Rectangle {
                                            id: bar
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            y: salesChart.height - 20 - height
                                            width: Math.min(40, parent.width * 0.6)
                                            height: modelData.orders > 0 ? Math.max(3, salesChart.plotHeight * modelData.orders / sellerHub.salesStats.most) : 0
                                            radius: 4
                                            color: barMouse.containsMouse ? sellerHub.accentColor : NeroshopComponents.Style.neroshopPurpleColor
                                        }
                                        Text {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            anchors.bottom: bar.top; anchors.bottomMargin: 1
                                            visible: modelData.orders > 0
                                            text: modelData.orders
                                            font.pixelSize: 12
                                            color: sellerHub.textColor
                                        }
                                        Text {
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            anchors.bottom: parent.bottom
                                            visible: salesChart.bars.length <= 12 || (salesChart.bars.length - 1 - index) % 5 === 0 // every fifth day of a month, up to today
                                            text: modelData.shortText
                                            font.pixelSize: 12
                                            color: sellerHub.subColor
                                        }
                                        MouseArea {
                                            id: barMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            acceptedButtons: Qt.NoButton
                                        }
                                        NeroshopComponents.Hint {
                                            visible: barMouse.containsMouse && modelData.orders > 0
                                            delay: 0
                                            pointer.visible: false
                                            text: qsTr("%1: %2").arg(modelData.text).arg(modelData.orders === 1 ? qsTr("1 order") : qsTr("%1 orders").arg(modelData.orders))
                                                + "\n" + qsTr("%1 XMR").arg(sellerHub.xmr(modelData.piconero))
                                        }
                                    }
                                }
                            }
                        }
                        Text {
                            id: salesNote
                            anchors.bottom: parent.bottom; anchors.bottomMargin: 16
                            anchors.left: salesHeader.left
                            anchors.right: salesHeader.right
                            text: qsTr("By order date, without cancelled and refunded orders. The value is what was ordered. See Orders for what was paid.")
                            wrapMode: Text.Wrap
                            font.pixelSize: 12
                            color: sellerHub.subColor
                        }
                    }
                    // Best sellers, recent orders and latest reviews
                    RowLayout {
                        spacing: stats.spacing
                        Repeater {
                            model: [
                                { title: qsTr("Best sellers"), loaded: sellerHub.ordersLoaded && sellerHub.productsLoaded, empty: qsTr("Nothing sold yet"),
                                  rows: sellerHub.bestSellers.slice(0, 5).map(function(row) {
                                      return { product: row.product.key, image: "image://listing?id=%1&image_id=%2".arg(row.product.key).arg("thumbnail.jpg"), title: row.product.product_name,
                                               detail: qsTr("%1 in stock").arg(row.product.quantity), value: qsTr("%1 sold").arg(row.quantity) }
                                  }) },
                                { title: qsTr("Recent orders"), all: true, loaded: sellerHub.ordersLoaded, empty: qsTr("No orders yet"),
                                  rows: sellerHub.customerOrders.slice(0, 5).map(function(o) {
                                      return { title: qsTr("Order #%1").arg(o.id.slice(0, 8)), detail: sellerHub.date(o.created_at),
                                               value: qsTr("%1 XMR").arg(sellerHub.amount(o.total)), note: o.statusText, noteColor: o.statusColor }
                                  }) },
                                { title: qsTr("Latest reviews"), loaded: sellerHub.reviewsLoaded, empty: qsTr("No reviews yet"),
                                  rows: sellerHub.reviews.slice(0, 5).map(function(review) {
                                      const row = { title: review.product_name || qsTr("Your store"), detail: review.comments, note: sellerHub.date(review.timestamp) }
                                      return Object.assign(row, review.hasOwnProperty("stars")
                                          ? { icons: FontAwesome.star.repeat(Math.max(0, Math.min(5, review.stars))), iconColor: sellerHub.starColor, iconText: qsTr("%1 of 5 stars").arg(review.stars) }
                                          : review.score === 1 ? { icons: FontAwesome.thumbsUp, iconColor: sellerHub.goodColor, iconText: qsTr("Good rating") }
                                          : { icons: FontAwesome.thumbsDown, iconColor: sellerHub.warnColor, iconText: qsTr("Bad rating") })
                                  }) }
                            ]
                            delegate: Rectangle {
                                id: overviewCard
                                readonly property var card: modelData
                                Layout.preferredWidth: stats.boxWidth
                                Layout.preferredHeight: 344
                                color: sellerHub.cardColor
                                border.color: sellerHub.borderColor
                                radius: 6

                                Text {
                                    id: cardTitle
                                    x: 16; y: 16
                                    text: overviewCard.card.title
                                    font.bold: true
                                    font.pointSize: 13
                                    color: sellerHub.textColor
                                }
                                NeroshopComponents.EscrowButton {
                                    visible: !!overviewCard.card.all && overviewCard.card.rows.length > 0
                                    id: viewAll
                                    Component.onCompleted: sellerHub.skin(viewAll)
                                    anchors.right: parent.right; anchors.rightMargin: 16
                                    anchors.verticalCenter: cardTitle.verticalCenter
                                    text: qsTr("View all")
                                    onClicked: tabBar.buttonAt(2).checked = true
                                }
                                Text {
                                    anchors.centerIn: parent
                                    visible: overviewCard.card.rows.length === 0
                                    text: overviewCard.card.loaded ? overviewCard.card.empty : qsTr("Loading...")
                                    font.pointSize: 10
                                    color: sellerHub.subColor
                                }
                                Column {
                                    anchors.top: cardTitle.bottom; anchors.topMargin: 8
                                    anchors.left: parent.left; anchors.leftMargin: 16
                                    anchors.right: parent.right; anchors.rightMargin: 16
                                    Repeater {
                                        model: overviewCard.card.rows
                                        delegate: Item {
                                            Accessible.role: Accessible.StaticText
                                            Accessible.name: [modelData.title, modelData.iconText, modelData.value, modelData.detail, modelData.note].filter(Boolean).join(", ")
                                            width: parent.width; height: 58
                                            Rectangle {
                                                width: parent.width; height: 1
                                                color: sellerHub.lineColor
                                            }
                                            RowLayout {
                                                anchors.fill: parent
                                                anchors.topMargin: 1
                                                spacing: 10
                                                Image {
                                                    visible: modelData.hasOwnProperty("image")
                                                    Layout.preferredWidth: 40; Layout.preferredHeight: 40
                                                    source: modelData.image || ""
                                                    fillMode: Image.PreserveAspectFit
                                                    mipmap: true
                                                    asynchronous: true
                                                    onStatusChanged: if (status === Image.Error) source = "qrc:/assets/images/image_gallery.png"
                                                }
                                                ColumnLayout {
                                                    Layout.fillWidth: true
                                                    spacing: 3
                                                    RowLayout {
                                                        spacing: 10
                                                        Text {
                                                            Layout.fillWidth: true
                                                            text: modelData.title
                                                            textFormat: Text.PlainText
                                                            elide: Text.ElideRight
                                                            maximumLineCount: 1
                                                            font.bold: true
                                                            font.pointSize: 10
                                                            font.underline: productMouse.containsMouse || productMouse.activeFocus
                                                            color: sellerHub.textColor
                                                            MouseArea {
                                                                id: productMouse
                                                                Accessible.role: Accessible.Button
                                                                Accessible.name: qsTr("View %1").arg(modelData.title)
                                                                Accessible.ignored: !enabled
                                                                Accessible.onPressAction: clicked(null)
                                                                activeFocusOnTab: enabled
                                                                Keys.onSpacePressed: if (!event.isAutoRepeat) clicked(null)
                                                                Keys.onReturnPressed: if (!event.isAutoRepeat) clicked(null)
                                                                Keys.onEnterPressed: if (!event.isAutoRepeat) clicked(null) // keypad
                                                                anchors.fill: parent
                                                                enabled: modelData.hasOwnProperty("product")
                                                                hoverEnabled: enabled
                                                                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                                                onClicked: {
                                                                    navBar.uncheckAllButtons()
                                                                    pageStack.pushPageWithProperties("qrc:/qml/pages/ProductPage.qml", { "model": sellerHub.productsByKey[modelData.product] })
                                                                }
                                                            }
                                                        }
                                                        Text {
                                                            text: modelData.icons || modelData.value
                                                            textFormat: Text.PlainText
                                                            font.family: modelData.icons ? FontAwesome.fontFamily : cardTitle.font.family
                                                            font.bold: true
                                                            font.pointSize: 9.5
                                                            color: modelData.iconColor || sellerHub.textColor
                                                        }
                                                    }
                                                    RowLayout {
                                                        spacing: 10
                                                        Text {
                                                            Layout.fillWidth: true
                                                            text: modelData.detail
                                                            font.pointSize: 9
                                                            textFormat: Text.PlainText
                                                            elide: Text.ElideRight
                                                            maximumLineCount: 1
                                                            color: sellerHub.subColor
                                                        }
                                                        Text {
                                                            visible: !!modelData.note
                                                            text: modelData.note || ""
                                                            font.pointSize: 9
                                                            textFormat: Text.PlainText
                                                            color: modelData.noteColor || sellerHub.subColor
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                } // ColumnLayout
            } // ScrollView 
        } // overview tab
            
        Item {
            id: inventoryTab
            // StackLayout child Items' Layout.fillWidth and Layout.fillHeight properties default to true

            ScrollView {
                id: inventoryTabScrollable
                // Qt 5 may give the stack child the full page width on resize,
                // including both margins. Use the stack's actual viewport.
                width: dashboard.width
                height: dashboard.height
                contentWidth: width
                contentHeight: inventoryManager.implicitHeight
                ScrollBar.vertical.policy: ScrollBar.AsNeeded
                clip: true
                
                ColumnLayout {
                    id: inventoryManager
                    width: parent.width////; height: childrenRect.height////anchors.fill: parent
                    ////spacing: 5
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 34
                        TextField {
                            id: inventorySearchField
                            onVisibleChanged: if (!visible) focus = false
                            objectName: "inventorySearchField"
                            anchors.left: parent.left
                            width: Math.min(460, Math.max(0, removeInventorySelection.x - 14))
                            height: 34
                            font.pointSize: 10
                            selectByMouse: true
                            Shortcut {
                                sequences: [StandardKey.Find]
                                enabled: inventoryTab.visible && inventorySearchField.enabled &&
                                         !productDialog.visible && !removeProductsMessageBox.visible
                                onActivated: {
                                    inventorySearchField.forceActiveFocus()
                                    inventorySearchField.selectAll()
                                }
                            }
                            placeholderText: qsTr("Search by product name")
                            Accessible.name: placeholderText
                            color: sellerHub.textColor
                            placeholderTextColor: sellerHub.subColor
                            leftPadding: 36
                            rightPadding: clearSearch.visible ? 42 : 12
                            background: Rectangle {
                                radius: 4
                                color: sellerHub.inputColor
                                border.color: inventorySearchField.activeFocus ? sellerHub.focusColor : sellerHub.borderColor
                                border.width: inventorySearchField.activeFocus ? 2 : 1
                            }
                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: 12
                                anchors.verticalCenter: parent.verticalCenter
                                text: "\uf002"
                                font.family: FontAwesome.fontFamilySolid
                                font.weight: Font.Black
                                color: inventorySearchField.placeholderTextColor
                            }
                            function resetQuery() {
                                clear()
                                forceActiveFocus()
                            }
                            Keys.onEscapePressed: function(event) {
                                event.accepted = text.length > 0
                                if (event.accepted) resetQuery()
                            }
                            Button {
                                id: clearSearch
                                objectName: "clearInventorySearch"
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.rightMargin: 4
                                width: 28; height: 28
                                visible: inventorySearchField.text.length > 0
                                Accessible.name: qsTr("Clear inventory search")
                                onClicked: inventorySearchField.resetQuery()
                                background: Rectangle {
                                    radius: 4
                                    color: parent.hovered ? NeroshopComponents.Style.neroshopPurpleColor : "transparent"
                                    border.color: parent.activeFocus ? sellerHub.focusColor : "transparent"
                                    border.width: 2
                                }
                                contentItem: Text {
                                    text: "×"
                                    font.pixelSize: 21
                                    color: parent.hovered ? "#ffffff" : inventorySearchField.color
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                        Button {
                            id: addProductButton
                            anchors.right: parent.right
                            width: Math.min(168, Math.max(126, contentItem.implicitWidth + 36))
                            height: 34
                            text: qsTr("+ Add Item")
                            Accessible.name: text
                            hoverEnabled: true
                            background: Rectangle {
                                radius: 5
                                color: parent.hovered ? sellerHub.primaryHoverColor : NeroshopComponents.Style.neroshopPurpleColor
                                border.color: parent.visualFocus ? sellerHub.focusColor : "transparent"
                                border.width: 2
                            }
                            contentItem: Text {
                                text: parent.text
                                color: "#ffffff"
                                font.pointSize: 10
                                font.bold: true
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }
                            onClicked: productDialog.open()
                        }
                        Button {
                            id: removeInventorySelection
                            anchors.right: addProductButton.left
                            anchors.rightMargin: 8
                            width: Math.min(188, Math.max(148, contentItem.implicitWidth + 28))
                            height: 34
                            text: qsTr("Remove selection")
                            Accessible.name: text
                            enabled: inventoryTable.selectionCount > 0
                            hoverEnabled: true
                            background: Rectangle {
                                radius: 5
                                color: parent.hovered && parent.enabled ? NeroshopComponents.Style.errorBgColor : "transparent"
                                border.color: parent.visualFocus ? sellerHub.focusColor : parent.hovered && parent.enabled ? sellerHub.errorColor : sellerHub.borderColor
                                border.width: parent.visualFocus ? 2 : 1
                            }
                            contentItem: Text {
                                text: parent.text
                                color: !parent.enabled ? sellerHub.subColor : parent.hovered ? NeroshopComponents.Style.errorTextColor : sellerHub.textColor
                                font.pointSize: 10
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }
                            onClicked: inventoryTable.beginRemoval()
                        }
                    }
                    // Keep the search local to Inventory, independent of the catalog search.
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        NeroshopComponents.CheckBox {
                            id: showOutOfStockProductsBox
                            objectName: "includeOutOfStock"
                            Layout.preferredWidth: 20; Layout.preferredHeight: 20
                            shapeType: NeroshopComponents.CheckBox.ShapeType.Block
                            text: qsTr("Show out of stock items")
                            Accessible.name: text
                            textColor: sellerHub.textColor
                            font.pointSize: 10
                            color: checked && NeroshopComponents.Style.darkTheme ? "#e8ddfa" : "transparent"
                            checked: true
                            MouseArea {
                                anchors.left: parent.right
                                width: Math.max(0, parent.contentItem.implicitWidth - parent.width)
                                height: parent.height
                                cursorShape: Qt.PointingHandCursor
                                onClicked: showOutOfStockProductsBox.toggle()
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            Layout.rightMargin: 16
                            visible: inventoryTable.selectionCount > 0
                            color: sellerHub.textColor
                            font.pointSize: 9.5
                            text: qsTr("%1 selected").arg(inventoryTable.selectionCount)
                        }
                        Label {
                            objectName: "inventoryResultCount"
                            Layout.alignment: Qt.AlignRight
                            color: sellerHub.textColor
                            font.pointSize: 9.5
                            text: qsTr("%1 of %2").arg(inventoryTable.list.count).arg(inventoryTable.totalCount)
                        }
                    }
                    // Inventory table    
                    Frame {      
                        Layout.fillWidth: true
                        Layout.preferredHeight: inventoryTable.implicitHeight + topPadding + bottomPadding
                        background: Rectangle {
                            radius: 6
                            color: sellerHub.cardColor
                            border.color: sellerHub.borderColor
                        }
                        NeroshopComponents.InventoryTable {
                            id: inventoryTable
                            width: parent.width
                            searchText: inventorySearchField.text
                            includeOutOfStock: showOutOfStockProductsBox.checked
                            onConfirmationRequested: removeProductsMessageBox.open()
                        }
                    }
                    // ProductDialog popup
                    NeroshopComponents.ProductDialog {
                        id: productDialog
                        anchors.centerIn: Overlay.overlay////parent
                    }
                    // RemoveProduct message prompt
                    NeroshopComponents.MessageBox {
                        id: removeProductsMessageBox
                        x: mainWindow.x + (mainWindow.width - this.width) / 2
                        y: mainWindow.y + (mainWindow.height - this.height) / 2
                        title: qsTr("Remove listings")
                        text: inventoryTable.removalCount === 1
                              ? qsTr("Permanently remove this listing?")
                              : qsTr("Permanently remove %1 selected listings?").arg(inventoryTable.removalCount)
                        buttonModel: [qsTr("Cancel"), qsTr("Remove")]
                        onVisibleChanged: if (!visible) inventoryTable.cancelRemoval()
                        buttonRow.state: "centered"; buttonRow.width: 300 // buttons should fill the row width
                        Component.onCompleted: {
                            buttonAt(0).color = "#41444d"
                            buttonAt(0).onClickedCallback = function() {
                                inventoryTable.cancelRemoval()
                                removeProductsMessageBox.close()
                            }
                            buttonAt(1).color = "#982e2e"
                            buttonAt(1).onClickedCallback = function() {
                                inventoryTable.removeSelectedItems()
                                removeProductsMessageBox.close()
                            }
                        }    
                    }
                }
            } // ScrollView
        } // inventoryTab
            
        Item {
            id: customerOrdersTab
            property string group: "all"
            readonly property var orders: sellerHub.ordersIn(group)

            Popup {
                id: statusPopup
                property string ref: ""
                property string current: ""
                property string delivered: "" // an earlier status would not be shown anymore
                width: 230
                padding: 8
                margins: 10
                focus: true
                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                background: Rectangle {
                    radius: 5
                    color: sellerHub.cardColor
                    border.color: sellerHub.borderColor
                }
                contentItem: Column {
                    spacing: 4
                    Repeater {
                        // "Mark as shipped" on the Orders page also tells the buyer, so "Shipped" is only here when the order already has it
                        model: sellerHub.saleStatusChoices.filter(function(c) {
                            if (c.status === "Shipped" && statusPopup.delivered !== "Shipped" && statusPopup.current !== c.text) return false
                            return !statusPopup.delivered || c.group !== "open" || c.status === statusPopup.delivered
                        })
                        NeroshopComponents.EscrowButton {
                            id: choiceButton
                            Component.onCompleted: sellerHub.skin(choiceButton)
                            width: statusPopup.availableWidth
                            text: modelData.text
                            highlighted: statusPopup.current === modelData.text
                            onClicked: {
                                statusPopup.close()
                                sellerHub.setSaleStatus(statusPopup.ref, modelData.status)
                            }
                        }
                    }
                    Text {
                        width: parent.width
                        topPadding: 4
                        text: qsTr("Only you see this status. To tell the buyer that you shipped, use \"Manage orders\".")
                        wrapMode: Text.Wrap
                        font.pointSize: 9
                        color: sellerHub.subColor
                    }
                }
            }
            ColumnLayout {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(parent.width, 1400); height: parent.height
                spacing: 12

                RowLayout {
                    spacing: 8
                    Repeater {
                        model: [
                            { group: "all", text: qsTr("All (%1)") },
                            { group: "open", text: qsTr("Open (%1)") },
                            { group: "completed", text: qsTr("Completed (%1)") },
                            { group: "cancelled", text: qsTr("Cancelled (%1)") } // declined, stopped and refunded too
                        ]
                        NeroshopComponents.EscrowButton {
                            id: groupButton
                            Component.onCompleted: sellerHub.skin(groupButton)
                            text: modelData.text.arg(sellerHub.ordersIn(modelData.group).length)
                            highlighted: customerOrdersTab.group === modelData.group
                            onClicked: customerOrdersTab.group = modelData.group
                        }
                    }
                    Item { Layout.fillWidth: true }
                    NeroshopComponents.EscrowButton {
                        id: ordersRefresh
                        Component.onCompleted: sellerHub.skin(ordersRefresh)
                        text: qsTr("Refresh")
                        enabled: sellerHub.reviewsLoaded
                        onClicked: sellerHub.refresh()
                    }
                    NeroshopComponents.EscrowButton {
                        id: manageButton
                        Component.onCompleted: sellerHub.skin(manageButton)
                        text: qsTr("Manage orders")
                        highlighted: true
                        onClicked: {
                            navBar.checkButtonByIndex(3)
                            pageStack.pushPage("qrc:/qml/pages/subpages/OrdersPage.qml", StackView.Immediate)
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    color: sellerHub.cardColor
                    border.color: sellerHub.borderColor
                    radius: 6

                    Text {
                        anchors.centerIn: parent
                        visible: customerOrderList.count === 0
                        text: !sellerHub.ordersLoaded ? qsTr("Loading...") : sellerHub.customerOrders.length === 0 ? qsTr("No orders yet") : qsTr("No orders here")
                        font.pointSize: 10
                        color: sellerHub.subColor
                    }

                    ListView {
                        id: customerOrderList
                        anchors.fill: parent
                        anchors.margins: 1
                        clip: true
                        model: customerOrdersTab.orders
                        ScrollBar.vertical: ScrollBar {}
                        // Widths of the columns. What is left goes to the items
                        readonly property real orderWidth: 120
                        readonly property real customerWidth: 170
                        readonly property real totalWidth: 150
                        readonly property real statusWidth: 150

                        headerPositioning: ListView.OverlayHeader
                        header: Rectangle {
                            z: 2
                            width: customerOrderList.width; height: 36
                            color: sellerHub.panelColor
                            radius: 5
                            visible: customerOrderList.count > 0
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 16; anchors.rightMargin: 16
                                spacing: 12
                                Repeater {
                                    model: [
                                        { title: qsTr("Order"), size: customerOrderList.orderWidth },
                                        { title: qsTr("Customer"), size: customerOrderList.customerWidth },
                                        { title: qsTr("Items"), size: 0 },
                                        { title: qsTr("Total"), size: customerOrderList.totalWidth, right: true },
                                        { title: qsTr("Status"), size: customerOrderList.statusWidth, right: true }
                                    ]
                                    Text {
                                        Layout.fillWidth: modelData.size === 0
                                        Layout.preferredWidth: modelData.size
                                        horizontalAlignment: modelData.right ? Text.AlignRight : Text.AlignLeft
                                        font.bold: true
                                        text: modelData.title
                                        font.pointSize: 9
                                        color: sellerHub.subColor
                                    }
                                }
                            }
                        }
                        delegate: Item {
                            id: customerOrder
                            readonly property string customerName: Backend.getDisplayNameByUserId(modelData.customer_id)
                            readonly property string shortId: modelData.customer_id.slice(0, 6) + "…" + modelData.customer_id.slice(-6)
                            readonly property string items: sellerHub.itemsText(modelData.items)
                            Accessible.role: Accessible.ListItem
                            Accessible.name: [qsTr("Order #%1").arg(modelData.id.slice(0, 8)), customerLink.text, items, qsTr("%1 XMR").arg(sellerHub.amount(modelData.total)), modelData.statusText].join(", ")
                            width: customerOrderList.width; height: 64
                            Rectangle {
                                width: parent.width; height: 1
                                color: sellerHub.lineColor
                            }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 16; anchors.rightMargin: 16
                                spacing: 12
                                Column {
                                    Layout.preferredWidth: customerOrderList.orderWidth
                                    spacing: 3
                                    Text {
                                        text: "#" + modelData.id.slice(0, 8)
                                        font.pointSize: 10
                                        textFormat: Text.PlainText
                                        font.bold: true
                                        color: sellerHub.textColor
                                    }
                                    Text {
                                        text: sellerHub.date(modelData.created_at)
                                        font.pointSize: 9
                                        color: sellerHub.subColor
                                    }
                                }
                                Column {
                                    Layout.preferredWidth: customerOrderList.customerWidth
                                    spacing: 3
                                    Text {
                                        id: customerLink
                                        width: parent.width
                                        text: customerOrder.customerName !== modelData.customer_id ? customerOrder.customerName : customerOrder.shortId
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        font.pointSize: 10
                                        font.underline: customerMouse.containsMouse || customerMouse.activeFocus
                                        color: sellerHub.accentColor
                                        MouseArea {
                                            id: customerMouse
                                            Accessible.role: Accessible.Button
                                            Accessible.name: qsTr("View profile of %1").arg(customerLink.text)
                                            Accessible.description: modelData.customer_id // names can repeat
                                            Accessible.onPressAction: clicked(null)
                                            activeFocusOnTab: true
                                            Keys.onSpacePressed: if (!event.isAutoRepeat) clicked(null)
                                            Keys.onReturnPressed: if (!event.isAutoRepeat) clicked(null)
                                            Keys.onEnterPressed: if (!event.isAutoRepeat) clicked(null) // keypad
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: {
                                                navBar.uncheckAllButtons()
                                                pageStack.pushPageWithProperties("qrc:/qml/pages/ProfilePage.qml", { "messagesModel": {"sender_id": modelData.customer_id} })
                                            }
                                        }
                                    }
                                    Text {
                                        visible: customerLink.text !== customerOrder.shortId
                                        text: customerOrder.shortId
                                        textFormat: Text.PlainText
                                        font.pointSize: 9
                                        color: sellerHub.subColor
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: customerOrder.items
                                    font.pointSize: 10
                                    textFormat: Text.PlainText
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 2
                                    elide: Text.ElideRight
                                    color: sellerHub.textColor
                                }
                                Text {
                                    Layout.preferredWidth: customerOrderList.totalWidth
                                    horizontalAlignment: Text.AlignRight
                                    text: qsTr("%1 XMR").arg(sellerHub.amount(modelData.total))
                                    textFormat: Text.PlainText
                                    fontSizeMode: Text.HorizontalFit; minimumPixelSize: 9
                                    font.bold: true
                                    font.pointSize: 10
                                    color: sellerHub.textColor
                                }
                                Text {
                                    visible: modelData.tracked
                                    Layout.preferredWidth: customerOrderList.statusWidth
                                    horizontalAlignment: Text.AlignRight
                                    text: modelData.statusText
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    font.bold: true
                                    font.pointSize: 9
                                    color: modelData.statusColor
                                }
                                // The app can't see a direct payment, so the seller sets the status
                                Item {
                                    visible: !modelData.tracked
                                    Layout.preferredWidth: customerOrderList.statusWidth
                                    Layout.preferredHeight: statusButton.implicitHeight
                                    NeroshopComponents.EscrowButton {
                                        id: statusButton
                                        Component.onCompleted: sellerHub.skin(statusButton)
                                        anchors.right: parent.right
                                        ink: modelData.statusColor
                                        text: modelData.statusText + "  ▾"
                                        Accessible.name: qsTr("Status: %1. Change it").arg(modelData.statusText)
                                        onClicked: {
                                            const at = mapToItem(customerOrdersTab, width, height + 4)
                                            statusPopup.ref = modelData.ref
                                            statusPopup.current = modelData.statusText
                                            statusPopup.delivered = sellerHub.delivery(modelData)
                                            statusPopup.x = at.x - statusPopup.width
                                            statusPopup.y = at.y
                                            statusPopup.open()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        } 
    } // StackLayout
}
