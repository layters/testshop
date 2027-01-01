import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import QtGraphicalEffects 1.12 // ColorOverlay
import Qt.labs.platform 1.1 // FileDialog

import FontAwesome 1.0

//import neroshop.namespace 1.0

import "../../components" as NeroshopComponents

Page {
    id: sellerHub
    background: Rectangle {
        color: "transparent"
    }
        
    NeroshopComponents.TabBar {
        id: tabBar
        anchors.top: parent.top
        anchors.topMargin: 20
        anchors.horizontalCenter: parent.horizontalCenter
        model: ["Overview", "Inventory", "Customers"]
        Component.onCompleted: {
            buttonAt(0).checked = true //TODO: make "Inventory" default tab for quicker access to listing products
        }
    }
            
    StackLayout { // TODO: stackview (dashboard) with sections: overview (stats and analytics), inventory management (listing and delisting products), customer order management, reports, etc.
        id: dashboard
        width: parent.width; height: parent.height//2000//anchors.fill: parent
        anchors.top: tabBar.bottom
        anchors.left: parent.left; anchors.right: parent.right // margins can now be applied horizontally
        anchors.bottom: parent.bottom
        anchors.margins: 20
        currentIndex: tabBar.currentIndex
            
        Item {
            id: overviewTab
                // StackLayout child Items' Layout.fillWidth and Layout.fillHeight properties default to true
            ScrollView {
                id: overviewTabScrollable
                anchors.fill: parent
                contentWidth: parent.childrenRect.width//parent.width
                contentHeight: parent.childrenRect.height + 100//* 2
                ScrollBar.vertical.policy: ScrollBar.AsNeeded
                clip: true
                
                ColumnLayout {                
                    anchors.horizontalCenter: parent.horizontalCenter//
                    spacing: 20
                    RowLayout {
                        id: stats
                        Layout.alignment: Qt.AlignHCenter | Qt.AlignTop// <- this is not working :/
                        property real numberTextFontSize: 24
                        property string textColor: "#384364"////(NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#384364"
                        property real boxWidth: 250//(scrollView.width / 3) - 20//scrollView.width / statsRepeater.count
                        property real boxHeight: 110
                        property real boxRadius: 6
                        spacing: 15
                        property bool useDefaultBoxColor: true//false
                        property string boxColor: "#ffffff"////(NeroshopComponents.Style.darkTheme) ? "#384364" : "#ffffff"
                        // Products (listed)
                        Rectangle {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: qsTr("Products: %1").arg(User.productsCount)
                            Layout.preferredWidth: stats.boxWidth
                            Layout.preferredHeight: stats.boxHeight
                            color: stats.useDefaultBoxColor ? stats.boxColor : "#e9eefc"
                            radius: stats.boxRadius
                    
                            Item {
                                anchors.fill: parent
                                anchors.centerIn: parent
                        
                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: parent.left; anchors.leftMargin: width / 2
                                    width: 64; height: 64
                                    color: "#e9eefc"
                                    radius: 50
                                    Image {
                                        id: productIcon
                                        source: "qrc:/assets/images/open_parcel.png"
                                        width: 32; height: 32
                                        anchors.centerIn: parent
                                    }
                            
                                    ColorOverlay {
                                        anchors.fill: productIcon
                                        source: productIcon
                                        color: "#4169e1"
                                        visible: productIcon.visible
                                    }
                                }
                            
                                Item {
                                    anchors.right: parent.children[0].right; anchors.rightMargin: -(contentWidth + 20)
                                    anchors.top: parent.children[0].top
                            
                                    Text {
                                        text: User.productsCount//"0"//"5430"
                                        font.bold: true
                                        font.pointSize: stats.numberTextFontSize
                                        color: stats.textColor
                                    }
                    
                                    Text {
                                        text: "Products"
                                        //font.bold: true
                                        color: stats.textColor
                                        anchors.left: parent.children[0].left
                                        anchors.top: parent.children[0].bottom; anchors.topMargin: 10
                                    }
                                }
                            }
                        }
                        // Sales (the total number of completed orders)
                        Rectangle {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: qsTr("Sales: %1").arg("0")
                            Layout.preferredWidth: stats.boxWidth
                            Layout.preferredHeight: stats.boxHeight
                            color: stats.useDefaultBoxColor ? stats.boxColor : "#eff5ef"
                            radius: stats.boxRadius
                    
                            Item {
                                anchors.fill: parent
                                anchors.centerIn: parent
                        
                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: parent.left; anchors.leftMargin: width / 2
                                    width: 64; height: 64
                                    color: "#eff5ef"
                                    radius: 50
                                    Image {
                                        id: salesIcon
                                        source: "qrc:/assets/images/increase.png"
                                        width: 32; height: 32
                                        anchors.centerIn: parent
                                    }
                            
                                    ColorOverlay {
                                        anchors.fill: salesIcon
                                        source: salesIcon
                                        color: "#8fbc8f"
                                        visible: salesIcon.visible
                                    }
                                }
                        
                                Item {
                                    anchors.right: parent.children[0].right; anchors.rightMargin: -(contentWidth + 20)
                                    anchors.top: parent.children[0].top
                            
                                    Text {
                                        text: "0"//"17440"
                                        font.bold: true
                                        font.pointSize: stats.numberTextFontSize
                                        color: stats.textColor
                                    }
                    
                                    Text {
                                        text: "Sales"
                                        //font.bold: true
                                        color: stats.textColor
                                        anchors.left: parent.children[0].left
                                        anchors.top: parent.children[0].bottom; anchors.topMargin: 10
                                    }
                                }
                            }
                        }
                        // Ratings/Feedback/Reputation
                        Rectangle {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: qsTr("Reputation: %1").arg(User.getReputation() + "%")
                            Layout.preferredWidth: stats.boxWidth
                            Layout.preferredHeight: stats.boxHeight
                            color: stats.useDefaultBoxColor ? stats.boxColor : "#fffbe5"
                            radius: stats.boxRadius
                    
                            Item {
                                anchors.fill: parent
                                anchors.centerIn: parent
                        
                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: parent.left; anchors.leftMargin: width / 2
                                    width: 64; height: 64
                                    color: "#fffbe5"
                                    radius: 50
                                    Image {
                                        id: ratingIcon
                                        source: "qrc:/assets/images/rating.png"
                                        width: 32; height: 32
                                        anchors.centerIn: parent
                                    }
                            
                                    ColorOverlay {
                                        anchors.fill: ratingIcon
                                        source: ratingIcon
                                        color: "#ffd700"//"#e6c200"
                                        visible: ratingIcon.visible
                                    }
                                }
                        
                                Item {
                                    anchors.right: parent.children[0].right; anchors.rightMargin: -(contentWidth + 20)
                                    anchors.top: parent.children[0].top
                            
                                    Text {
                                        text: qsTr("%1%2").arg(User.getReputation()).arg("%")
                                        font.bold: true
                                        font.pointSize: stats.numberTextFontSize
                                        color: stats.textColor
                                    }
                    
                                    Text {
                                        text: "Reputation"
                                        //font.bold: true
                                        color: stats.textColor
                                        anchors.left: parent.children[0].left
                                        anchors.top: parent.children[0].bottom; anchors.topMargin: 10
                                    }
                                }
                            }
                        }
                    } // Row
                // TODO: show recent/pending orders from customers, show seller's top-selling products, show customer reviews on seller products
                } // ColumnLayout
            } // ScrollView 
        } // overview tab
            
        Item {
            id: inventoryTab
            // StackLayout child Items' Layout.fillWidth and Layout.fillHeight properties default to true

            ScrollView {
                id: inventoryTabScrollable
                // Qt 5 may give the stack child the full page width on resize,
                // including both margins. Use the stack's actual viewport.
                width: dashboard.width
                height: dashboard.height
                contentWidth: width
                contentHeight: inventoryManager.implicitHeight
                ScrollBar.vertical.policy: ScrollBar.AsNeeded
                clip: true
                
                ColumnLayout {
                    id: inventoryManager
                    width: parent.width////; height: childrenRect.height////anchors.fill: parent
                    ////spacing: 5
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 40
                        TextField {
                            id: inventorySearchField
                            onVisibleChanged: if (!visible) focus = false
                            objectName: "inventorySearchField"
                            anchors.left: parent.left
                            width: Math.min(460, Math.max(0, removeInventorySelection.x - 14))
                            height: 40
                            selectByMouse: true
                            Shortcut {
                                sequences: [StandardKey.Find]
                                enabled: inventoryTab.visible && inventorySearchField.enabled &&
                                         !productDialog.visible && !removeProductsMessageBox.visible
                                onActivated: {
                                    inventorySearchField.forceActiveFocus()
                                    inventorySearchField.selectAll()
                                }
                            }
                            placeholderText: qsTr("Search by product name")
                            Accessible.name: placeholderText
                            readonly property bool dark: NeroshopComponents.Style.darkTheme
                            color: dark ? "#ffffff" : "#181a1b"
                            placeholderTextColor: dark ? "#b9b9c5" : "#5f6069"
                            leftPadding: 36
                            rightPadding: clearSearch.visible ? 42 : 12
                            background: Rectangle {
                                radius: 5
                                color: inventorySearchField.dark ? "#101014" : "#ffffff"
                                border.color: inventorySearchField.activeFocus ? (inventorySearchField.dark ? "#a89ad2" : "#64518c") : "#81818a"
                                border.width: inventorySearchField.activeFocus ? 2 : 1
                            }
                            Text {
                                anchors.left: parent.left
                                anchors.leftMargin: 12
                                anchors.verticalCenter: parent.verticalCenter
                                text: "\uf002"
                                font.family: FontAwesome.fontFamily
                                color: inventorySearchField.placeholderTextColor
                            }
                            function resetQuery() {
                                clear()
                                forceActiveFocus()
                            }
                            Keys.onEscapePressed: function(event) {
                                event.accepted = text.length > 0
                                if (event.accepted) resetQuery()
                            }
                            Button {
                                id: clearSearch
                                objectName: "clearInventorySearch"
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.rightMargin: 4
                                width: 32; height: 32
                                visible: inventorySearchField.text.length > 0
                                Accessible.name: qsTr("Clear inventory search")
                                onClicked: inventorySearchField.resetQuery()
                                background: Rectangle {
                                    radius: 4
                                    color: parent.hovered || parent.activeFocus ? "#6b5b95" : "transparent"
                                }
                                contentItem: Text {
                                    text: "×"
                                    font.pixelSize: 21
                                    color: parent.hovered || parent.activeFocus ? "#ffffff" : inventorySearchField.color
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                        Button {
                            id: addProductButton
                            anchors.right: parent.right
                            width: Math.min(168, Math.max(126, contentItem.implicitWidth + 36))
                            height: 40
                            text: qsTr("+ Add Item")
                            Accessible.name: text
                            hoverEnabled: true
                            background: Rectangle {
                                radius: 5
                                color: parent.down ? "#445f12" : parent.hovered ? "#58751c" : "#506d13"
                                border.color: parent.activeFocus ? "#a89ad2" : "transparent"
                                border.width: 2
                            }
                            contentItem: Text {
                                text: parent.text
                                color: "#ffffff"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }
                            onClicked: productDialog.open()
                        }
                        Button {
                            id: removeInventorySelection
                            anchors.right: addProductButton.left
                            anchors.rightMargin: 12
                            width: Math.min(188, Math.max(164, contentItem.implicitWidth + 24))
                            height: 40
                            text: qsTr("Remove selection")
                            Accessible.name: text
                            enabled: inventoryTable.selectionCount > 0
                            hoverEnabled: true
                            readonly property bool dark: NeroshopComponents.Style.darkTheme
                            background: Rectangle {
                                radius: 5
                                color: parent.down ? "#7f292b" : parent.hovered && parent.enabled ? "#9c3338" : "transparent"
                                border.color: parent.enabled ? (parent.dark ? "#ed9295" : "#872629") : (parent.dark ? "#525259" : "#89898f")
                                border.width: parent.activeFocus ? 2 : 1
                            }
                            contentItem: Text {
                                text: parent.text
                                color: !parent.enabled ? (parent.dark ? "#a7a7af" : "#4e4e54") :
                                       parent.hovered || parent.down ? "#ffffff" : parent.dark ? "#ffb0b1" : "#78171b"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }
                            onClicked: inventoryTable.beginRemoval()
                        }
                    }
                    // Keep the search local to Inventory, independent of the catalog search.
                    RowLayout {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        NeroshopComponents.CheckBox {
                            id: showOutOfStockProductsBox
                            objectName: "includeOutOfStock"
                            Layout.preferredWidth: 20; Layout.preferredHeight: 20
                            shapeType: NeroshopComponents.CheckBox.ShapeType.Block
                            text: qsTr("Show out of stock items")
                            Accessible.name: text
                            textColor: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                            color: checked && NeroshopComponents.Style.darkTheme ? "#e8ddfa" : "transparent"
                            checked: true
                            MouseArea {
                                anchors.left: parent.right
                                width: Math.max(0, parent.contentItem.implicitWidth - parent.width)
                                height: parent.height
                                cursorShape: Qt.PointingHandCursor
                                onClicked: showOutOfStockProductsBox.toggle()
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            Layout.rightMargin: 16
                            visible: inventoryTable.selectionCount > 0
                            color: NeroshopComponents.Style.darkTheme ? "#dcd6ed" : "#39304f"
                            text: qsTr("%1 selected").arg(inventoryTable.selectionCount)
                        }
                        Label {
                            objectName: "inventoryResultCount"
                            Layout.alignment: Qt.AlignRight
                            color: NeroshopComponents.Style.darkTheme ? "#c6c6d0" : "#363640"
                            text: qsTr("%1 of %2").arg(inventoryTable.list.count).arg(inventoryTable.totalCount)
                        }
                    }
                    // Inventory table    
                    Frame {      
                        Layout.fillWidth: true
                        Layout.preferredHeight: inventoryTable.implicitHeight + topPadding + bottomPadding
                        background: Rectangle {
                            radius: 3
                            color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#17171c" : "#181a1b") : "#c9c9cd"
                            border.color: inventoryTable.columnBorderColor
                        }
                        NeroshopComponents.InventoryTable {
                            id: inventoryTable
                            width: parent.width
                            searchText: inventorySearchField.text
                            includeOutOfStock: showOutOfStockProductsBox.checked
                            onConfirmationRequested: removeProductsMessageBox.open()
                        }
                    }
                    // ProductDialog popup
                    NeroshopComponents.ProductDialog {
                        id: productDialog
                        anchors.centerIn: Overlay.overlay////parent
                    }
                    // RemoveProduct message prompt
                    NeroshopComponents.MessageBox {
                        id: removeProductsMessageBox
                        x: mainWindow.x + (mainWindow.width - this.width) / 2
                        y: mainWindow.y + (mainWindow.height - this.height) / 2
                        title: qsTr("Remove listings")
                        text: inventoryTable.removalCount === 1
                              ? qsTr("Permanently remove this listing?")
                              : qsTr("Permanently remove %1 selected listings?").arg(inventoryTable.removalCount)
                        buttonModel: [qsTr("Cancel"), qsTr("Remove")]
                        onVisibleChanged: if (!visible) inventoryTable.cancelRemoval()
                        buttonRow.state: "centered"; buttonRow.width: 300 // buttons should fill the row width
                        Component.onCompleted: {
                            buttonAt(0).color = "#41444d"
                            buttonAt(0).onClickedCallback = function() {
                                inventoryTable.cancelRemoval()
                                removeProductsMessageBox.close()
                            }
                            buttonAt(1).color = "#982e2e"
                            buttonAt(1).onClickedCallback = function() {
                                inventoryTable.removeSelectedItems()
                                removeProductsMessageBox.close()
                            }
                        }    
                    }
                }
            } // ScrollView
        } // inventoryTab
            
        Item {
            id: customerOrdersTab
            //width: parent.width; height: childrenRect.height////anchors.fill: parent
            // TODO: order status: pending, unpaid, delivered/completed, refunded, etc.
            /*ScrollView {
                id: customerOrdersTabScrollable
                anchors.fill: parent//anchors.margins: 20
                contentWidth: parent.childrenRect.width//parent.width
                contentHeight: parent.childrenRect.height * 3//parent.height
                ScrollBar.vertical.policy: ScrollBar.AlwaysOn////AsNeeded
                clip: true*/
                
                /*ColumnLayout {
                    id: orders
                    width: parent.width//; height: childrenRect.height
                    anchors.left: parent.left; anchors.right: parent.right
                    anchors.margins: 20//anchors.leftMargin: 10; anchors.rightMargin: 10
                    
                    NeroshopComponents.Table {
                        id: orderRequestTable
                        Layout.preferredWidth: parent.width////Layout.fillWidth: true
                        Layout.preferredHeight: 500////Layout.fillHeight: true
                        Layout.alignment: Qt.AlignHCenter
                    }
                }*/
            ////}            
        } 
    } // StackLayout
}
