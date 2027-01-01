import QtQuick 2.12
import QtQuick.Layouts 1.12
import FontAwesome 1.0
import "." as NeroshopComponents

NeroshopComponents.SectionCard {
    id: root
    property string preferredFiat: "USD"
    property var summary: ({})
    signal checkoutClicked()

    readonly property bool showXmr: Boolean(summary.hasPriced) && (!summary.hasMissingXmr || (summary.subtotalXmr || 0) > 0)
    readonly property string summaryNotice: {
        let msg = summary.checking ? qsTr("Checking stock before checkout…")
            : summary.hasIssue ? qsTr("Fix or remove the marked items to check out.")
            : (summary.loading ? qsTr("Wait for items to finish loading before checking out.") : "")
        if (summary.hasMissingXmr) {
            const note = qsTr("Items without an XMR rate aren't in the XMR total.")
            msg = msg ? (msg + " " + note) : note
        }
        return msg
    }

    title: qsTr("Order Summary")
    cardPadding: 14

    Rectangle {
        Layout.fillWidth: true
        height: 1
        color: NeroshopComponents.Style.subtleBorderColor
    }
    Repeater {
        model: [
            [
                root.summary.includedUnits === root.summary.totalUnits ? qsTr("Items") : qsTr("Items in total"),
                root.summary.includedUnits === root.summary.totalUnits
                    ? String(root.summary.totalUnits || 0)
                    : qsTr("%1 of %2").arg(root.summary.includedUnits || 0).arg(root.summary.totalUnits || 0)
            ],
            [
                qsTr("Orders at checkout"),
                (root.summary.sellerCount || 0) === 1 ? qsTr("1 order") : qsTr("%1 orders (by seller)").arg(root.summary.sellerCount || 0)
            ]
        ]
        RowLayout {
            Layout.fillWidth: true
            Text {
                text: modelData[0]
                textFormat: Text.PlainText
                font.pointSize: 10
                color: NeroshopComponents.Style.mutedTextColor
            }
            Item { Layout.fillWidth: true }
            Text {
                text: modelData[1]
                textFormat: Text.PlainText
                font.bold: index === 0
                font.pointSize: 10
                color: NeroshopComponents.Style.textColor
            }
        }
    }
    ColumnLayout {
        Layout.fillWidth: true
        spacing: 3
        Text {
            text: qsTr("Items subtotal")
            textFormat: Text.PlainText
            font.bold: true
            font.pointSize: 10
            color: NeroshopComponents.Style.mutedTextColor
        }
        NeroshopComponents.PriceDisplay {
            objectName: "summaryPriceDisplay"
            visible: root.showXmr
            Layout.fillWidth: true
            amount: root.summary.subtotalXmr || 0
            currency: "XMR"
            preferredFiat: root.preferredFiat
            emphasized: true
        }
        Text {
            visible: !root.showXmr
            text: root.summary.hasPriced ? qsTr("XMR total unavailable") : "—"
            textFormat: Text.PlainText
            font.bold: true
            font.pointSize: 12
            color: root.summary.hasPriced ? NeroshopComponents.Style.warningColor : NeroshopComponents.Style.mutedTextColor
        }
    }
    NeroshopComponents.NoticeBanner {
        visible: root.summaryNotice.length > 0
        Layout.fillWidth: true
        tone: root.summary.hasError ? "error" : "warning"
        iconText: root.summary.hasIssue ? FontAwesome.triangleExclamation : FontAwesome.clock
        text: root.summaryNotice
    }
    Rectangle {
        Layout.fillWidth: true
        height: 1
        color: NeroshopComponents.Style.subtleBorderColor
    }
    Text {
        Layout.fillWidth: true
        wrapMode: Text.WordWrap
        textFormat: Text.PlainText
        font.pointSize: 9
        color: NeroshopComponents.Style.mutedTextColor
        text: qsTr("This subtotal does not include shipping or taxes.")
    }
    NeroshopComponents.ActionButton {
        Layout.fillWidth: true
        implicitHeight: 42
        variant: "primary"
        enabled: Boolean(root.summary.canCheckout)
        text: qsTr("Proceed to Checkout")
        onClicked: root.checkoutClicked()
    }
}
