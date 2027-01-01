import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import FontAwesome 1.0
import neroshop 1.0
import neroshop.CurrencyExchangeRates 1.0
import neroshop.Enums 1.0
import neroshop.ListingsModel 1.0
import "../components" as NeroshopComponents
import "../components/PriceFormat.js" as PriceFormat

Page {
    id: cartPage
    background: Rectangle { color: "transparent" }

    property string preferredFiat: "USD"
    property string inlineError: ""
    property bool suspended: false
    property var cartItems: []
    property var sellerGroups: Object.create(null)
    property var summary: ({})
    readonly property bool canCheckout: Boolean(summary.canCheckout)

    CartListings {
        id: cartListings
        objectName: "cartListings"
        // Coalesce replies arriving in the same event loop turn.
        onListingsChanged: Qt.callLater(cartPage.syncModel)
    }
    ListModel { id: rowsModel }

    Connections {
        target: User
        function onCartQuantityChanged() { cartPage.refreshCart() }
        function onUserLogged() { cartPage.handleUserChange() }
        function onUserChanged() { cartPage.handleUserChange() }
    }
    Connections {
        target: CurrencyExchangeRatesProvider
        function onRatesUpdated() { cartPage.syncModel() }
    }
    Component.onCompleted: handleUserChange()
    StackView.onDeactivated: {
        suspended = true
        cartListings.keys = []
    }
    StackView.onActivating: {
        if (suspended) {
            suspended = false
            refreshCart()
        }
    }

    function handleUserChange() {
        inlineError = ""
        cartList.contentY = 0
        refreshCart()
    }

    function refreshCart() {
        preferredFiat = PriceFormat.preferredFiat(Settings.getString("preferred_currency"), settingsDialog.currency.currentText, Backend)
        const nextSession = User.logged ? User.getId() : ""
        if (nextSession !== cartListings.sessionKey) {
            cartListings.keys = []
            cartListings.sessionKey = nextSession
        }
        if (suspended) return
        cartItems = User.logged ? User.cartItems : []
        cartListings.keys = cartItems.map(function(item) { return item.key })
        syncModel()
    }

    function syncModel() {
        if (suspended) return
        const items = cartItems
        const listingsMap = cartListings.listings, statesMap = cartListings.states
        let groupsMap = Object.create(null), groupKeys = []
        let st = {
            totalUnits: 0, includedUnits: 0, sellerCount: 0, subtotalXmr: 0,
            checking: false, loading: false, hasUnknown: false,
            hasIssue: false, hasError: false, hasUnavail: false,
            hasMissingXmr: false, hasPriced: false, canCheckout: false
        }

        for (let i = 0; i < items.length; ++i) {
            const ci = items[i], key = String(ci.key || ""), qty = Math.max(0, Number(ci.quantity) || 0)
            const listing = listingsMap[key] || null
            const rawState = statesMap[key] || "loading"
            if (rawState === "checking") st.checking = true
            const sellerId = String(ci.seller_id || (listing && listing.seller_id) || "")
            const groupKey = sellerId || "__unknown__"
            let status = "ok", stock = -1, maxQty = 0, price = 0, currency = "USD"
            let hasPrice = false, imageName = "", itemName = String(ci.name || "")
            if (listing) {
                itemName = String(listing.product_name || ci.name || "")
                stock = listing.quantity !== undefined ? Number(listing.quantity) : 0
                const maxOrder = listing.quantity_per_order !== undefined ? Number(listing.quantity_per_order) : stock
                maxQty = maxOrder > 0 ? Math.min(stock, maxOrder) : stock
                price = listing.price == null ? NaN : Number(listing.price)
                currency = String(listing.currency || "USD").toUpperCase()
                hasPrice = isFinite(price) && price >= 0 && Boolean(listing.currency)
                imageName = (listing.product_images && listing.product_images[0] && listing.product_images[0].name)
                    ? String(listing.product_images[0].name) : String(listing.product_thumbnail || "")
            }
            if (rawState === "unknown" || (listing && (!hasPrice || listing.quantity == null ||
                    !isFinite(stock) || stock < 0 || listing.seller_id !== sellerId))) {
                status = "unknown"; st.hasIssue = true; st.hasUnknown = true
            } else if (listing) {
                if (stock === 0) { status = "out_of_stock"; st.hasIssue = true; st.hasError = true }
                else if (qty > stock) { status = "insufficient_stock"; st.hasIssue = true }
            } else if (rawState === "unavailable") {
                status = "unavailable"; st.hasIssue = true; st.hasError = true; st.hasUnavail = true
            } else {
                status = "loading"; st.loading = true
            }

            st.totalUnits += qty
            const countsInTotal = status === "ok" && hasPrice
            const lineXmr = countsInTotal ? PriceFormat.toXmr(price * qty, currency, CurrencyExchangeRates) : null
            if (countsInTotal) {
                st.includedUnits += qty
                st.hasPriced = true
                if (lineXmr !== null) st.subtotalXmr += lineXmr
                else st.hasMissingXmr = true
            }
            if (!groupsMap[groupKey]) {
                groupsMap[groupKey] = {
                    first: groupKeys.length === 0, sellerId: sellerId,
                    display: sellerGroups[groupKey] ? sellerGroups[groupKey].display
                        : sellerId ? (Backend.getDisplayNameByUserId(sellerId) || sellerId) : qsTr("Unknown seller"),
                    items: [], groupXmr: 0, hasPriced: false, allXmr: true
                }
                groupKeys.push(groupKey)
            }
            const g = groupsMap[groupKey]
            if (countsInTotal) {
                g.hasPriced = true
                if (lineXmr !== null) g.groupXmr += lineXmr
                else g.allXmr = false
            }
            g.items.push({
                groupKey: groupKey, itemKey: key, itemName: itemName, quantity: qty, stock: stock, maxQty: maxQty,
                unitPrice: hasPrice ? price : 0, currency: currency, hasPrice: hasPrice, imageName: imageName, status: status
            })
        }

        let nextRows = [], realSellers = 0
        for (let gi = 0; gi < groupKeys.length; ++gi) {
            const g = groupsMap[groupKeys[gi]]
            if (g.sellerId) realSellers++
            for (let ii = 0; ii < g.items.length; ++ii) nextRows.push(g.items[ii])
        }
        sellerGroups = groupsMap

        let sameOrder = rowsModel.count === nextRows.length
        for (let i = 0; sameOrder && i < nextRows.length; ++i) {
            if (rowsModel.get(i).itemKey !== nextRows[i].itemKey || rowsModel.get(i).groupKey !== nextRows[i].groupKey) sameOrder = false
        }
        if (sameOrder) {
            for (let i = 0; i < nextRows.length; ++i) {
                const cur = rowsModel.get(i), nxt = nextRows[i]
                for (let prop in nxt) if (cur[prop] !== nxt[prop]) rowsModel.setProperty(i, prop, nxt[prop])
            }
        } else {
            const savedY = cartList.contentY
            rowsModel.clear()
            for (let i = 0; i < nextRows.length; ++i) rowsModel.append(nextRows[i])
            Qt.callLater(function() {
                cartList.contentY = Math.max(0, Math.min(savedY, Math.max(0, cartList.contentHeight - cartList.height)))
            })
        }
        st.sellerCount = realSellers > 0 ? realSellers : groupKeys.length
        st.canCheckout = User.logged && items.length > 0 && !st.checking && !st.loading && !st.hasIssue
        summary = st
    }

    function openPage(url, props, immediate) {
        navBar.uncheckAllButtons()
        if (props) pageStack.pushPageWithProperties(url, props)
        else pageStack.pushPage(url, immediate ? StackView.Immediate : StackView.Transition)
    }

    function showCartError(msg) {
        inlineError = msg
        messageBox.text = msg
        messageBox.open()
    }

    function addUnits(key, units, itemName, stock) {
        if (!User.logged) return
        inlineError = ""
        const err = User.addToCart(key, units)
        if (err !== Enum.CartError.Ok) showCartError(PriceFormat.cartErrorMessage(err, itemName, stock, Backend, Enum.CartError))
    }

    function removeUnits(key, units) {
        if (!User.logged) return
        inlineError = ""
        if (!User.removeFromCart(key, units)) showCartError(qsTr("Could not update your cart. Sign in again to reload saved quantities."))
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 18
        spacing: 10

        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: qsTr("Shopping Cart")
                    textFormat: Text.PlainText
                    font.bold: true
                    font.pointSize: 17
                    color: NeroshopComponents.Style.textColor
                    Accessible.role: Accessible.Heading
                }
                Text {
                    visible: User.logged && rowsModel.count > 0
                    Layout.fillWidth: true
                    textFormat: Text.PlainText
                    wrapMode: Text.WordWrap
                    font.pointSize: 9.5
                    color: NeroshopComponents.Style.mutedTextColor
                    text: {
                        const n = cartPage.summary.totalUnits || 0, iw = n === 1 ? qsTr("item") : qsTr("items")
                        return (cartPage.summary.sellerCount || 0) <= 1 ? qsTr("%1 %2").arg(n).arg(iw)
                            : qsTr("%1 %2 across %3 sellers · Each seller becomes a separate order at checkout")
                                .arg(n).arg(iw).arg(cartPage.summary.sellerCount)
                    }
                }
            }
            RowLayout {
                visible: User.logged && Boolean(cartPage.summary.loading)
                spacing: 6
                Text {
                    text: FontAwesome.clock
                    Accessible.ignored: true
                    font.family: FontAwesome.fontFamilySolid
                    font.weight: Font.Black
                    font.pixelSize: 12
                    color: NeroshopComponents.Style.mutedTextColor
                }
                Text {
                    text: qsTr("Loading...")
                    textFormat: Text.PlainText
                    font.pointSize: 9.5
                    color: NeroshopComponents.Style.mutedTextColor
                }
            }
            NeroshopComponents.ActionButton {
                visible: User.logged && (Boolean(cartPage.summary.hasUnknown)
                    || (!cartPage.summary.loading && Boolean(cartPage.summary.hasUnavail)))
                compact: true
                text: qsTr("Retry")
                Accessible.name: qsTr("Retry loading unavailable listings")
                onClicked: cartListings.refresh()
            }
        }

        NeroshopComponents.NoticeBanner {
            visible: cartPage.inlineError.length > 0
            Layout.fillWidth: true
            tone: "error"
            iconText: FontAwesome.circleExclamation
            text: cartPage.inlineError
            actionText: qsTr("Dismiss")
            actionVariant: "secondary"
            onActionClicked: cartPage.inlineError = ""
        }

        Item {
            visible: !User.logged || rowsModel.count === 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            NeroshopComponents.SectionCard {
                anchors.centerIn: parent
                width: Math.min(parent.width, 440)
                cardPadding: 24
                Text {
                    Layout.alignment: Qt.AlignHCenter
                    Accessible.ignored: true
                    text: User.logged ? FontAwesome.cartShopping : FontAwesome.lock
                    font.family: FontAwesome.fontFamilySolid
                    font.weight: Font.Black
                    font.pixelSize: 32
                    color: NeroshopComponents.Style.neroshopPurpleColor
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    textFormat: Text.PlainText
                    font.bold: true
                    font.pointSize: 14
                    color: NeroshopComponents.Style.textColor
                    text: User.logged ? qsTr("Your cart is empty") : qsTr("Sign in to view your cart")
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    textFormat: Text.PlainText
                    font.pointSize: 10
                    color: NeroshopComponents.Style.mutedTextColor
                    text: User.logged
                        ? qsTr("Items you add from the catalog or seller stores will appear here, grouped by seller.")
                        : qsTr("Open your wallet to load saved cart items and place orders.")
                }
                NeroshopComponents.ActionButton {
                    visible: User.logged
                    Layout.alignment: Qt.AlignHCenter
                    variant: "primary"
                    implicitWidth: 168
                    text: qsTr("Browse Home")
                    onClicked: cartPage.openPage("qrc:/qml/pages/HomePage.qml", null, true)
                }
            }
        }

        RowLayout {
            visible: User.logged && rowsModel.count > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 16

            ListView {
                id: cartList
                objectName: "cartList"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: rowsModel
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                section.property: "groupKey"
                section.delegate: Item {
                    readonly property var grp: cartPage.sellerGroups[section] || ({})
                    width: cartList.width - (cartList.ScrollBar.vertical.visible ? 12 : 2)
                    height: headerBar.implicitHeight + (grp.first ? 0 : 10)
                    Rectangle {
                        id: headerBar
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        implicitHeight: sellerRow.implicitHeight + 12
                        color: NeroshopComponents.Style.surfaceAltColor
                        border.color: NeroshopComponents.Style.borderColor
                        RowLayout {
                            id: sellerRow
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 8
                            Text {
                                Accessible.ignored: true
                                text: FontAwesome.store
                                font.family: FontAwesome.fontFamilySolid
                                font.weight: Font.Black
                                font.pixelSize: 12
                                color: NeroshopComponents.Style.mutedTextColor
                            }
                            NeroshopComponents.ActionButton {
                                variant: "link"
                                enabled: Boolean(grp.sellerId)
                                text: grp.display || ""
                                fontPointSize: 9.5
                                elideMode: Text.ElideMiddle
                                Layout.maximumWidth: 340
                                onClicked: cartPage.openPage("qrc:/qml/pages/ProfilePage.qml", { "productModel": { "seller_id": grp.sellerId } }, false)
                            }
                            Item { Layout.fillWidth: true }
                            NeroshopComponents.PriceDisplay {
                                visible: Boolean(grp.hasPriced) && Boolean(grp.allXmr)
                                amount: grp.groupXmr || 0
                                currency: "XMR"
                                preferredFiat: cartPage.preferredFiat
                                compact: true
                                inline: true
                                showIcon: false
                                showUnavailableNote: false
                            }
                            Text {
                                visible: Boolean(grp.hasPriced) && !grp.allXmr
                                text: qsTr("XMR rate unavailable")
                                textFormat: Text.PlainText
                                font.bold: true
                                font.pointSize: 9
                                color: NeroshopComponents.Style.warningColor
                            }
                        }
                    }
                }

                delegate: NeroshopComponents.CartItemRow {
                    width: cartList.width - (cartList.ScrollBar.vertical.visible ? 12 : 2)
                    row: model
                    listing: cartListings.listings[model.itemKey] || null
                    preferredFiat: cartPage.preferredFiat
                    onOpenProduct: {
                        const listing = cartListings.listings[model.itemKey]
                        if (listing) cartPage.openPage("qrc:/qml/pages/ProductPage.qml", { "model": listing }, false)
                    }
                    onDecrement: cartPage.removeUnits(model.itemKey, 1)
                    onIncrement: cartPage.addUnits(model.itemKey, 1, model.itemName, model.stock)
                    onReduceToStock: cartPage.removeUnits(model.itemKey, model.quantity - model.stock)
                    onRemoveItem: cartPage.removeUnits(model.itemKey, model.quantity)
                }
            }

            NeroshopComponents.CartSummary {
                objectName: "cartSummary"
                Layout.preferredWidth: 330
                Layout.minimumWidth: 296
                Layout.maximumWidth: 344
                Layout.alignment: Qt.AlignTop | Qt.AlignRight
                preferredFiat: cartPage.preferredFiat
                summary: cartPage.summary
                onCheckoutClicked: if (cartPage.canCheckout) pageStack.pushPage("qrc:/qml/pages/OrderCheckoutPage.qml", StackView.Immediate)
            }
        }
    }
}
