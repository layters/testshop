import QtQuick 2.12
import QtQuick.Controls 2.12
//import QtQuick.Layouts 1.12

import neroshop.ListingsModel 1.0

import "." as NeroshopComponents

Item {
    id: searchBar
    width: childrenRect.width; height: childrenRect.height
    property string searchTerm
    property var model: ListingsModel {
        active: searchBar.searchTerm.length > 0
        searchTerm: searchBar.searchTerm
        hideNsfw: settingsDialog.hideNsfwProducts
        hideIllicit: settingsDialog.hideIllicitProducts
    }
    Timer { // Search when the user stops typing
        id: searchTimer
        interval: 300
        onTriggered: searchBar.searchTerm = searchField.text
    }
    property alias searchButton: searchButton
    property alias searchField: searchField
    TextField {
        id: searchField
        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"// textColor
        width: 400; height: 40
        selectByMouse: true
        placeholderText: qsTr("Search")
        Accessible.name: placeholderText
        
        background: Rectangle { 
            color: (NeroshopComponents.Style.darkTheme) ? "#101010" : "#efefef"
            radius: 5
        }
        onTextChanged: searchTimer.restart()
        Keys.onEnterPressed: searchButton.activate()
        Keys.onReturnPressed: searchButton.activate()
    }

    Button {
        id: searchButton
        text: qsTr("Search")
        display: AbstractButton.IconOnly//AbstractButton.TextBesideIcon
        hoverEnabled: true
        anchors.left: searchField.right
        anchors.leftMargin: 5//1
        anchors.top: searchField.top
        width: 50; height: searchField.height
        property alias cursorShape: mouseArea.cursorShape
        
        icon.source: "qrc:/assets/images/search.png"//neroshopResourceDir + "/search.png"
        icon.color: "#ffffff"
                        
        background: Rectangle {
            color: parent.hovered ? "#66578e" : "#8071a8"//"#40404f"
            radius: searchField.background.radius
        }     
        
        function activate() { 
            ////if(searchField.length < 1) return;
            searchButton.forceActiveFocus()
            console.log("Searching for " + searchField.text)
            navBar.uncheckAllButtons()
            suggestionsPopup.close()
            pageStack.pushPageWithProperties("qrc:/qml/pages/CatalogPage.qml", {"searchTerm": searchField.text}, StackView.Immediate)
            //console.log("page Loader Item (CatalogPage):", pageLoader.item)
            //console.log("page Loader Item (CatalogPage.catalog):", pageLoader.catalog)//.item)
        
        }
        
        onClicked: {
            searchButton.activate()
        }
        
        MouseArea {
            id: mouseArea
            anchors.fill: parent
            onPressed: mouse.accepted = false
            cursorShape: Qt.PointingHandCursor
        }
    }
    
    Popup {
        id: suggestionsPopup
        width: searchField.width// + (searchButton.anchors.leftMargin + searchButton.width)
        height: Math.min(suggestionsList.contentHeight, (suggestionsList.delegateHeight * suggestionsPopup.maxSuggestions))
        y: searchField.height + 1
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        visible: (searchField.activeFocus && searchField.text.length > 0 && suggestionsList.count > 0) ? true : false
        background: Rectangle {
            color: suggestionsList.interactive ? "transparent" : "red"
        }
        property int maxSuggestions: 10 // This is the max suggestions shown on the scrollview at a time rather
        property var baseModel: searchBar.model
        property var rootItem: searchBar
        property alias searchField: searchField

        ListView {
            id: suggestionsList
            anchors.centerIn: parent
            width: suggestionsPopup.width
            height: suggestionsPopup.height
            clip: true
            interactive: false // Set to true for scrollbar to work with mouse wheel (but then it flicks x.x)
            ScrollBar.vertical: ScrollBar { }
            property real delegateHeight: 32
            model: {
                let uniqueProductNames = [];
                let items = suggestionsPopup.baseModel;
                for (let i = 0; i < items.count && uniqueProductNames.length < suggestionsPopup.maxSuggestions; i++) { // The list does not scroll
                    let item = items.get(i);
                    let lowercaseName = item.product_name.toLowerCase(); // Convert to lowercase
                    if (uniqueProductNames.indexOf(lowercaseName) === -1) {
                        uniqueProductNames.push(lowercaseName);
                    }
                }

                return uniqueProductNames;
            }
            delegate: Rectangle {
                width: suggestionsList.width
                height: suggestionsList.delegateHeight
                color: hovered ? NeroshopComponents.Style.getColorsFromTheme()[1] : NeroshopComponents.Style.getColorsFromTheme()[0]
                property bool hovered: false
                property var popup: suggestionsPopup
                Accessible.role: Accessible.ListItem
                Accessible.name: modelData
                Accessible.onPressAction: suggestionArea.clicked(null)
                
                Text {
                    text: modelData
                    anchors.fill: parent
                    wrapMode: Text.WordWrap
                    elide: Text.ElideRight
                    verticalAlignment: Text.AlignVCenter
                    horizontalAlignment: Text.AlignHCenter
                    color: "#ffffff"
                }
                
                MouseArea {
                    id: suggestionArea
                    anchors.fill: parent
                    property var popup: parent.popup // propagate popup from delegate into MouseArea scope
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onEntered: {
                        hovered = true
                    }
                    onExited: {
                        hovered = false
                    }
                    onClicked: {
                        popup.searchField.text = modelData
                        popup.rootItem.searchButton.activate() // suggestionsPopup.close() called here
                    }
                }
            }
        }
    } // Popup
}
