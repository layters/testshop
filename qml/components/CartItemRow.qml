import QtQuick 2.12
import QtQuick.Layouts 1.12
import "." as NeroshopComponents

Rectangle {
    id: root
    objectName: "cartItemRow"
    property var row
    property var listing: null
    property string preferredFiat: "USD"
    signal openProduct()
    signal decrement()
    signal increment()
    signal reduceToStock()
    signal removeItem()

    readonly property var r: row || ({})
    readonly property string status: r.checking ? "checking" : r.status || "ok"
    readonly property bool hasListing: status !== "unavailable" && status !== "loading" && (status !== "unknown" || Boolean(r.hasPrice))
    readonly property bool included: r.status === "ok" && Boolean(r.hasPrice)
    readonly property string titleText: r.itemName
        ? r.itemName
        : (status === "loading" ? qsTr("Loading listing...") : qsTr("Listing unavailable (%1)").arg((r.itemKey || "").slice(0, 12)))
    readonly property string issueMessage: status === "checking" ? qsTr("Checking stock…")
        : status === "out_of_stock" ? qsTr("Out of stock")
        : status === "insufficient_stock" ? qsTr("Only %1 left in stock (you have %2)").arg(r.stock).arg(r.quantity)
        : status === "unknown" ? qsTr("Couldn't check the stock. Try again in a moment.")
        : status === "unavailable" ? qsTr("Unavailable or delisted")
        : status === "loading" ? qsTr("Loading listing details...") : ""

    implicitHeight: contentRow.implicitHeight + 16
    color: NeroshopComponents.Style.surfaceColor
    border.color: NeroshopComponents.Style.borderColor

    RowLayout {
        id: contentRow
        anchors.fill: parent
        anchors.topMargin: 8
        anchors.bottomMargin: 8
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        spacing: 10

        NeroshopComponents.ListingThumbnail {
            Layout.preferredWidth: 60
            Layout.preferredHeight: 60
            Layout.alignment: Qt.AlignTop
            // Leaving the cart clears the listing before the row goes away.
            // Don't start a legacy thumbnail request for that stale row.
            listingKey: root.hasListing && root.listing ? root.r.itemKey : ""
            listing: root.hasListing ? root.listing : null
            imageName: root.r.imageName || ""
            fallbackToThumbnail: Boolean(root.r.imageName)
            compact: true
            emptyText: root.status === "loading" ? qsTr("Loading")
                : (root.status === "unavailable" ? qsTr("Missing") : qsTr("No photo"))
            MouseArea {
                anchors.fill: parent
                enabled: root.hasListing
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: root.openProduct()
            }
        }

        GridLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            columns: 2
            columnSpacing: 10
            rowSpacing: 4

            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 3
                NeroshopComponents.ActionButton {
                    Layout.fillWidth: true
                    variant: "link"
                    enabled: root.hasListing
                    text: root.titleText
                    fontPointSize: 10
                    maxLines: 2
                    customTextColor: (root.status === "unavailable" || root.status === "out_of_stock")
                        ? NeroshopComponents.Style.mutedTextColor : NeroshopComponents.Style.textColor
                    onClicked: root.openProduct()
                }
                RowLayout {
                    visible: Boolean(root.r.hasPrice)
                    Layout.fillWidth: true
                    spacing: 6
                    NeroshopComponents.PriceDisplay {
                        amount: root.r.unitPrice || 0
                        currency: root.r.currency || "USD"
                        preferredFiat: root.preferredFiat
                        compact: true
                        inline: true
                    }
                    Text {
                        visible: root.status === "ok" && root.r.stock > 0
                        textFormat: Text.PlainText
                        text: qsTr("· %1 in stock").arg(root.r.stock)
                        font.pointSize: 8.5
                        color: NeroshopComponents.Style.mutedTextColor
                    }
                    Item { Layout.fillWidth: true }
                }
                NeroshopComponents.NoticeBanner {
                    visible: root.status !== "ok"
                    Layout.fillWidth: true
                    compact: true
                    tone: (root.status === "out_of_stock" || root.status === "unavailable") ? "error" : "warning"
                    text: root.issueMessage
                    actionText: root.status === "insufficient_stock" && root.r.stock > 0 ? qsTr("Set to %1").arg(root.r.stock) : ""
                    onActionClicked: root.reduceToStock()
                }
            }

            Column {
                Layout.preferredWidth: 164
                Layout.alignment: Qt.AlignTop | Qt.AlignRight
                NeroshopComponents.PriceDisplay {
                    visible: root.included
                    width: parent.width
                    amount: (root.r.unitPrice || 0) * (root.r.quantity || 0)
                    currency: root.r.currency || "USD"
                    preferredFiat: root.preferredFiat
                    compact: true
                    horizontalAlignment: Text.AlignRight
                    showUnavailableNote: false
                }
                Text {
                    visible: !root.included
                    width: parent.width
                    horizontalAlignment: Text.AlignRight
                    text: qsTr("Not included")
                    textFormat: Text.PlainText
                    font.pointSize: 8.5
                    font.italic: true
                    color: NeroshopComponents.Style.mutedTextColor
                }
            }

            NeroshopComponents.QuantityStepper {
                objectName: "stepper_" + (root.r.itemKey || "")
                Layout.alignment: Qt.AlignLeft | Qt.AlignVCenter
                value: root.r.quantity || 1
                maximumValue: root.r.maxQty || 0
                directMode: false
                enabled: root.status === "ok" || root.status === "insufficient_stock"
                accessibleLabel: qsTr("Quantity for %1").arg(root.titleText)
                onDecrementRequested: root.decrement()
                onIncrementRequested: root.increment()
            }

            NeroshopComponents.ActionButton {
                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                variant: "danger"
                compact: true
                text: qsTr("Remove")
                Accessible.name: qsTr("Remove %1 from cart").arg(root.titleText)
                onClicked: root.removeItem()
            }
        }
    }
}
