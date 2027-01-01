import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import QtGraphicalEffects 1.12

import FontAwesome 1.0
import neroshop.CurrencyExchangeRates 1.0
import neroshop.OpenAlias 1.0

// Wallet page
import "../../components" as NeroshopComponents

Page {
    id: walletSettingsPage
    background: Rectangle {
        color: "transparent"//"#0a0a0a"
    }

    readonly property bool compact: height < 650
    property string textColor: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
    property string secondaryTextColor: (NeroshopComponents.Style.darkTheme) ? "#d0d0d0" : "#464646"
    property string baseColor: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#0e0e11" : "#101010") : "#f0f0f0"
    property string borderColor: (NeroshopComponents.Style.darkTheme) ? "#404040" : "#4d4d4d"
    property string receivedColor: (NeroshopComponents.Style.darkTheme) ? "#2cba78" : "#116345"
    property string sentColor: (NeroshopComponents.Style.darkTheme) ? "#ff6b7a" : "#a3192a"
    property real radius: 15

    // History
    property var transfers: []
    property string historyState: "loading" // loading, ok, offline, failed
    property string transfersJson: ""
    property int txFilter: 0 // all, received, sent
    readonly property var shownTransfers: txFilter == 0 ? transfers : transfers.filter(function(tx) { return tx.is_incoming === (txFilter == 1) })
    property var expanded: ({}) // by transfer key, rows are recreated while scrolling

    // Receive
    property var subaddresses: []
    property int addressFilter: 0 // all, used, unused
    readonly property var shownSubaddresses: addressFilter == 0 ? subaddresses : subaddresses.filter(function(a) { return addressFilter == 1 ? a.used : !a.used && !a.order })
    property int selectedIndex: 0
    readonly property var selectedAddress: subaddresses.filter(function(a) { return a.index === selectedIndex })[0] || null

    function loadTransfers() {
        if (Wallet.opened) Wallet.loadTransfers(transfersJson === "")
        else showTransfers([], false)
    }
    function showTransfers(list, connected) {
        historyState = connected ? "ok" : "offline"
        const json = JSON.stringify(list)
        if (json === transfersJson) return
        const position = txList.contentY - txList.originY
        transfersJson = json
        transfers = list
        txList.forceLayout()
        txList.contentY = txList.originY + Math.max(0, Math.min(position, txList.contentHeight - txList.height))
    }
    function loadSubaddresses() {
        const position = addressList.contentY - addressList.originY
        subaddresses = Wallet.opened ? Wallet.getSubaddresses() : []
        addressList.forceLayout()
        addressList.contentY = addressList.originY + Math.max(0, Math.min(position, addressList.contentHeight - addressList.height))
    }
    // only the visible list is loaded
    function reload() {
        if (tabBar.currentIndex == 0) loadTransfers()
        else if (tabBar.currentIndex == 2) loadSubaddresses()
    }
    // The seed and the passwords do not stay on the screen
    property var seedWords: []
    property string seedError: ""
    property string passwordMessage: ""
    property bool passwordChanged: false
    function hideSeed() {
        seedWords = []
    }
    function clearSecurity() {
        hideSeed()
        seedError = ""
        passwordMessage = ""
        seedPasswordField.text = ""
        currentPasswordField.text = ""
        newPasswordField.text = ""
        confirmPasswordField.text = ""
    }
    function showSeed() {
        if (seedPasswordField.length == 0) return
        const result = Wallet.revealSeed(seedPasswordField.text)
        seedPasswordField.text = ""
        seedError = result.error || ""
        seedWords = result.words || []
    }
    function changePassword() {
        if (currentPasswordField.length == 0 || newPasswordField.length == 0 || Wallet.transferBusy) return
        passwordMessage = ""
        Wallet.changePassword(currentPasswordField.text, newPasswordField.text, confirmPasswordField.text)
        currentPasswordField.text = ""
        newPasswordField.text = ""
        confirmPasswordField.text = ""
    }
    onVisibleChanged: if (!visible) clearSecurity()
    Timer {
        interval: 60000
        running: walletSettingsPage.seedWords.length > 0
        onTriggered: walletSettingsPage.hideSeed()
    }
    // the window loses the focus when the screen is locked
    Connections {
        target: Qt.application
        function onStateChanged() { if (Qt.application.state !== Qt.ApplicationActive) walletSettingsPage.hideSeed() }
    }

    function copy(text, message) {
        Backend.copyTextToClipboard(text)
        toast.showNotification(message)
    }
    function formatDate(timestamp) {
        return timestamp > 0 ? Qt.formatDateTime(new Date(timestamp * 1000), "yyyy-MM-dd hh:mm") : ""
    }
    function openInBrowser(txId) {
        let network_type = Wallet.getNetworkTypeString()
        let url = "https://" + settingsDialog.blockExplorer
        if(network_type != "mainnet") {
            if(settingsDialog.blockExplorer == "xmrchain.net") {
                url = "https://" + network_type + "." + settingsDialog.blockExplorer + "/search?value=%1".arg(txId)
            }
            Qt.openUrlExternally(url)
            return
        }
        if(settingsDialog.blockExplorer == "xmrchain.net" ||
           settingsDialog.blockExplorer == "monerohash.com/explorer" ||
           settingsDialog.blockExplorer == "localmonero.co/blocks") {
            url = url + "/tx/%1".arg(txId)
        }
        Qt.openUrlExternally(url)
    }

    Component.onCompleted: reload()
    Component.onDestruction: Wallet.cancelTransfer()

    Connections {
        target: Wallet
        function onTransfersChanged() { reloadTimer.start() }
        function onTransfersLoaded(list, connected) { walletSettingsPage.showTransfers(list, connected) }
        function onTransfersLoadFailed() { walletSettingsPage.historyState = "failed" } // the last list stays
        function onBalanceChanged() { reloadTimer.start() }
        function onPasswordChangeFinished(error) {
            walletSettingsPage.passwordChanged = !error
            walletSettingsPage.passwordMessage = error || qsTr("Password changed. Use the new one the next time you log in")
        }
        function onWalletChanged() { walletSettingsPage.clearSecurity() }
        function onIsOpenedChanged() {
            walletSettingsPage.clearSecurity()
            reviewDialog.close()
            walletSettingsPage.expanded = ({})
            walletSettingsPage.selectedIndex = 0
            walletSettingsPage.transfersJson = ""
            walletSettingsPage.transfers = []
            walletSettingsPage.historyState = "loading"
            walletSettingsPage.reload()
        }
        function onTransferPrepared(details) {
            if (!reviewDialog.opened || reviewDialog.step != "preparing") return
            reviewDialog.details = details
            reviewDialog.step = "ready"
            if (settingsDialog.requirePasswordOnWithdrawal) passwordField.forceActiveFocus()
            else cancelButton.forceActiveFocus()
        }
        function onTransferSent(txIds) {
            reviewDialog.step = ""
            reviewDialog.close()
            recipientModel.clear()
            recipientModel.append({})
            toast.showNotification(qsTr("Transaction sent"))
        }
        function onTransferFailed(message) {
            if (!reviewDialog.opened) return
            reviewDialog.error = message
            reviewDialog.step = "failed"
            cancelButton.forceActiveFocus()
        }
    }
    // Many signals arrive while syncing. The timer also updates the confirmations
    Timer {
        id: reloadTimer
        interval: 500
        onTriggered: walletSettingsPage.reload()
    }
    Timer {
        interval: 30000
        repeat: true
        running: walletSettingsPage.visible && Wallet.opened && tabBar.currentIndex != 1
        onTriggered: walletSettingsPage.reload()
    }

    // Small outlined button
    component PlainButton: Button {
        id: plainButton
        property bool marked: false
        property string fill: "transparent"
        implicitHeight: 32
        implicitWidth: Math.max(32, contentItem.implicitWidth + 20)
        padding: 0
        hoverEnabled: true
        Accessible.name: text
        Keys.onReturnPressed: if (!event.isAutoRepeat) clicked()
        Keys.onEnterPressed: if (!event.isAutoRepeat) clicked()
        background: Rectangle {
            color: plainButton.marked ? NeroshopComponents.Style.moneroOrangeColor : plainButton.fill
            border.color: plainButton.visualFocus ? walletSettingsPage.textColor : plainButton.hovered ? walletSettingsPage.borderColor : plainButton.fill != "transparent" || plainButton.marked ? "transparent" : walletSettingsPage.borderColor
            border.width: plainButton.visualFocus ? 2 : 1
            radius: 8
        }
        contentItem: Text {
            text: plainButton.text
            color: plainButton.marked || plainButton.fill != "transparent" ? "#ffffff" : walletSettingsPage.textColor
            opacity: plainButton.enabled ? 1 : 0.5
            font.bold: plainButton.marked
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        MouseArea {
            anchors.fill: parent
            onPressed: mouse.accepted = false
            cursorShape: Qt.PointingHandCursor
        }
    }
    component IconButton: PlainButton {
        id: iconButton
        property string glyph
        implicitWidth: 32
        contentItem: Text {
            text: iconButton.glyph
            font.family: FontAwesome.fontFamily
            font.bold: true
            font.pixelSize: 14
            color: walletSettingsPage.textColor
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        NeroshopComponents.Hint {
            visible: iconButton.hovered
            height: contentHeight + 20; width: contentWidth + 20
            text: iconButton.text
            pointer.visible: false
            delay: 500
        }
    }
    component PasswordField: TextField {
        implicitHeight: 36
        echoMode: TextInput.Password
        inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhSensitiveData | Qt.ImhHiddenText
        color: walletSettingsPage.textColor
        placeholderTextColor: walletSettingsPage.secondaryTextColor
        Accessible.name: placeholderText
        selectByMouse: true
        background: Rectangle {
            color: walletSettingsPage.baseColor
            border.color: parent.activeFocus ? walletSettingsPage.textColor : walletSettingsPage.borderColor
            radius: 8
        }
    }
    // Selectable text that never interprets what it shows
    component ValueText: TextEdit {
        readOnly: true
        selectByMouse: true
        textFormat: TextEdit.PlainText
        wrapMode: TextEdit.WrapAnywhere
        color: walletSettingsPage.textColor
        Accessible.name: text
    }

    ColumnLayout {
        id: balanceTxColumn
        anchors.top: parent.top; anchors.bottom: parent.bottom
        anchors.topMargin: walletSettingsPage.compact ? 10 : 20
        anchors.bottomMargin: anchors.topMargin
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width - 40, 1200)
        spacing: walletSettingsPage.compact ? 10 : 20

        // Balance
        Rectangle {
            id: balanceDisplay
            Layout.fillWidth: true
            Layout.preferredHeight: walletSettingsPage.compact ? 90 : 160
            radius: walletSettingsPage.radius
            color: walletSettingsPage.baseColor
            border.color: walletSettingsPage.borderColor
            Column {
                anchors.centerIn: parent
                spacing: 0
                Row {
                    spacing: 5
                    TextField {
                        id: balanceUnlockedText
                        Accessible.name: qsTr("Unlocked balance in XMR") + (balanceUnlockedText.text ? ": " + balanceUnlockedText.text : "")
                        visible: (settingsDialog.balanceDisplay == 1) ? false : true
                        property double balance: !Wallet.opened ? 0.000000000000 : Wallet.balanceUnlocked
                        text: balance.toFixed(settingsDialog.balanceAmountPrecision)
                        font.bold: true
                        font.pointSize: walletSettingsPage.compact ? 30 : 44
                        color: walletSettingsPage.textColor
                        readOnly: true
                        selectByMouse: true
                        background: Rectangle {
                            color: "transparent"
                        }
                        padding: 0; leftPadding: 0; topPadding: 0 // With the padding at zero, we can freely set the Row spacing
                    }                                
                    Text {
                        id: balanceUnlockedCurrencySign
                        anchors.verticalCenter: parent.children[0].verticalCenter
                        text: qsTr("XMR")
                        font.bold: balanceUnlockedText.font.bold
                        font.pointSize: balanceUnlockedText.font.pointSize
                        color: "#404040"
                        visible: settingsDialog.showCurrencySign && balanceUnlockedText.visible
                    }
                }
                            
                Row {
                    anchors.horizontalCenter: !balanceUnlockedText.visible ? parent.horizontalCenter: parent.children[0].horizontalCenter
                    spacing: 5
                    Text {
                        visible: balanceLockedText.visible
                        anchors.verticalCenter: parent.children[1].verticalCenter
                        text: qsTr("\uf023 ")
                        font.bold: true
                        font.family: FontAwesome.fontFamily
                        font.pixelSize: balanceLockedText.font.pointSize
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                    }
                    /*Image {
                        id: lockedIcon
                        anchors.verticalCenter: parent.children[1].verticalCenter
                        width: 32; height: width
                        source: "qrc:/assets/images/lock.png"
                        mipmap: true
                    }*/
                    /*ColorOverlay {
                        anchors.fill: lockedIcon
                        source: lockedIcon
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        visible: lockedIcon.visible
                    }*/
                    TextField {
                        id: balanceLockedText
                        Accessible.name: qsTr("Locked balance in XMR") + (balanceLockedText.text ? ": " + balanceLockedText.text : "")
                        visible: (settingsDialog.balanceDisplay == 2) ? false : true
                        property double balance: !Wallet.opened || (Wallet.balanceLocked == Wallet.balanceUnlocked) ? 0.000000000000 : Wallet.balanceLocked - Wallet.balanceUnlocked
                        text: balance.toFixed(settingsDialog.balanceAmountPrecision)
                        font.bold: !balanceUnlockedText.visible ? true : false
                        font.pointSize: !balanceUnlockedText.visible ? (walletSettingsPage.compact ? 30 : 44) : (walletSettingsPage.compact ? 16 : 22)
                        color: walletSettingsPage.textColor
                        readOnly: true
                        selectByMouse: true
                        background: Rectangle {
                            color: "transparent"
                        }
                        padding: 0; leftPadding: 0; topPadding: 0 // With the padding at zero, we can freely set the Row spacing
                    }
                    Text {
                        id: balanceLockedCurrencySign
                        anchors.verticalCenter: parent.children[1].verticalCenter
                        text: qsTr("XMR")
                        font.bold: balanceLockedText.font.bold
                        font.pointSize: balanceLockedText.font.pointSize
                        color: "#404040"
                        visible: settingsDialog.showCurrencySign && balanceLockedText.visible
                    } 
                }                               
            }
        }

        NeroshopComponents.TabBar {
            id: tabBar
            Layout.alignment: Qt.AlignHCenter
            model: [qsTr("Transactions"), qsTr("Send"), qsTr("Receive"), qsTr("Security")]
            buttonHeight: walletSettingsPage.compact ? 40 : 50
            color0: NeroshopComponents.Style.moneroOrangeColor
            Component.onCompleted: {
                buttonAt(0).checked = true
            }
            onCurrentIndexChanged: {
                walletSettingsPage.clearSecurity()
                walletSettingsPage.reload()
            }
        }

        StackLayout {
            id: walletStack
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: tabBar.currentIndex
            // Transactions
            Item {
                id: txsDisplay
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 8
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        Repeater {
                            model: [qsTr("All"), qsTr("Received"), qsTr("Sent")]
                            delegate: PlainButton {
                                text: modelData
                                marked: walletSettingsPage.txFilter == index
                                onClicked: walletSettingsPage.txFilter = index
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            text: walletSettingsPage.shownTransfers.length === 1 ? qsTr("1 transaction") : qsTr("%1 transactions").arg(walletSettingsPage.shownTransfers.length)
                            color: walletSettingsPage.secondaryTextColor
                            visible: Wallet.opened
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: Wallet.opened && txList.count > 0 && (walletSettingsPage.historyState == "offline" || walletSettingsPage.historyState == "failed")
                        text: walletSettingsPage.historyState == "failed" ? qsTr("The history could not be updated") : qsTr("Not connected to a node. New payments are not shown")
                        wrapMode: Text.Wrap
                        color: walletSettingsPage.secondaryTextColor
                    }
                    ListView {
                        id: txList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 6
                        boundsBehavior: Flickable.StopAtBounds
                        cacheBuffer: 400
                        model: walletSettingsPage.shownTransfers
                        ScrollBar.vertical: ScrollBar {
                            policy: ScrollBar.AsNeeded
                        }
                        Text {
                            anchors.centerIn: parent
                            visible: txList.count == 0
                            text: !Wallet.opened ? qsTr("No wallet is open") : walletSettingsPage.historyState == "loading" ? qsTr("Loading\u2026") : walletSettingsPage.historyState == "failed" ? qsTr("The history could not be read") : walletSettingsPage.historyState == "offline" ? qsTr("Not connected to a node") : walletSettingsPage.txFilter == 1 ? qsTr("Nothing received yet") : walletSettingsPage.txFilter == 2 ? qsTr("Nothing sent yet") : qsTr("No transactions yet")
                            color: walletSettingsPage.secondaryTextColor
                        }
                        delegate: Rectangle {
                            id: txRect
                            readonly property var tx: modelData
                            property bool open: walletSettingsPage.expanded[tx.key] === true
                            readonly property string accent: tx.is_incoming ? walletSettingsPage.receivedColor : walletSettingsPage.sentColor
                            readonly property string status: tx.failed ? qsTr("Failed") : tx.pending ? qsTr("Pending") : (tx.confirmations === 1 ? qsTr("1 confirmation") : qsTr("%1 confirmations").arg(tx.confirmations)) + (tx.locked ? qsTr(", locked") : "")
                            width: txList.width - 12
                            height: 56 + (open ? details.height + 12 : 0)
                            color: walletSettingsPage.baseColor
                            border.color: walletSettingsPage.borderColor
                            radius: 8

                            function toggle() {
                                open = !open
                                walletSettingsPage.expanded[tx.key] = open
                            }

                            RowLayout {
                                x: 15
                                width: parent.width - 25
                                height: 56
                                spacing: 12
                                Text {
                                    text: txRect.tx.is_incoming ? "\uf063" : "\uf062"
                                    color: txRect.accent
                                    font.bold: true; font.family: FontAwesome.fontFamily
                                    font.pixelSize: 22
                                }
                                Column {
                                    Layout.preferredWidth: 170
                                    Text {
                                        text: txRect.tx.is_incoming ? qsTr("Received") : qsTr("Sent")
                                        color: walletSettingsPage.textColor
                                        font.bold: true
                                    }
                                    Text {
                                        text: walletSettingsPage.formatDate(txRect.tx.timestamp)
                                        color: walletSettingsPage.secondaryTextColor
                                        font.pointSize: 9
                                    }
                                }
                                Column {
                                    Layout.fillWidth: true
                                    Text {
                                        width: parent.width
                                        elide: Text.ElideRight
                                        text: txRect.tx.amount ? "%1 %2 XMR".arg(txRect.tx.is_incoming ? "+" : "-").arg(txRect.tx.amount) : ""
                                        color: txRect.accent
                                        font.bold: true
                                    }
                                    Text {
                                        readonly property double rate: CurrencyExchangeRates.getXmrPrice(priceDisplayText.currency)
                                        visible: Wallet.opened && Wallet.getWalletType() == 0 && priceDisplayText.currency != "XMR" && rate > 0 && txRect.tx.amount != ""
                                        text: visible ? "%1 %2%3 %4".arg(txRect.tx.is_incoming ? "+" : "-").arg(Backend.getCurrencySign(priceDisplayText.currency)).arg((rate * Number(txRect.tx.amount)).toFixed(Backend.getCurrencyDecimals(priceDisplayText.currency))).arg(priceDisplayText.currency.toUpperCase()) : ""
                                        color: walletSettingsPage.secondaryTextColor
                                        font.pointSize: 9
                                    }
                                }
                                Text {
                                    text: txRect.status
                                    color: txRect.tx.failed ? walletSettingsPage.sentColor : walletSettingsPage.secondaryTextColor
                                    font.bold: txRect.tx.pending
                                }
                                IconButton {
                                    text: qsTr("Open in browser")
                                    glyph: "\uf35d"
                                    enabled: txRect.tx.tx_id != ""
                                    onClicked: walletSettingsPage.openInBrowser(txRect.tx.tx_id)
                                    onActiveFocusChanged: if (activeFocus) txList.positionViewAtIndex(index, ListView.Contain)
                                }
                                IconButton {
                                    text: txRect.open ? qsTr("Hide transaction details") : qsTr("Show transaction details")
                                    glyph: txRect.open ? FontAwesome.chevronUp : FontAwesome.chevronDown
                                    onClicked: txRect.toggle()
                                    onActiveFocusChanged: if (activeFocus) txList.positionViewAtIndex(index, ListView.Contain)
                                }
                            }
                            // TX details
                            Loader {
                                id: details
                                active: txRect.open
                                x: 15; y: 56
                                width: parent.width - 30
                                sourceComponent: GridLayout {
                                    columns: 2
                                    columnSpacing: 15
                                    rowSpacing: 6

                                    Text { text: txRect.tx.is_incoming ? qsTr("Received on") : qsTr("Destination"); color: walletSettingsPage.secondaryTextColor; Layout.alignment: Qt.AlignTop }
                                    Column {
                                        Layout.fillWidth: true
                                        spacing: 4
                                        Repeater {
                                            model: txRect.tx.destinations
                                            delegate: Column {
                                                width: parent.width
                                                ValueText { width: parent.width; text: modelData.address; font.family: "monospace" }
                                                ValueText { width: parent.width; visible: txRect.tx.destinations.length > 1 && modelData.amount != ""; text: "%1 XMR".arg(modelData.amount); color: walletSettingsPage.secondaryTextColor }
                                            }
                                        }
                                    }

                                    Text { text: qsTr("Transaction ID"); color: walletSettingsPage.secondaryTextColor; Layout.alignment: Qt.AlignTop }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        ValueText { Layout.fillWidth: true; text: txRect.tx.tx_id; font.family: "monospace" }
                                        IconButton {
                                            text: qsTr("Copy transaction ID")
                                            glyph: "\uf0c5"
                                            visible: txRect.tx.tx_id != ""
                                            onClicked: walletSettingsPage.copy(txRect.tx.tx_id, qsTr("Transaction ID copied"))
                                        }
                                    }

                                    Text { text: txRect.tx.is_incoming ? qsTr("Fee (paid by sender)") : qsTr("Fee"); color: walletSettingsPage.secondaryTextColor }
                                    ValueText { Layout.fillWidth: true; text: txRect.tx.fee ? "%1 XMR".arg(txRect.tx.fee) : "" }

                                    Text { text: qsTr("Block height"); color: walletSettingsPage.secondaryTextColor }
                                    ValueText { Layout.fillWidth: true; text: txRect.tx.height }

                                    Text { text: qsTr("Timestamp"); color: walletSettingsPage.secondaryTextColor }
                                    ValueText { Layout.fillWidth: true; text: walletSettingsPage.formatDate(txRect.tx.timestamp) }

                                    Text { text: qsTr("Notes"); color: walletSettingsPage.secondaryTextColor; Layout.alignment: Qt.AlignTop }
                                    ValueText { Layout.fillWidth: true; text: txRect.tx.note }
                                }
                            }
                        }
                    }
                }
            }
            // Send
            Item {
                id: sendTab
                onVisibleChanged: if (!visible && aliasDialog && aliasDialog.visible) aliasDialog.close()

                NeroshopComponents.OpenAliasDialog {
                    id: aliasDialog
                    wallet: Wallet
                    proxyManager: ProxyManager
                    resolver: OpenAliasResolver {}
                }

                Flickable {
                    id: sendFlickable
                    anchors.fill: parent
                    contentWidth: width; contentHeight: sendTabColumn.height
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                    }
                    Column {
                        id: sendTabColumn
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.min(parent.width - 20, 800)
                        spacing: 15 // spacing between each item inside the column
                        ListModel {
                            id: recipientModel
                            Component.onCompleted: append({}) // one empty recipient
                        }
                        Repeater {
                            id: recipientRepeater
                            onItemRemoved: if (aliasDialog && aliasDialog.visible) aliasDialog.close()
                            model: recipientModel
                            delegate: RowLayout {
                                property alias address: addressField.text
                                property alias amount: amountField.text
                                width: sendTabColumn.width
                                spacing: 5
                                // addressField
                                TextField {
                                    id: addressField
                                    Accessible.name: placeholderText
                                    Layout.fillWidth: true; Layout.preferredHeight: 50
                                    placeholderText: qsTr("Receiver address")
                                    color: walletSettingsPage.textColor
                                    selectByMouse: true
                                    inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhSensitiveData
                                    background: Rectangle { 
                                        color: walletSettingsPage.baseColor
                                        border.color: walletSettingsPage.borderColor
                                        border.width: parent.activeFocus ? 2 : 1
                                        radius: walletSettingsPage.radius
                                    }
                                    rightPadding: resolveButton.visible ? (15 + resolveButton.width) : leftPadding
                                    Button {
                                        id: resolveButton
                                        text: qsTr("Resolve")
                                        anchors.right: parent.right
                                        anchors.rightMargin: 10
                                        anchors.verticalCenter: parent.verticalCenter
                                        hoverEnabled: true
                                        visible: aliasDialog.resolver.isAlias(addressField.text)
                                        enabled: Wallet.opened
                                        onClicked: aliasDialog.begin(addressField)
                                        Keys.onReturnPressed: clicked()
                                        background: Rectangle {
                                            color: NeroshopComponents.Style.moneroGrayColor
                                            radius: 10
                                        }
                                        contentItem: Text {
                                            text: parent.text
                                            color: "#ffffff"
                                            horizontalAlignment: Text.AlignHCenter
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                        MouseArea {
                                            anchors.fill: parent
                                            onPressed: mouse.accepted = false
                                            cursorShape: Qt.PointingHandCursor
                                        }
                                    }
                                }
                                // amountField
                                TextField {
                                    id: amountField
                                    Accessible.name: placeholderText
                                    Layout.preferredWidth: 220; Layout.preferredHeight: 50
                                    placeholderText: qsTr("Amount")//0.000000000000
                                    color: walletSettingsPage.textColor
                                    selectByMouse: true
                                    validator: RegExpValidator{ regExp: /^[0-9]{1,8}(\.[0-9]{1,12})?$/ }
                                    background: Rectangle { 
                                        color: walletSettingsPage.baseColor
                                        border.color: walletSettingsPage.borderColor
                                        border.width: parent.activeFocus ? 2 : 1
                                        radius: walletSettingsPage.radius
                                    }
                                    rightPadding: 15 + allButton.width
                                    Button {
                                        id: allButton
                                        Accessible.name: qsTr("Use entire balance")
                                        text: qsTr("\uf534")
                                        anchors.right: parent.right
                                        anchors.rightMargin: 10
                                        anchors.verticalCenter: parent.verticalCenter
                                        implicitWidth: 32; implicitHeight: 24
                                        hoverEnabled: true
                                        onClicked: amountField.text = Wallet.getSpendableBalanceText()
                                        background: Rectangle {
                                            color: NeroshopComponents.Style.moneroGrayColor
                                            radius: 10//amountField.background.radius//5
                                        }
                                        contentItem: Text {
                                            text: parent.text
                                            color: "#ffffff"
                                            verticalAlignment: Text.AlignVCenter
                                            horizontalAlignment: Text.AlignHCenter
                                            font.bold: true
                                            font.family: FontAwesome.fontFamily
                                        }
                                        MouseArea {
                                            anchors.fill: parent
                                            onPressed: mouse.accepted = false
                                            cursorShape: Qt.PointingHandCursor
                                        }
                                    }
                                }
                                IconButton {
                                    text: qsTr("Remove recipient")
                                    glyph: FontAwesome.xmark
                                    visible: (recipientRepeater.count > 1)
                                    onClicked: recipientModel.remove(index)
                                }
                            } // RowLayout
                        } // Repeater
                        Row {
                            anchors.horizontalCenter: parent.horizontalCenter
                            spacing: 10
                            PlainButton {
                                id: addRecipientButton
                                text: qsTr("+ Add Recipient")
                                fill: "#506a1a"
                                implicitHeight: 44; implicitWidth: 160
                                enabled: recipientRepeater.count < 15 // one output is needed for the change
                                onClicked: recipientModel.append({})
                            }
                            PlainButton {
                                id: sendButton
                                text: qsTr("Transfer")
                                fill: NeroshopComponents.Style.moneroOrangeColor
                                implicitHeight: 44; implicitWidth: 300
                                enabled: Wallet.opened && !Wallet.transferBusy
                                onClicked: reviewDialog.review()
                            }
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            visible: !Wallet.opened
                            text: qsTr("No wallet is open")
                            color: walletSettingsPage.secondaryTextColor
                        }
                    }
                }
                // The last look before anything is sent
                Dialog {
                    id: reviewDialog
                    property string step: "" // preparing, ready, sending, failed
                    property var details: ({})
                    property string error: ""
                    function review() {
                        if (!Wallet.isSynced()) {
                            messageBox.text = qsTr("wallet must be fully synced with daemon")
                            messageBox.open()
                            return
                        }
                        let recipients = []
                        for (let i = 0; i < recipientRepeater.count; i++) {
                            const row = recipientRepeater.itemAt(i)
                            recipients.push({ address: row.address, amount: row.amount })
                        }
                        details = ({})
                        error = ""
                        passwordField.text = ""
                        passwordError.visible = false
                        step = "preparing"
                        open()
                        cancelButton.forceActiveFocus()
                        Wallet.prepareTransfer(recipients)
                    }
                    function send() {
                        if (step != "ready") return
                        if (settingsDialog.requirePasswordOnWithdrawal && !Wallet.verifyPassword(passwordField.text)) {
                            passwordField.text = ""
                            passwordError.visible = true
                            passwordField.forceActiveFocus()
                            return
                        }
                        step = "sending" // no second click gets through
                        passwordField.text = ""
                        Wallet.confirmTransfer()
                    }
                    onClosed: {
                        if (step != "sending") Wallet.cancelTransfer()
                        step = ""
                        passwordField.text = ""
                    }
                    parent: Overlay.overlay
                    anchors.centerIn: parent
                    width: 640
                    height: Math.min(implicitHeight, parent.height - 20)
                    padding: 20
                    modal: true
                    focus: true
                    closePolicy: step == "sending" ? Popup.NoAutoClose : Popup.CloseOnEscape
                    background: Rectangle {
                        color: NeroshopComponents.Style.getColorsFromTheme()[0]
                        border.color: walletSettingsPage.borderColor
                        radius: 15
                    }
                    contentItem: ColumnLayout {
                        spacing: 12
                        Text {
                            Layout.fillWidth: true
                            text: reviewDialog.step == "failed" ? qsTr("Transfer failed") : qsTr("Confirm transfer")
                            font.bold: true
                            font.pixelSize: 18
                            color: walletSettingsPage.textColor
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: reviewDialog.step != "ready"
                            text: reviewDialog.step == "preparing" ? qsTr("Creating the transaction and calculating the fee…") : reviewDialog.step == "sending" ? qsTr("Sending…") : reviewDialog.error
                            textFormat: Text.PlainText
                            wrapMode: Text.Wrap
                            color: reviewDialog.step == "failed" ? walletSettingsPage.sentColor : walletSettingsPage.textColor
                        }
                        ListView {
                            id: reviewList
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.preferredHeight: contentHeight
                            Layout.minimumHeight: 60
                            visible: reviewDialog.step == "ready"
                            clip: true
                            spacing: 8
                            boundsBehavior: Flickable.StopAtBounds
                            activeFocusOnTab: contentHeight > height
                            Keys.onUpPressed: contentY = Math.max(originY, contentY - 40)
                            Keys.onDownPressed: contentY = Math.min(originY + Math.max(0, contentHeight - height), contentY + 40)
                            model: reviewDialog.details.recipients || []
                            ScrollBar.vertical: ScrollBar { policy: reviewList.contentHeight > reviewList.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded }
                            delegate: Rectangle {
                                width: reviewList.width - 12
                                height: recipientColumn.height + 16
                                color: walletSettingsPage.baseColor
                                radius: 5
                                Column {
                                    id: recipientColumn
                                    x: 8; y: 8
                                    width: parent.width - 16
                                    ValueText { width: parent.width; text: modelData.address; font.family: "monospace" }
                                    ValueText { width: parent.width; text: "%1 XMR".arg(modelData.amount); font.bold: true; horizontalAlignment: TextEdit.AlignRight }
                                }
                            }
                        }
                        GridLayout {
                            Layout.fillWidth: true
                            visible: reviewDialog.step == "ready"
                            columns: 2
                            Text { text: qsTr("Amount"); color: walletSettingsPage.secondaryTextColor }
                            Text { Layout.fillWidth: true; horizontalAlignment: Text.AlignRight; text: "%1 XMR".arg(reviewDialog.details.amount); color: walletSettingsPage.textColor }
                            Text { text: reviewDialog.details.count > 1 ? qsTr("Fee (%1 transactions)").arg(reviewDialog.details.count) : qsTr("Fee"); color: walletSettingsPage.secondaryTextColor }
                            Text { Layout.fillWidth: true; horizontalAlignment: Text.AlignRight; text: "%1 XMR".arg(reviewDialog.details.fee); color: walletSettingsPage.textColor }
                            Text { text: qsTr("Total"); color: walletSettingsPage.textColor; font.bold: true }
                            Text { Layout.fillWidth: true; horizontalAlignment: Text.AlignRight; text: "%1 XMR".arg(reviewDialog.details.total); color: walletSettingsPage.textColor; font.bold: true }
                        }
                        TextField {
                            id: passwordField
                            Layout.fillWidth: true
                            visible: reviewDialog.step == "ready" && settingsDialog.requirePasswordOnWithdrawal
                            echoMode: TextInput.Password
                            inputMethodHints: Qt.ImhSensitiveData
                            placeholderText: qsTr("Wallet password")
                            Accessible.name: placeholderText
                            color: walletSettingsPage.textColor
                            selectByMouse: true
                            background: Rectangle {
                                color: walletSettingsPage.baseColor
                                border.color: walletSettingsPage.borderColor
                                border.width: parent.activeFocus ? 2 : 1
                                radius: 5
                            }
                        }
                        Text {
                            id: passwordError
                            visible: false
                            text: qsTr("Password is incorrect. Try again")
                            color: walletSettingsPage.sentColor
                        }
                        Row {
                            Layout.alignment: Qt.AlignRight
                            spacing: 10
                            PlainButton {
                                id: cancelButton
                                text: reviewDialog.step == "failed" ? qsTr("Close") : qsTr("Cancel")
                                fill: NeroshopComponents.Style.moneroGrayColor
                                implicitHeight: 40; implicitWidth: 120
                                enabled: reviewDialog.step != "sending"
                                onClicked: reviewDialog.close()
                            }
                            PlainButton {
                                text: qsTr("Send")
                                fill: NeroshopComponents.Style.moneroOrangeColor
                                implicitHeight: 40; implicitWidth: 160
                                visible: reviewDialog.step == "ready" || reviewDialog.step == "sending"
                                enabled: reviewDialog.step == "ready" && (!settingsDialog.requirePasswordOnWithdrawal || passwordField.length > 0)
                                onClicked: reviewDialog.send()
                            }
                        }
                    }
                }
            }
            // Receive
            Item {
                id: receiveTab
                RowLayout {
                    anchors.fill: parent
                    spacing: 15
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        spacing: 8
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 5
                            Repeater {
                                model: [qsTr("All"), qsTr("Used"), qsTr("Unused")]
                                delegate: PlainButton {
                                    text: modelData
                                    marked: walletSettingsPage.addressFilter == index
                                    onClicked: walletSettingsPage.addressFilter = index
                                }
                            }
                            Item { Layout.fillWidth: true }
                            PlainButton {
                                text: qsTr("New address")
                                fill: "#506a1a"
                                enabled: Wallet.opened
                                onClicked: {
                                    const result = Wallet.addSubaddress()
                                    if (result.error) {
                                        messageBox.text = result.error
                                        messageBox.open()
                                        return
                                    }
                                    walletSettingsPage.addressFilter = 0
                                    walletSettingsPage.selectedIndex = result.index
                                    walletSettingsPage.loadSubaddresses()
                                    addressList.currentIndex = addressList.count - 1
                                    addressList.positionViewAtEnd()
                                }
                            }
                        }
                        ListView {
                            id: addressList
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            spacing: 4
                            boundsBehavior: Flickable.StopAtBounds
                            activeFocusOnTab: true
                            keyNavigationEnabled: true
                            model: walletSettingsPage.shownSubaddresses
                            Accessible.role: Accessible.List
                            Accessible.name: qsTr("Addresses")
                            onCurrentIndexChanged: if (activeFocus && currentItem) walletSettingsPage.selectedIndex = currentItem.entry.index
                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                            }
                            Text {
                                anchors.centerIn: parent
                                visible: addressList.count == 0
                                text: !Wallet.opened ? qsTr("No wallet is open") : walletSettingsPage.addressFilter == 1 ? qsTr("No used addresses") : qsTr("No unused addresses")
                                color: walletSettingsPage.secondaryTextColor
                            }
                            delegate: Rectangle {
                                readonly property var entry: modelData
                                readonly property bool selected: entry.index === walletSettingsPage.selectedIndex
                                width: addressList.width - 12
                                height: 40
                                radius: 5
                                color: walletSettingsPage.baseColor
                                border.color: selected ? NeroshopComponents.Style.moneroOrangeColor : walletSettingsPage.borderColor
                                border.width: selected ? 2 : 1
                                Accessible.role: Accessible.ListItem
                                Accessible.name: "%1 %2".arg(entry.index).arg(entry.address)
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        walletSettingsPage.selectedIndex = entry.index
                                        addressList.currentIndex = index
                                    }
                                }
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 10; anchors.rightMargin: 4
                                    spacing: 10
                                    Text {
                                        Layout.preferredWidth: 34
                                        text: "#%1".arg(entry.index)
                                        color: walletSettingsPage.secondaryTextColor
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: entry.address
                                        elide: Text.ElideMiddle
                                        font.family: "monospace"
                                        color: walletSettingsPage.textColor
                                    }
                                    Text {
                                        Layout.preferredWidth: 90
                                        text: entry.order ? qsTr("For an order") : entry.index === 0 ? qsTr("Primary") : entry.used ? qsTr("Used") : qsTr("Unused")
                                        color: entry.order ? NeroshopComponents.Style.warningColor : entry.used ? walletSettingsPage.receivedColor : walletSettingsPage.secondaryTextColor
                                    }
                                    IconButton {
                                        text: qsTr("Copy address")
                                        glyph: "\uf0c5"
                                        opacity: entry.order ? 0 : 1
                                        enabled: !entry.order
                                        onClicked: walletSettingsPage.copy(entry.address, qsTr("Address copied"))
                                    }
                                }
                            }
                        }
                    }
                    // The selected address
                    Rectangle {
                        Layout.preferredWidth: 300
                        Layout.fillHeight: true
                        color: walletSettingsPage.baseColor
                        border.color: walletSettingsPage.borderColor
                        radius: 8
                        visible: walletSettingsPage.selectedAddress !== null
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 8
                            readonly property var entry: walletSettingsPage.selectedAddress || ({ address: "", order: false })
                            id: selectedColumn
                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Rectangle {
                                    readonly property real side: Math.max(0, Math.min(parent.width, parent.height, 240))
                                    anchors.centerIn: parent
                                    width: side; height: side
                                    radius: 5
                                    visible: !selectedColumn.entry.order
                                    Image {
                                        Accessible.role: Accessible.Graphic
                                        Accessible.name: qsTr("QR code of the selected address")
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        source: selectedColumn.entry.address && !selectedColumn.entry.order ? "image://wallet_qr/%1".arg(selectedColumn.entry.address) : ""
                                        sourceSize { width: 220; height: 220 }
                                        fillMode: Image.PreserveAspectFit
                                        smooth: false
                                    }
                                }
                                Text {
                                    anchors.centerIn: parent
                                    width: parent.width
                                    visible: selectedColumn.entry.order
                                    text: qsTr("This address belongs to an order. Do not give it to anyone else.")
                                    wrapMode: Text.Wrap
                                    horizontalAlignment: Text.AlignHCenter
                                    color: walletSettingsPage.textColor
                                }
                            }
                            ValueText {
                                Layout.fillWidth: true
                                visible: !selectedColumn.entry.order
                                text: selectedColumn.entry.address
                                font.family: "monospace"
                                font.pointSize: 9
                                horizontalAlignment: TextEdit.AlignHCenter
                            }
                            PlainButton {
                                Layout.alignment: Qt.AlignHCenter
                                visible: !selectedColumn.entry.order
                                text: qsTr("Copy address")
                                onClicked: walletSettingsPage.copy(selectedColumn.entry.address, qsTr("Address copied"))
                            }
                        }
                    }
                }
            }
            // Security
            Item {
                id: securityTab
                Flickable {
                    anchors.fill: parent
                    contentWidth: width; contentHeight: securityColumn.height
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                    }
                    Column {
                        id: securityColumn
                        readonly property bool hasFile: Wallet.opened && Wallet.hasWalletFile()
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.min(parent.width - 20, 800)
                        spacing: 8
                        Text {
                            width: parent.width
                            visible: !securityColumn.hasFile
                            text: !Wallet.opened ? qsTr("No wallet is open") : qsTr("This wallet was opened without a wallet file, so it has no password and its seed phrase is not shown here.")
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignHCenter
                            color: walletSettingsPage.secondaryTextColor
                        }
                        Text {
                            visible: securityColumn.hasFile
                            text: qsTr("Seed phrase")
                            font.bold: true
                            color: walletSettingsPage.textColor
                        }
                        Row {
                            visible: securityColumn.hasFile && walletSettingsPage.seedWords.length == 0
                            spacing: 8
                            PasswordField {
                                id: seedPasswordField
                                width: 320
                                placeholderText: qsTr("Password to show the seed")
                                onAccepted: walletSettingsPage.showSeed()
                            }
                            PlainButton {
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("Show seed phrase")
                                enabled: seedPasswordField.length > 0
                                onClicked: walletSettingsPage.showSeed()
                            }
                        }
                        Text {
                            width: parent.width
                            visible: securityColumn.hasFile && text != ""
                            text: walletSettingsPage.seedError
                            wrapMode: Text.Wrap
                            color: NeroshopComponents.Style.warningColor
                        }
                        Text {
                            width: parent.width
                            visible: walletSettingsPage.seedWords.length > 0
                            text: qsTr("Anyone who has these words can take your money. Do not show them to anyone.")
                            wrapMode: Text.Wrap
                            color: NeroshopComponents.Style.warningColor
                        }
                        Grid {
                            id: seedGrid
                            visible: walletSettingsPage.seedWords.length > 0
                            columns: 5
                            spacing: 5
                            Repeater {
                                model: walletSettingsPage.seedWords
                                delegate: Rectangle {
                                    width: (securityColumn.width - 4 * seedGrid.spacing) / 5; height: 30
                                    color: walletSettingsPage.baseColor
                                    border.color: walletSettingsPage.borderColor
                                    radius: 5
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        x: 10
                                        textFormat: Text.PlainText
                                        text: (index + 1) + ". " + modelData
                                        color: walletSettingsPage.textColor
                                    }
                                }
                            }
                        }
                        Row {
                            visible: walletSettingsPage.seedWords.length > 0
                            spacing: 8
                            PlainButton {
                                text: qsTr("Copy seed phrase")
                                onClicked: {
                                    Wallet.copySeed()
                                    toast.showNotification(qsTr("Copied. The clipboard is cleared after a minute"))
                                }
                            }
                            PlainButton {
                                text: qsTr("Hide")
                                onClicked: walletSettingsPage.hideSeed()
                            }
                        }
                        Text {
                            width: parent.width
                            visible: walletSettingsPage.seedWords.length > 0
                            text: qsTr("The words are hidden again after a minute. Clipboard history tools may keep a copy.")
                            wrapMode: Text.Wrap
                            color: walletSettingsPage.secondaryTextColor
                        }
                        // Change password
                        Column {
                            visible: securityColumn.hasFile && walletSettingsPage.seedWords.length == 0
                            width: parent.width
                            topPadding: 10
                            spacing: 8
                            Text {
                                text: qsTr("Change password")
                                font.bold: true
                                color: walletSettingsPage.textColor
                            }
                            PasswordField {
                                id: currentPasswordField
                                width: 320
                                placeholderText: qsTr("Current password")
                                onAccepted: walletSettingsPage.changePassword()
                            }
                            PasswordField {
                                id: newPasswordField
                                width: 320
                                placeholderText: qsTr("New password (at least 8 characters)")
                                onAccepted: walletSettingsPage.changePassword()
                            }
                            PasswordField {
                                id: confirmPasswordField
                                width: 320
                                placeholderText: qsTr("New password again")
                                onAccepted: walletSettingsPage.changePassword()
                            }
                            PlainButton {
                                text: qsTr("Change password")
                                enabled: !Wallet.transferBusy && currentPasswordField.length > 0 && newPasswordField.length > 0
                                onClicked: walletSettingsPage.changePassword()
                            }
                            Text {
                                width: parent.width
                                visible: text != ""
                                text: walletSettingsPage.passwordMessage
                                wrapMode: Text.Wrap
                                color: walletSettingsPage.passwordChanged ? walletSettingsPage.receivedColor : NeroshopComponents.Style.warningColor
                            }
                        }
                    }
                }
            }
        }
    } // root Layout
}
