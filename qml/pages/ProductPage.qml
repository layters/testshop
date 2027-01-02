import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import FontAwesome 1.0
import neroshop.Enums 1.0
import neroshop.ListingsModel 1.0
import "../components" as NeroshopComponents
import "../components/PriceFormat.js" as PriceFormat

Page {
    id: productPage
    background: Rectangle { color: "transparent" }

    property var model: null
    property int currentImageIndex: 0
    property bool favorited: false

    property bool suspended: false
    readonly property string listingKey: String((model && model.key) || "")
    readonly property var listing: details.listings[listingKey] || model || ({})
    readonly property string stateName: details.states[listingKey] || ""
    readonly property bool checkingStock: stateName === "loading" || stateName === "checking"
    readonly property string stockIssue: checkingStock ? qsTr("Checking stock…")
        : stateName === "unavailable" ? qsTr("Unavailable or delisted")
        : stateName === "unknown" || listing.quantity == null ? qsTr("Couldn't check the stock. Try again in a moment.") : ""
    readonly property color stockColor: checkingStock ? NeroshopComponents.Style.mutedTextColor
        : !stockIssue && inStock ? NeroshopComponents.Style.successColor : NeroshopComponents.Style.errorColor
    readonly property bool canAdd: inStock && stateName === "ready" && listing.price != null

    CartListings {
        id: details
        objectName: "productListings"
        keys: productPage.listingKey && !productPage.suspended ? [productPage.listingKey] : []
    }
    StackView.onDeactivated: suspended = true
    StackView.onActivating: suspended = false
    Connections {
        target: User
        function onUserChanged() { productPage.updateUser() }
        function onUserLogged() { productPage.updateUser() }
    }
    Component.onCompleted: updateUser()

    readonly property string productName: String(listing.product_name || "")
    readonly property string sellerId: String(listing.seller_id || "")
    readonly property var productImages: (listing.product_images && listing.product_images.length) ? listing.product_images : []
    readonly property var categories: (listing.product_categories && listing.product_categories.length) ? listing.product_categories : []
    readonly property int topCategoryId: categories.length > 0 ? Backend.getCategoryIdByName(String(categories[0])) : -1
    readonly property int stockAvailable: listing.quantity !== undefined ? Number(listing.quantity) : 0
    readonly property bool inStock: stockAvailable > 0
    readonly property int maxOrderQty: (listing.quantity_per_order > 0 && listing.quantity_per_order < stockAvailable)
        ? Number(listing.quantity_per_order) : stockAvailable
    readonly property bool hasDesc: String(listing.product_description || "").trim().length > 0

    ProductRatings {
        id: productRatings
        listingUuid: String(productPage.listing.listing_uuid || "")
    }
    readonly property int starRatingsCount: Backend.getProductStarCount(productRatings.ratings)

    readonly property var specRows: [
        [qsTr("Condition"), listing.condition],
        [qsTr("Category"), categories.join(" › ")],
        [qsTr("Location"), listing.location],
        [qsTr("Availability"), stockIssue || (inStock ? qsTr("%1 in stock").arg(stockAvailable) : qsTr("Out of stock"))],
        [qsTr("Limit per order"), maxOrderQty < stockAvailable ? maxOrderQty : ""],
        [qsTr("Delivery"), (listing.delivery_options || []).join(", ")],
        [qsTr("Shipping"), (listing.shipping_options || []).join(", ")],
        [qsTr("Accepted coins"), (listing.payment_coins || []).join(", ")],
        [qsTr("Payment options"), (listing.payment_options || []).join(", ")],
        [qsTr("Listed"), listing.date ? String(listing.date).split("T")[0] : ""]
    ].filter(function(r) { return Boolean(r[1]) })

    onMaxOrderQtyChanged: {
        if (maxOrderQty > 0 && quantityBox.value > maxOrderQty) quantityBox.value = maxOrderQty
    }
    onProductImagesChanged: if (currentImageIndex >= productImages.length) currentImageIndex = 0
    onListingKeyChanged: {
        currentImageIndex = 0
        quantityBox.value = 1
        updateFavorite()
    }
    function updateUser() {
        details.sessionKey = User.logged ? User.getId() : "guest"
        updateFavorite()
    }
    function updateFavorite() {
        favorited = User.logged && listingKey.length > 0 && User.hasFavorited(listingKey)
    }

    function showMessage(msg) {
        messageBox.text = msg
        messageBox.open()
    }
    function handleAddToCart() {
        if (!User.logged) {
            showMessage(qsTr("Sign in to add items to your cart."))
            return
        }
        if (!canAdd) return
        const before = User.cartQuantity
        const err = User.addToCart(listingKey, quantityBox.value)
        if (err !== Enum.CartError.Ok) {
            showMessage(PriceFormat.cartErrorMessage(err, productName, stockAvailable, Backend, Enum.CartError))
            return
        }
        const added = User.cartQuantity - before
        toast.showNotification(added > 0 ? qsTr("Added to cart: %1").arg(added) : qsTr("Cart quantity updated"))
        quantityBox.value = 1
    }
    function toggleFavorite() {
        if (!User.logged) {
            showMessage(qsTr("Sign in to save favorites."))
            return
        }
        favorited = !favorited
        if (favorited) User.addToFavorites(listingKey)
        else User.removeFromFavorites(listingKey)
    }

    Flickable {
        id: pageFlickable
        anchors.fill: parent
        contentWidth: width
        contentHeight: outerContainer.height + 40
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        ColumnLayout {
            id: outerContainer
            readonly property real targetWidth: Math.min(pageFlickable.width - 40, 1140)
            x: (pageFlickable.width - targetWidth) / 2
            y: 20
            width: targetWidth
            spacing: 16

            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                NeroshopComponents.ActionButton {
                    compact: true
                    implicitHeight: 34
                    boldText: true
                    text: qsTr("← Back")
                    Accessible.name: qsTr("Back")
                    onClicked: pageStack.goBack()
                }
                Row {
                    visible: productPage.categories.length > 0
                    Layout.fillWidth: true
                    spacing: 4
                    clip: true
                    NeroshopComponents.ActionButton {
                        objectName: "categoryBreadcrumbLink"
                        visible: productPage.topCategoryId >= 0
                        variant: "link"
                        boldText: false
                        fontPointSize: 9
                        text: String(productPage.categories[0] || "")
                        anchors.verticalCenter: parent.verticalCenter
                        onClicked: {
                            navBar.uncheckAllButtons()
                            pageStack.pushPageWithProperties("qrc:/qml/pages/CatalogPage.qml", { "categoryId": productPage.topCategoryId }, StackView.Immediate)
                        }
                    }
                    Text {
                        textFormat: Text.PlainText
                        font.pointSize: 9
                        color: NeroshopComponents.Style.mutedTextColor
                        anchors.verticalCenter: parent.verticalCenter
                        text: productPage.topCategoryId >= 0
                            ? (productPage.categories.length > 1 ? ("› " + productPage.categories.slice(1).join(" › ")) : "")
                            : productPage.categories.join(" › ")
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 16

                NeroshopComponents.ProductGallery {
                    objectName: "productGallery"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredWidth: outerContainer.targetWidth * 0.52
                    Layout.minimumHeight: 340
                    listingKey: productPage.listingKey
                    listing: productPage.listing
                    productImages: productPage.productImages
                    fallbackThumbnail: String(productPage.listing.product_thumbnail || "")
                    currentImageIndex: productPage.currentImageIndex
                    onSelectImage: if (productPage.productImages.length > 0) productPage.currentImageIndex = (idx + productPage.productImages.length) % productPage.productImages.length
                }

                NeroshopComponents.SectionCard {
                    objectName: "productBuyCard"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.preferredWidth: outerContainer.targetWidth * 0.48
                    cardPadding: 17
                    contentSpacing: 12

                    Text {
                        id: productNameText
                        objectName: "productTitleText"
                        Layout.fillWidth: true
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        maximumLineCount: 4
                        elide: Text.ElideRight
                        text: productPage.productName || qsTr("Untitled listing")
                        color: NeroshopComponents.Style.textColor
                        font.bold: true
                        font.pointSize: productPage.productName.length > 70 ? 14 : 17
                        Accessible.role: Accessible.Heading
                        MouseArea {
                            visible: productNameText.truncated
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.NoButton
                            ToolTip.visible: containsMouse
                            ToolTip.text: productPage.productName
                            ToolTip.delay: 200
                        }
                    }
                    NeroshopComponents.StarRating {
                        average: Backend.getProductAverageStars(productRatings.ratings)
                        count: productPage.starRatingsCount
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: NeroshopComponents.Style.subtleBorderColor
                    }
                    NeroshopComponents.PriceDisplay {
                        Layout.fillWidth: true
                        amount: productPage.listing.price != null ? Number(productPage.listing.price) : NaN
                        currency: String(productPage.listing.currency || "USD")
                        preferredFiat: PriceFormat.preferredFiat(Settings.getString("preferred_currency"), settingsDialog.currency.currentText, Backend)
                        emphasized: true
                        selectable: true
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Rectangle {
                            width: 8
                            height: 8
                            radius: 4
                            color: productPage.stockColor
                        }
                        Text {
                            Layout.fillWidth: true
                            textFormat: Text.PlainText
                            wrapMode: Text.WordWrap
                            font.bold: true
                            font.pointSize: 10
                            color: productPage.stockColor
                            text: productPage.stockIssue || (!productPage.inStock ? qsTr("Out of stock")
                                : (productPage.maxOrderQty < productPage.stockAvailable
                                    ? qsTr("In stock (%1 available) · Limit %2 per order").arg(productPage.stockAvailable).arg(productPage.maxOrderQty)
                                    : qsTr("In stock (%1 available)").arg(productPage.stockAvailable)))
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        Text {
                            text: qsTr("Sold by")
                            textFormat: Text.PlainText
                            font.pointSize: 10
                            color: NeroshopComponents.Style.mutedTextColor
                        }
                        NeroshopComponents.ActionButton {
                            objectName: "productSellerLink"
                            variant: "link"
                            enabled: productPage.sellerId.length > 0
                            text: productPage.sellerId ? (Backend.getDisplayNameByUserId(productPage.sellerId) || productPage.sellerId) : ""
                            elideMode: Text.ElideMiddle
                            Layout.fillWidth: true
                            onClicked: if (productPage.model && productPage.sellerId) pageStack.pushPageWithProperties("qrc:/qml/pages/ProfilePage.qml", { "productModel": productPage.listing })
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: NeroshopComponents.Style.subtleBorderColor
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Text {
                            text: qsTr("Quantity")
                            textFormat: Text.PlainText
                            font.bold: true
                            font.pointSize: 10
                            color: NeroshopComponents.Style.textColor
                        }
                        NeroshopComponents.QuantityStepper {
                            id: quantityBox
                            objectName: "productQuantityStepper"
                            maximumValue: Math.max(1, productPage.maxOrderQty)
                            enabled: productPage.inStock
                            implicitHeight: 32
                        }
                        Item { Layout.fillWidth: true }
                    }
                    NeroshopComponents.ActionButton {
                        Layout.fillWidth: true
                        implicitHeight: 42
                        variant: "primary"
                        enabled: productPage.canAdd || (!productPage.checkingStock && Boolean(productPage.stockIssue && productPage.listingKey))
                        text: productPage.checkingStock ? qsTr("Add to cart") : productPage.stockIssue ? qsTr("Retry") : productPage.inStock ? qsTr("Add to cart") : qsTr("Out of stock")
                        onClicked: productPage.stockIssue ? details.refresh() : productPage.handleAddToCart()
                    }
                    NeroshopComponents.ActionButton {
                        Layout.fillWidth: true
                        implicitHeight: 36
                        boldText: true
                        iconText: FontAwesome.heart
                        iconSolid: productPage.favorited
                        iconColor: productPage.favorited ? NeroshopComponents.Style.errorColor : NeroshopComponents.Style.mutedTextColor
                        text: productPage.favorited ? qsTr("Remove from favorites") : qsTr("Add to favorites")
                        onClicked: productPage.toggleFavorite()
                    }
                    Item { Layout.fillHeight: true }
                }
            }

            NeroshopComponents.SectionCard {
                Layout.fillWidth: true
                title: qsTr("Description")
                TextEdit {
                    Layout.fillWidth: true
                    readOnly: true
                    selectByMouse: productPage.hasDesc
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                    text: productPage.hasDesc
                        ? String(productPage.listing.product_description)
                        : qsTr("No description provided by the seller.")
                    font.pointSize: 10
                    font.italic: !productPage.hasDesc
                    color: productPage.hasDesc ? NeroshopComponents.Style.textColor : NeroshopComponents.Style.mutedTextColor
                }
            }

            NeroshopComponents.SectionCard {
                visible: productPage.specRows.length > 0
                Layout.fillWidth: true
                title: qsTr("Details")
                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 24
                    rowSpacing: 8
                    Repeater {
                        model: productPage.specRows
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10
                            Text {
                                Layout.preferredWidth: 116
                                Layout.alignment: Qt.AlignTop
                                text: modelData[0]
                                textFormat: Text.PlainText
                                font.pointSize: 10
                                color: NeroshopComponents.Style.mutedTextColor
                            }
                            Text {
                                Layout.fillWidth: true
                                text: String(modelData[1])
                                textFormat: Text.PlainText
                                wrapMode: Text.Wrap
                                font.pointSize: 10
                                font.bold: modelData[0] === qsTr("Condition")
                                color: NeroshopComponents.Style.textColor
                            }
                        }
                    }
                }
                Flow {
                    visible: Boolean(productPage.listing.product_tags && productPage.listing.product_tags.length > 0)
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: productPage.listing.product_tags || []
                        Rectangle {
                            radius: 4
                            color: NeroshopComponents.Style.surfaceAltColor
                            border.color: NeroshopComponents.Style.subtleBorderColor
                            implicitWidth: tagLabel.implicitWidth + 12
                            implicitHeight: tagLabel.implicitHeight + 6
                            Text {
                                id: tagLabel
                                anchors.centerIn: parent
                                text: "#" + String(modelData)
                                textFormat: Text.PlainText
                                font.pointSize: 9
                                color: NeroshopComponents.Style.mutedTextColor
                            }
                        }
                    }
                }
            }

            NeroshopComponents.SectionCard {
                objectName: "productReviewsCard"
                visible: productPage.starRatingsCount > 0
                Layout.fillWidth: true
                title: qsTr("Reviews (%1)").arg(productPage.starRatingsCount)
                Repeater {
                    model: productRatings.ratings
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: reviewCol.implicitHeight + 18
                        radius: 5
                        color: NeroshopComponents.Style.surfaceAltColor
                        border.color: NeroshopComponents.Style.subtleBorderColor
                        ColumnLayout {
                            id: reviewCol
                            anchors.fill: parent
                            anchors.margins: 9
                            spacing: 5
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                NeroshopComponents.StarRating {
                                    average: Number(modelData.stars || 0)
                                    count: 1
                                    starSize: 11
                                    showLabel: false
                                }
                                Text {
                                    Layout.fillWidth: true
                                    textFormat: Text.PlainText
                                    elide: Text.ElideMiddle
                                    font.bold: true
                                    font.pointSize: 9
                                    color: NeroshopComponents.Style.textColor
                                    text: modelData.rater_id
                                        ? (Backend.getDisplayNameByUserId(String(modelData.rater_id)) || String(modelData.rater_id))
                                        : qsTr("Buyer")
                                }
                            }
                            Text {
                                visible: Boolean(modelData.comments && String(modelData.comments).trim())
                                Layout.fillWidth: true
                                textFormat: Text.PlainText
                                wrapMode: Text.WordWrap
                                font.pointSize: 10
                                color: NeroshopComponents.Style.textColor
                                text: String(modelData.comments || "")
                            }
                        }
                    }
                }
            }
        }
    }
}
