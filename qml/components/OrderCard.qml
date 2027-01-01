import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import FontAwesome 1.0
import "." as NeroshopComponents

// Pure presentation card for a single order or escrow entry.
// Every Label/TextEdit renders PlainText to prevent HTML/image injection from untrusted strings.
Rectangle {
    id: root
    objectName: "orderCard"

    property string cardKey: ""
    property bool showPhoto: false
    property string titleText: ""
    property string quantityText: ""
    property string counterpartyText: ""
    property string modeText: ""
    property string dateText: ""
    property string amountText: ""
    property string statusBadgeText: ""
    property string statusTone: "neutral" // "action" | "error" | "completed" | "neutral"
    property bool showSteps: false
    property var stepLabels: []
    property int currentStep: 0
    property bool stepAlert: false
    property bool stepCompleted: false
    property string headlineText: ""
    property string noteText: ""
    property string warningText: ""
    property bool alarmActive: false
    property bool backupReminder: false
    property bool showPayment: false
    property string paymentAddress: ""
    property string paymentAmount: ""
    property bool hasShipping: false
    property bool autoShowShipping: false
    property string shippingAddress: ""
    property string trackingText: ""
    property var actionList: []
    property var detailItems: []
    property var detailLines: []
    property bool expanded: false

    signal actionRequested(string verb)
    signal expandedToggled(bool nowExpanded)

    readonly property bool narrow: width < 560
    readonly property string subLineText: {
        const parts = []
        if (counterpartyText) parts.push(counterpartyText)
        if (quantityText) parts.push(quantityText)
        return parts.join("  ·  ")
    }

    readonly property var primaryBarActions: actionList.filter(function(a) { return !a.inDetails })
    readonly property var detailsBackupAction: actionList.find(function(a) { return a.inDetails }) || null
    // Actions have a fixed order. Keep each button while its verb is still available.
    ListModel { id: buttons }
    onPrimaryBarActionsChanged: {
        const verbs = primaryBarActions.map(function(a) { return a.verb })
        for (let i = buttons.count - 1; i >= 0; --i)
            if (verbs.indexOf(buttons.get(i).verb) < 0) buttons.remove(i)
        for (let i = 0; i < verbs.length; ++i) {
            if (i === buttons.count || buttons.get(i).verb !== verbs[i]) buttons.insert(i, primaryBarActions[i])
            else buttons.set(i, primaryBarActions[i])
        }
    }

    implicitHeight: cardColumn.implicitHeight
    radius: 6
    color: NeroshopComponents.Style.surfaceColor
    border.width: 1
    border.color: statusTone === "error"
        ? (NeroshopComponents.Style.darkTheme ? "#7d3d44" : "#b85858")
        : statusTone === "action"
            ? (NeroshopComponents.Style.darkTheme ? "#6b5d3e" : "#ad8c43")
            : NeroshopComponents.Style.borderColor

    Column {
        id: cardColumn
        width: parent.width
        spacing: 0

        // Top metadata bar
        Rectangle {
            x: 1
            width: Math.max(0, parent.width - 2)
            height: metaRow.implicitHeight + 10
            color: NeroshopComponents.Style.surfaceAltColor
            radius: 5

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 5
                color: parent.color
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: NeroshopComponents.Style.subtleBorderColor
            }

            RowLayout {
                id: metaRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 13
                anchors.rightMargin: 13
                spacing: 8

                Flow {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 5

                    Label {
                        textFormat: Text.PlainText
                        text: root.modeText
                        font.pointSize: 9
                        font.bold: true
                        color: NeroshopComponents.Style.textColor
                    }
                    Label {
                        visible: root.dateText.length > 0
                        textFormat: Text.PlainText
                        text: (root.modeText ? "·  " : "") + root.dateText
                        font.pointSize: 9
                        color: NeroshopComponents.Style.mutedTextColor
                    }

                }

                Rectangle {
                    visible: root.statusBadgeText.length > 0
                    Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                    implicitWidth: Math.ceil(badgeLabel.implicitWidth) + 14
                    implicitHeight: badgeLabel.implicitHeight + 6
                    radius: 4
                    color: root.statusTone === "error" ? NeroshopComponents.Style.errorBgColor
                        : root.statusTone === "action" ? NeroshopComponents.Style.warningBgColor
                        : "transparent"
                    border.width: 1
                    border.color: root.statusTone === "completed" ? NeroshopComponents.Style.successColor
                            : root.statusTone === "error" ? NeroshopComponents.Style.errorTextColor
                        : root.statusTone === "action" ? NeroshopComponents.Style.warningTextColor
                        : NeroshopComponents.Style.borderColor

                    Label {
                        id: badgeLabel
                        anchors.centerIn: parent
                        textFormat: Text.PlainText
                        text: root.statusBadgeText
                        font.pointSize: 8.5
                        font.bold: root.statusTone === "action" || root.statusTone === "error"
                        color: root.statusTone === "completed" ? NeroshopComponents.Style.successColor
                            : root.statusTone === "error" ? NeroshopComponents.Style.errorTextColor
                            : root.statusTone === "action" ? NeroshopComponents.Style.warningTextColor
                            : NeroshopComponents.Style.mutedTextColor
                    }
                }
            }
        }

        // Main card body
        Column {
            id: body
            width: parent.width - 26
            x: 13
            topPadding: 10
            bottomPadding: 10
            spacing: 8

            Item {
                width: parent.width
                implicitHeight: Math.max(summary.height, amountColumn.y + amountColumn.height, photo.height)

                TextMetrics {
                    id: placeholderFont
                    text: photo.emptyText
                    font.pointSize: subline.font.pointSize * 7 / 9
                }
                NeroshopComponents.ListingThumbnail {
                    id: photo
                    objectName: "orderPhoto"
                    visible: root.showPhoto
                    width: root.showPhoto ? Math.max(58, Math.ceil(placeholderFont.advanceWidth) + 10) : 0
                    height: width
                    compact: true
                    errorText: emptyText
                    readonly property var item: root.showPhoto && root.detailItems[0]
                    imageName: item ? item.image : ""
                    listingKey: item && imageName ? item.key : ""
                }

                Column {
                    id: summary
                    x: root.showPhoto ? photo.width + 12 : 0
                    width: parent.width - x - (root.narrow ? 0 : amountColumn.width + 12)
                    spacing: 3

                    Label {
                        id: titleLabel
                        objectName: "orderTitle"
                        width: parent.width
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        text: root.titleText
                        color: NeroshopComponents.Style.textColor
                        font.pointSize: 10.5
                        font.bold: true
                    }

                    Label {
                        id: subline
                        objectName: "orderSubline"
                        visible: text.length > 0
                        width: parent.width
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        text: root.subLineText
                        color: NeroshopComponents.Style.mutedTextColor
                        font.pointSize: 9
                    }

                    // Status sentence remains clearly prominent below the product summary
                    Label {
                        objectName: "orderHeadline"
                        width: parent.width
                        topPadding: 2
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        text: root.headlineText
                        color: (root.alarmActive || root.statusTone === "error") ? NeroshopComponents.Style.errorTextColor
                            : root.statusTone === "action" ? NeroshopComponents.Style.warningTextColor
                            : NeroshopComponents.Style.textColor
                        font.pointSize: 10
                        font.bold: true
                    }

                    Label {
                        visible: text.length > 0
                        width: parent.width
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        text: root.noteText
                        color: NeroshopComponents.Style.mutedTextColor
                        font.pointSize: 9
                    }
                }

                Column {
                    id: amountColumn
                    x: root.narrow ? (width <= summary.width ? summary.x : 0) : parent.width - width
                    y: root.narrow ? summary.height + summary.spacing : 0
                    spacing: 6

                    Row {
                        anchors.right: parent.right
                        spacing: 4
                        Text {
                            id: monero
                            objectName: "moneroIcon"
                            anchors.verticalCenter: parent.verticalCenter
                            text: FontAwesome.monero
                            textFormat: Text.PlainText
                            font.family: FontAwesome.fontFamilyBrands
                            font.pointSize: root.narrow ? 9 : 9.5
                            color: NeroshopComponents.Style.moneroOrangeColor
                            Accessible.ignored: true
                        }
                        Label {
                            objectName: "orderAmount"
                            readonly property real available: body.width - monero.width - parent.spacing
                            width: Math.min(implicitWidth, available)
                            wrapMode: implicitWidth > available ? Text.Wrap : Text.NoWrap
                            textFormat: Text.PlainText
                            text: root.amountText
                            color: NeroshopComponents.Style.textColor
                            font.pointSize: root.narrow ? 11 : 11.5
                            font.bold: true
                        }
                    }
                }
            }

            // Warning / notice banner from escrow worker or order state
            Label {
                visible: text.length > 0
                width: parent.width
                padding: 8
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                font.pointSize: 9.5
                text: root.warningText
                color: root.alarmActive ? NeroshopComponents.Style.errorTextColor : NeroshopComponents.Style.warningTextColor
                background: Rectangle {
                    radius: 4
                    color: root.alarmActive ? NeroshopComponents.Style.errorBgColor : NeroshopComponents.Style.warningBgColor
                }
            }

            Label {
                visible: root.backupReminder
                width: parent.width
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
                text: qsTr("Back up this escrow wallet. Your main wallet seed can’t restore it.")
                color: NeroshopComponents.Style.mutedTextColor
                font.pointSize: 9
            }

            // Four-step progress bar for escrow orders
            NeroshopComponents.OrderStepBar {
                visible: root.showSteps
                width: parent.width
                steps: root.stepLabels
                currentStep: root.currentStep
                alertTone: root.stepAlert
                completed: root.stepCompleted
            }

            // Seller shipping address on demand or when ready to ship
            Rectangle {
                visible: root.hasShipping && (root.autoShowShipping || root.expanded)
                width: parent.width
                implicitHeight: shipCol.implicitHeight + 20
                radius: 5
                color: NeroshopComponents.Style.surfaceAltColor
                border.width: 1
                border.color: NeroshopComponents.Style.subtleBorderColor

                Column {
                    id: shipCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 10
                    spacing: 4

                    Label {
                        textFormat: Text.PlainText
                        text: qsTr("Shipping address")
                        color: NeroshopComponents.Style.mutedTextColor
                        font.pointSize: 8.5
                        font.bold: true
                    }
                    TextEdit {
                        width: parent.width
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.Wrap
                        textFormat: TextEdit.PlainText
                        text: root.shippingAddress
                        color: NeroshopComponents.Style.textColor
                        font.pointSize: 9.5
                        Accessible.name: qsTr("Shipping address")
                    }
                }
            }

            Column {
                visible: root.trackingText.length > 0
                width: parent.width
                spacing: 4
                Label {
                    textFormat: Text.PlainText
                    text: qsTr("Tracking")
                    color: NeroshopComponents.Style.mutedTextColor
                    font.pointSize: 8.5
                    font.bold: true
                }
                ScrollView {
                    width: parent.width
                    height: Math.min(120, tracking.implicitHeight)
                    clip: true
                    TextArea {
                        id: tracking
                        objectName: "orderTracking"
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.Wrap
                        textFormat: TextEdit.PlainText
                        text: root.trackingText
                        color: NeroshopComponents.Style.textColor
                        font.pointSize: 9.5
                        Accessible.name: qsTr("Tracking")
                        background: Rectangle { radius: 4; color: NeroshopComponents.Style.surfaceAltColor }
                    }
                }
            }

            // Destroy the QR and copy controls as soon as payment is unavailable.
            Rectangle {
                visible: root.showPayment
                width: parent.width
                implicitHeight: paymentLoader.implicitHeight + 20
                radius: 5
                color: NeroshopComponents.Style.surfaceAltColor
                border.width: 1
                border.color: NeroshopComponents.Style.subtleBorderColor

                Loader {
                    id: paymentLoader
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.topMargin: 10
                    anchors.bottomMargin: 10
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    active: root.showPayment
                    visible: active
                    sourceComponent: NeroshopComponents.EscrowPayment {
                        address: root.paymentAddress
                        amount: root.paymentAmount
                    }
                }
            }

            // A card with no actions can put Details next to the amount.
            RowLayout {
                id: actionBar
                visible: root.narrow || buttons.count > 0 || root.showPayment || root.showSteps
                width: parent.width
                spacing: 8

                Flow {
                    id: actionFlow
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 8

                    Repeater {
                        model: buttons
                        onItemRemoved: function(idx, item) {
                            if (item && item.activeFocus) detailsButton.forceActiveFocus(Qt.TabFocusReason)
                        }
                        NeroshopComponents.EscrowButton {
                            compact: true
                            width: Math.min(implicitWidth, Math.max(80, actionFlow.width))
                            highlighted: model.primary
                            danger: ["decline", "dispute", "cancel"].indexOf(model.verb) >= 0
                            text: model.text
                            Accessible.description: model.verb === "backup" ? qsTr("Back up the escrow wallet for this order") : ""
                            onClicked: root.actionRequested(model.verb)
                        }
                    }
                }

                NeroshopComponents.EscrowButton {
                    id: detailsButton
                    parent: actionBar.visible ? actionBar : amountColumn
                    anchors.right: parent === amountColumn ? amountColumn.right : undefined
                    objectName: "detailsButton"
                    Layout.alignment: Qt.AlignRight | Qt.AlignTop
                    compact: true
                    checkable: true
                    checked: root.expanded
                    text: root.expanded ? qsTr("Hide details") : qsTr("Details")
                    Accessible.name: root.expanded ? qsTr("Hide order details") : qsTr("Show order details")
                    Accessible.description: root.expanded ? qsTr("Hide order details") : qsTr("Show order details")
                    onToggled: root.expandedToggled(checked)
                }
            }

            // Collapsible secondary details: full items list, order ID, address, escrow terms, backup
            Rectangle {
                id: detailsDrawer
                objectName: "detailsDrawer"
                visible: root.expanded
                width: parent.width
                implicitHeight: detailsCol.implicitHeight + 20
                radius: 5
                color: NeroshopComponents.Style.surfaceAltColor
                border.width: 1
                border.color: NeroshopComponents.Style.subtleBorderColor

                Column {
                    id: detailsCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 10
                    spacing: 7

                    Column {
                        visible: root.detailItems.length > 0
                        width: parent.width
                        spacing: 4

                        Label {
                            textFormat: Text.PlainText
                            text: qsTr("Items")
                            color: NeroshopComponents.Style.mutedTextColor
                            font.pointSize: 8.5
                            font.bold: true
                        }
                        Repeater {
                            model: root.expanded ? root.detailItems.length : 0
                            RowLayout {
                                width: parent.width
                                spacing: 8
                                Label {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    wrapMode: /\S{30}/.test(text) ? Text.WrapAnywhere : Text.Wrap
                                    textFormat: Text.PlainText
                                    text: root.detailItems[index].name
                                    color: NeroshopComponents.Style.textColor
                                    font.pointSize: 9
                                }
                                Label {
                                    Layout.alignment: Qt.AlignRight | Qt.AlignTop
                                    textFormat: Text.PlainText
                                    text: root.detailItems[index].quantityText
                                    color: NeroshopComponents.Style.mutedTextColor
                                    font.pointSize: 9
                                    font.bold: true
                                }
                            }
                        }
                    }

                    Rectangle {
                        visible: root.detailItems.length > 0
                        width: parent.width
                        height: 1
                        color: NeroshopComponents.Style.subtleBorderColor
                    }

                    Repeater {
                        model: root.expanded ? root.detailLines.length : 0
                        Label {
                            width: parent.width
                            wrapMode: Text.WrapAnywhere
                            textFormat: Text.PlainText
                            text: root.detailLines[index]
                            color: index === 0 ? NeroshopComponents.Style.textColor : NeroshopComponents.Style.mutedTextColor
                            font.pointSize: 9
                            font.bold: index === 0
                        }
                    }

                    Rectangle {
                        visible: root.detailsBackupAction !== null
                        width: parent.width
                        height: 1
                        color: NeroshopComponents.Style.subtleBorderColor
                    }

                    RowLayout {
                        visible: root.detailsBackupAction !== null
                        width: parent.width
                        spacing: 10

                        Label {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                            text: qsTr("Escrow wallet backup")
                            color: NeroshopComponents.Style.mutedTextColor
                            font.pointSize: 9
                        }
                        NeroshopComponents.EscrowButton {
                            objectName: "detailsBackupButton"
                            compact: true
                            text: root.detailsBackupAction ? root.detailsBackupAction.text : ""
                            Accessible.name: text
                            Accessible.description: qsTr("Back up the escrow wallet for this order")
                            onClicked: if (root.detailsBackupAction) root.actionRequested(root.detailsBackupAction.verb)
                        }
                    }
                }
            }
        }
    }
}
