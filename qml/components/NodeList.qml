import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12

import FontAwesome 1.0

import "." as NeroshopComponents

Item {
    id: root
    property var customNodes: []
    // ListView can briefly select row zero while replacing the model.
    property string selectedNode: ""

    function rowsFor(nodes) {
        const rows = Array.prototype.filter.call(nodes || [], row => row && settingsDialog.nodeKey(row.address))
        for (const address of customNodes) {
            if (!rows.some(row => settingsDialog.nodeKey(row.address) === settingsDialog.nodeKey(address)))
                rows.push({address: address, available: false, last_height: 0, fallback: true})
        }
        return rows
    }

    function restoreSelection() {
        const saved = settingsDialog.nodeKey(settingsDialog.lastSelectedNode)
        const rows = listView.model || []
        const index = saved ? rows.findIndex(row => settingsDialog.nodeKey(row.address) === saved)
                            : (rows.length ? 0 : -1)
        selectedNode = index >= 0 ? rows[index].address : ""
        listView.currentIndex = index
        if (index >= 0) listView.positionViewAtIndex(index, ListView.Contain)
    }

    BusyIndicator {
        id: busyIndicator
        running: WalletNodeProvider.loadingNodes
        visible: WalletNodeProvider.loadingNodes
        anchors.centerIn: parent
    }
    
    ColumnLayout {
        anchors.fill: parent
        spacing: 2

        RowLayout {
            Layout.fillWidth: true
            spacing: 2
            property real titleBoxRadius: 3

            Rectangle {
                Layout.fillWidth: true
                Layout.minimumHeight: 25
                color: "#6c6c6f"
                radius: parent.titleBoxRadius

                Label {
                    text: qsTr("Node")
                    color: "white"
                    anchors {
                        horizontalCenter: parent.horizontalCenter//left: parent.left;leftMargin: 4
                        verticalCenter: parent.verticalCenter
                    }
                }
            }

            Rectangle {
                id: heightTitle
                Layout.minimumWidth: 100//50
                Layout.minimumHeight: 25
                color: "#6c6c6f"
                radius: parent.titleBoxRadius

                Label {
                    text: qsTr("Height")
                    color: "white"
                    anchors {
                        horizontalCenter: parent.horizontalCenter//left: parent.left; leftMargin: 4
                        verticalCenter: parent.verticalCenter
                    }
                }
            }
        }
        
        ListView {
            id: listView
            clip: true
            Layout.fillWidth: true
            Layout.fillHeight: true
            ScrollBar.vertical: ScrollBar { }
            model: root.rowsFor(WalletNodeProvider.nodes)
            enabled: !WalletNodeProvider.loadingNodes
            currentIndex: -1
            onModelChanged: root.restoreSelection()
            Component.onCompleted: root.restoreSelection()
            delegate: Item {
                width: listView.width
                height: 25

                Rectangle {
                    anchors.fill: parent
                    color: parent.ListView.isCurrentItem ? "#ff8b3d" : "transparent"
                    radius: 3
                }
                
                function saveSelectedNode() {
                    listView.currentIndex = index
                    listView.positionViewAtIndex(index, ListView.Contain)
                    root.selectedNode = modelData.address
                    settingsDialog.lastSelectedNode = modelData.address
                    settingsDialog.clearCustomNode()
                    settingsDialog.save()
                }

                MouseArea {
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData.fallback ? modelData.address : qsTr("%1, %2, height %3").arg(modelData.address).arg(modelData.available ? qsTr("Online") : qsTr("Offline")).arg(modelData.last_height)
                    Accessible.selectable: true
                    Accessible.selected: parent.ListView.isCurrentItem
                    Accessible.onPressAction: clicked(null)
                    activeFocusOnTab: true
                    onActiveFocusChanged: activeFocus ? entered() : exited() // same highlight and hint as hover
                    Keys.onSpacePressed: if (!event.isAutoRepeat) clicked(null)
                    Keys.onReturnPressed: if (!event.isAutoRepeat) clicked(null)
                    Keys.onEnterPressed: if (!event.isAutoRepeat) clicked(null) // keypad
                    id: mouseArea
                    anchors.fill: parent
                    onClicked: {
                        saveSelectedNode()
                    }
                }

                RowLayout {
                    id: delegateRow
                    anchors.fill: parent

                    Label {
                        id: nodeStatusLabel
                        Accessible.ignored: true // part of the row name
                        text: modelData.fallback ? qsTr("\uf1ce") : (status ? qsTr("\uf14a") : qsTr(FontAwesome.squareXmark))//"✅" : "❌"
                        color: modelData.fallback ? "royalblue" : (status ? "#698b22" : "#dd4b4b")
                        font.bold: true
                        font.family: FontAwesome.fontFamily
                        Layout.maximumWidth: 25
                        property bool status: modelData.available
                    }

                    Label {
                        id: nodeAddressLabel
                        Accessible.ignored: true // part of the row name
                        Layout.fillWidth: true
                        text: modelData.address//"node.neroshop.org:38081"//:18081"
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"//delegateRow.parent.ListView.isCurrentItem ? "#471d00" : ((NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000")
                        font.bold: delegateRow.parent.ListView.isCurrentItem ? true : false
                        elide: Label.ElideRight
                    }

                    Label {
                        id: nodeHeightLabel
                        Accessible.ignored: true // part of the row name
                        Layout.minimumWidth: heightTitle.width//50
                        Layout.maximumWidth: heightTitle.width//50
                        text: modelData.fallback ? "- -" : modelData.last_height
                        color: nodeAddressLabel.color
                        font.bold: nodeAddressLabel.font.bold
                        elide: Label.ElideRight
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }
    }
}
