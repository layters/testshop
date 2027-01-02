import QtQuick 2.12
import QtQuick.Controls 2.12
import FontAwesome 1.0
import neroshop 1.0
import neroshop.CurrencyExchangeRates 1.0
import "." as NeroshopComponents
import "PriceFormat.js" as PriceFormat

Column {
    id: root
    property real amount: 0
    property string currency: "USD"
    property string preferredFiat: "USD"
    property bool emphasized: false
    property bool compact: false
    property bool inline: false
    property bool selectable: false
    property bool showIcon: true
    property bool showUnavailableNote: true
    property int horizontalAlignment: Text.AlignLeft

    readonly property var info: {
        const _tick = CurrencyExchangeRatesProvider.reevaluate
        return PriceFormat.resolvePrice(amount, currency, preferredFiat, CurrencyExchangeRates, Backend)
    }
    readonly property string primaryLabel: info.primary
    readonly property string exactXmrTooltip: info.tooltip
    readonly property string fiatText: info.fiatText
    readonly property bool showSecondary: (info.hasXmr && info.fiatText.length > 0) || (info.rateMissing && showUnavailableNote)
    readonly property color secondaryColor: (info.rateMissing && !info.inXmr)
        ? NeroshopComponents.Style.warningColor : NeroshopComponents.Style.mutedTextColor
    readonly property real primaryWidth: primaryRow.implicitWidth
    spacing: compact ? 2 : 3

    Item {
        visible: root.info.valid
        anchors.right: root.horizontalAlignment === Text.AlignRight ? parent.right : undefined
        anchors.left: root.horizontalAlignment === Text.AlignRight ? undefined : parent.left
        width: primaryRow.implicitWidth
        height: primaryRow.implicitHeight
        Row {
            id: primaryRow
            spacing: root.compact ? 4 : 5
            Text {
                visible: root.showIcon && root.info.hasXmr
                width: Math.max(root.emphasized ? 20 : (root.compact ? 13 : 17), implicitWidth)
                height: width
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                anchors.verticalCenter: parent.verticalCenter
                text: FontAwesome.monero
                Accessible.ignored: true
                font.family: FontAwesome.fontFamilyBrands
                font.pixelSize: root.emphasized ? 19 : (root.compact ? 13 : 16)
                color: NeroshopComponents.Style.moneroOrangeColor
            }
            TextEdit {
                readOnly: true
                selectByMouse: root.selectable
                activeFocusOnTab: false
                textFormat: Text.PlainText
                text: root.primaryLabel
                color: NeroshopComponents.Style.textColor
                font.bold: root.selectable || !root.inline || !root.showIcon
                font.pointSize: root.emphasized ? 15 : (root.compact ? (root.inline ? 9.5 : 10) : 12)
                anchors.verticalCenter: parent.verticalCenter
                Accessible.role: Accessible.StaticText
                Accessible.name: root.exactXmrTooltip || root.primaryLabel
            }
            Text {
                visible: root.inline && root.showSecondary
                textFormat: Text.PlainText
                text: "· " + root.info.secondary
                color: root.secondaryColor
                font.pointSize: root.compact ? 9 : 10
                anchors.verticalCenter: parent.verticalCenter
            }
        }
        MouseArea {
            visible: root.exactXmrTooltip.length > 0
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.NoButton
            ToolTip.visible: containsMouse
            ToolTip.text: root.exactXmrTooltip
            ToolTip.delay: 200
        }
    }
    Text {
        visible: !root.info.valid || (!root.inline && root.showSecondary)
        width: parent.width
        textFormat: Text.PlainText
        text: root.info.valid ? root.info.secondary : qsTr("Price unavailable")
        color: root.info.valid ? root.secondaryColor : NeroshopComponents.Style.mutedTextColor
        font.pointSize: root.info.valid ? (root.emphasized ? 10.5 : 8.5) : (root.compact ? 9 : 11)
        horizontalAlignment: root.horizontalAlignment
        elide: Text.ElideRight
    }
}
