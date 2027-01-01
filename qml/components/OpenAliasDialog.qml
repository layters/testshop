import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12

Dialog {
    id: dialog
    title: qsTr("OpenAlias")
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    anchors.centerIn: Overlay.overlay
    width: Math.min(540, Overlay.overlay ? Overlay.overlay.width - 32 : 540)

    padding: 15
    palette.windowText: "#000000"
    background: Rectangle {
        color: "#a0a0a0"
        border.color: "#d9d9d9"
        radius: 10
    }
    header: Rectangle {
        implicitHeight: 40
        color: "#323232"
        radius: 10
        Text {
            anchors.centerIn: parent
            text: dialog.title
            color: "#ffffff"
            font.bold: true
        }
    }

    component ActionButton: Button {
        property color buttonColor: "#66578e"
        implicitHeight: contentItem.implicitHeight + 20
        horizontalPadding: 24
        background: Rectangle {
            radius: 18
            color: parent.enabled ? parent.buttonColor : "#808080"
        }
        contentItem: Text {
            text: parent.text
            color: "#ffffff"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }

    property var wallet
    property var proxyManager
    property var resolver
    property var recipient: null
    property string originalAlias
    property int network
    readonly property bool validAddress: resolver && resolver.candidate.length > 0 &&
                                         wallet && wallet.opened && wallet.isValidAddress(resolver.candidate)

    function begin(field) {
        if (!wallet.opened) return
        resolver.cancel()
        originalAlias = field.text
        network = wallet.getNetworkType()
        recipient = field
        open()
    }

    function sameRecipient() {
        return opened && recipient && recipient.visible && recipient.text === originalAlias &&
                wallet.opened && wallet.getNetworkType() === network
    }

    function confirmAddress() {
        if (!sameRecipient() || resolver.busy || !validAddress ||
                !resolver.isCurrent(originalAlias, endpoint.text) ||
                !wallet.isValidAddress(resolver.candidate)) return
        const address = resolver.candidate
        const field = recipient
        close()
        field.text = address
    }

    onAboutToHide: {
        resolver.cancel()
        recipient = null
        originalAlias = ""
    }

    Connections {
        target: dialog.recipient || null
        function onTextChanged() { dialog.close() }
        function onVisibleChanged() { if (!dialog.recipient || !dialog.recipient.visible) dialog.close() }
    }
    Connections {
        target: dialog.wallet || null
        function onWalletChanged() { dialog.close() }
        function onIsOpenedChanged() { dialog.close() }
    }
    Connections {
        target: dialog.proxyManager || null
        function onNetworkProxyChanged() { dialog.close() }
    }

    contentItem: ColumnLayout {
        spacing: 12

        Label {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            objectName: "originalAlias"
            text: dialog.originalAlias
            wrapMode: Text.WrapAnywhere
            font.bold: true
        }
        Label {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            text: qsTr("Choose a trusted DNS-over-HTTPS resolver. It will see this name via the proxy. The wallet relies on the resolver’s DNSSEC checks and does not verify DNSSEC locally.")
        }
        TextField {
            id: endpoint
            objectName: "endpoint"
            Layout.fillWidth: true
            text: "https://dns.quad9.net/dns-query"
            color: "#000000"
            background: Rectangle { radius: 5 }
            placeholderText: qsTr("HTTPS resolver URL")
            selectByMouse: true
            onTextChanged: if (dialog.resolver) dialog.resolver.cancel()
        }
        ActionButton {
            objectName: "lookup"
            text: dialog.resolver.busy ? qsTr("Looking up…") : qsTr("Look up")
            enabled: !dialog.resolver.busy && endpoint.text.length > 0 && dialog.sameRecipient()
            onClicked: {
                if (dialog.sameRecipient()) dialog.resolver.lookup(dialog.originalAlias, endpoint.text)
            }
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            textFormat: Text.PlainText
            wrapMode: Text.WordWrap
            objectName: "error"
            text: dialog.resolver.error || (dialog.resolver.candidate && !dialog.validAddress
                  ? qsTr("The address is invalid for this wallet network.") : "")
        }
        Label {
            Layout.fillWidth: true
            visible: dialog.validAddress
            wrapMode: Text.WordWrap
            text: qsTr("Check the entire Monero address before using it. This will only fill the recipient field.")
        }
        Label {
            Layout.fillWidth: true
            visible: text.length > 0
            objectName: "recipientName"
            text: dialog.validAddress ? dialog.resolver.recipientName : ""
            textFormat: Text.PlainText
            wrapMode: Text.WrapAnywhere
            font.bold: true
        }
        Label {
            Layout.fillWidth: true
            visible: dialog.validAddress
            objectName: "address"
            text: dialog.validAddress ? dialog.resolver.candidate : ""
            textFormat: Text.PlainText
            wrapMode: Text.WrapAnywhere
            font.family: "monospace"
        }
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            spacing: 10
            ActionButton {
                objectName: "cancel"
                buttonColor: "#4c4c4c"
                text: qsTr("Cancel")
                onClicked: dialog.close()
            }
            ActionButton {
                objectName: "useAddress"
                text: qsTr("Use address")
                enabled: dialog.validAddress && dialog.sameRecipient()
                onClicked: dialog.confirmAddress()
            }
        }
    }
}
