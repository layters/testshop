import QtQuick 2.12
import QtQuick.Controls 2.12
import QtTest 1.2
import "../../qml/components" as Components

Item {
    width: 800
    height: 600

    TextField {
        id: recipient
    }

    QtObject {
        id: fakeWallet
        property bool opened: true
        property int network: 1
        property bool valid: true
        signal walletChanged()
        signal isOpenedChanged()
        function getNetworkType() { return network }
        function isValidAddress(value) { return valid && value === testCase.address }
    }

    QtObject {
        id: proxy
        property bool torEnabled: false // I2P also has torEnabled == false.
        signal networkProxyChanged()
    }

    QtObject {
        id: fakeResolver
        property bool busy: false
        property string recipientName: "<b>Alice</b>"
        property string candidate: ""
        property string error: ""
        property bool current: true
        property int lookups: 0
        function isCurrent(alias, endpoint) { return current }
        function lookup(alias, endpoint) { ++lookups; busy = true }
        function cancel() { candidate = ""; busy = false }
    }

    Components.OpenAliasDialog {
        id: dialog
        wallet: fakeWallet
        proxyManager: proxy
        resolver: fakeResolver
    }

    TestCase {
        id: testCase
        name: "OpenAliasDialog"
        when: windowShown
        readonly property string aliasText: "donate@example.org"
        readonly property string address: "4".repeat(106)

        function init() {
            fakeWallet.opened = true
            recipient.visible = true
            recipient.text = aliasText
            fakeWallet.valid = true
            fakeWallet.network = 1
            fakeResolver.current = true
            fakeResolver.lookups = 0
            dialog.begin(recipient)
            tryCompare(dialog, "opened", true)
            compare(fakeResolver.lookups, 0)
            compare(findChild(dialog.contentItem, "endpoint").text, "https://dns.quad9.net/dns-query")
            findChild(dialog.contentItem, "lookup").clicked()
            compare(fakeResolver.lookups, 1)
            fakeResolver.busy = false
            fakeResolver.candidate = address
            compare(recipient.text, aliasText)
        }

        function cleanup() {
            dialog.close()
            findChild(dialog.contentItem, "endpoint").text = "https://dns.quad9.net/dns-query"
            tryCompare(dialog, "visible", false)
        }

        function test_walletClosedDuringLookup() {
            fakeResolver.busy = true
            fakeWallet.opened = false
            fakeWallet.isOpenedChanged()
            tryCompare(dialog, "visible", false)
            verify(!fakeResolver.busy)
            compare(fakeResolver.candidate, "")
            compare(recipient.text, aliasText)
        }

        function test_escape() {
            keyClick(Qt.Key_Escape)
            tryCompare(dialog, "visible", false)
            compare(recipient.text, aliasText)
            compare(fakeResolver.candidate, "")
        }

        function test_explicitConfirmation() {
            compare(findChild(dialog.contentItem, "originalAlias").text, aliasText)
            const name = findChild(dialog.contentItem, "recipientName")
            compare(name.text, fakeResolver.recipientName)
            compare(name.textFormat, Text.PlainText)
            compare(findChild(dialog.contentItem, "address").text, address)
            verify(findChild(dialog.contentItem, "useAddress").enabled)
            findChild(dialog.contentItem, "useAddress").clicked()
            compare(recipient.text, address)
        }

        function test_cancel() {
            findChild(dialog.contentItem, "cancel").clicked()
            tryCompare(dialog, "visible", false)
            compare(recipient.text, aliasText)
            compare(fakeResolver.candidate, "")
        }

        function test_wrongNetworkAddress() {
            fakeWallet.valid = false
            verify(findChild(dialog.contentItem, "error").text.indexOf("wallet network") >= 0)
            verify(!findChild(dialog.contentItem, "useAddress").enabled)
            findChild(dialog.contentItem, "useAddress").clicked()
            compare(recipient.text, aliasText)
        }

        function test_edit() {
            recipient.text = "other@example.org"
            tryCompare(dialog, "visible", false)
            compare(fakeResolver.candidate, "")
            compare(recipient.text, "other@example.org")
        }

        function test_endpointChanged() {
            findChild(dialog.contentItem, "endpoint").text += "2"
            compare(fakeResolver.candidate, "")
            verify(!findChild(dialog.contentItem, "useAddress").enabled)
        }

        function test_lateProxySwitch() {
            fakeResolver.current = false
            findChild(dialog.contentItem, "useAddress").clicked()
            compare(recipient.text, aliasText)
        }

        function test_hiddenRecipient() {
            recipient.visible = false
            tryCompare(dialog, "visible", false)
            compare(fakeResolver.candidate, "")
        }

        function test_proxyChanged() {
            proxy.networkProxyChanged()
            tryCompare(dialog, "visible", false)
            compare(recipient.text, aliasText)
        }

        function test_walletChanged() {
            fakeWallet.walletChanged()
            tryCompare(dialog, "visible", false)
            compare(recipient.text, aliasText)
        }

        function test_networkChanged() {
            fakeWallet.network = 2
            findChild(dialog.contentItem, "useAddress").clicked()
            compare(recipient.text, aliasText)
        }
    }
}
