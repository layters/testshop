import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12

import "../components" as NeroshopComponents

Page {
    id: cartPage
    background: Rectangle { color: "transparent" }

    function removeUnits(key, units) {
        if (!User.removeFromCart(key, units)) {
            messageBox.text = qsTr("Could not update your cart. Sign in again to reload saved quantities.")
            messageBox.open()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 16
        spacing: 12

        Label {
            text: User.logged ? qsTr("Your cart is empty.") : qsTr("Sign in to view your cart.")
            visible: cartList.count === 0
            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
            Layout.alignment: Qt.AlignHCenter
        }
        ListView {
            id: cartList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: User.logged ? User.cartItems : []
            ScrollBar.vertical: ScrollBar {}
            delegate: RowLayout {
                width: cartList.width - 16
                height: 64
                spacing: 12
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Label {
                        Layout.fillWidth: true
                        text: modelData.name || qsTr("Listing name unavailable")
                        textFormat: Text.PlainText
                        font.bold: true
                        color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.fillWidth: true
                        text: modelData.key
                        textFormat: Text.PlainText
                        elide: Text.ElideMiddle
                        opacity: 0.75
                        color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                    }
                }
                Label { text: qsTr("Qty. %1").arg(modelData.quantity); color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000" }
                Button {
                    text: qsTr("−1")
                    enabled: modelData.quantity > 1
                    onClicked: cartPage.removeUnits(modelData.key, 1)
                }
                Button {
                    text: qsTr("Remove")
                    onClicked: cartPage.removeUnits(modelData.key, modelData.quantity)
                }
            }
        }
        Button {
            text: qsTr("Checkout")
            Layout.fillWidth: true
            enabled: User.logged && cartList.count > 0
            onClicked: pageStack.pushPage("qrc:/qml/pages/OrderCheckoutPage.qml", StackView.Immediate)
        }
    }
}
