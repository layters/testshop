// this page will display all products that have been searched for by the user in the search field
import QtQuick 2.12//2.7 //(QtQuick 2.7 is lowest version for Qt 5.7)
import QtQuick.Controls 2.12 // StackView
import QtQuick.Layouts 1.12 // GridLayout
import QtQuick.Shapes 1.3 // (since Qt 5.10) // Shape
import QtGraphicalEffects 1.12//Qt5Compat.GraphicalEffects 1.15//= Qt6// ColorOverlay

import FontAwesome 1.0

import neroshop.Enums 1.0
import neroshop.ListingsModel 1.0

import "../components" as NeroshopComponents

Page {
    id: catalogPage
    background: Rectangle {
        color: "transparent"
    }
    function scrollToTop() {
        gridView.positionViewAtBeginning()
        listView.positionViewAtBeginning()
    }

    property string searchTerm: "" // Shows all listings if neither this nor the category is set
    property int categoryId: -1
    property var model: ListingsModel {
        searchTerm: catalogPage.searchTerm
        categoryId: catalogPage.categoryId
        hideNsfw: settingsDialog.hideNsfwProducts
        hideIllicit: settingsDialog.hideIllicitProducts
        onQueryChanged: pageModel.currentPage = 1
        onSortingChanged: {
            pageModel.currentPage = 1
            Qt.callLater(catalogPage.scrollToTop) // The rows change in place now
        }
    }
    CatalogPageModel {
        id: pageModel
        sourceModel: catalogPage.model
        onCurrentPageChanged: Qt.callLater(catalogPage.scrollToTop)
    }

        Rectangle {
            id: topPanel
            anchors.top: parent.top; anchors.topMargin: 20
            anchors.horizontalCenter: parent.horizontalCenter
            width: catalogStack.width; height: childrenRect.height
            color: "transparent"
            //border.color: "#ffffff"
            // Text that displays current page results information
            Text {
                id: pageResultsDisplay
                text: qsTr("Page %1 of %2 (Results: %3)").arg(pageModel.currentPage).arg(pageModel.pageCount).arg(pageModel.total)
                Accessible.role: Accessible.StaticText
                Accessible.name: text
                font.bold: true
                anchors.left: parent.left
                anchors.verticalCenter: viewToggle.verticalCenter//anchors.top: viewToggle.top
                color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
            }
            // ViewToggle
            NeroshopComponents.ViewToggle {
                id: viewToggle
                anchors.horizontalCenter: parent.horizontalCenter
                //anchors.top: parent.top; anchors.topMargin: 20
            }    
            //GroupBox {
            //        title: qsTr("Sort")
            Row {
                anchors.right: parent.right
                anchors.verticalCenter: viewToggle.verticalCenter
                spacing: 3
                // Filter button
                Button {
                    id: filterButton
                    visible: false // <- hide for now
                    text: qsTr("Filter")
                    //anchors.verticalCenter: parent.verticalCenter
                    //height: sortBox.height
                    checkable: true
                    checked: filterPopUp.visible
                    display: AbstractButton.IconOnly
                    icon.source: "qrc:/assets/images/filter.png"
                    icon.color: !this.checked ? "#605185" : "#ffffff"
                    background: Rectangle {
                        radius: 3
                        color: parent.checked ? "#605185" : "#e0e0e0"
                    }
                    onClicked: {
                        filterPopUp.visible = true
                    }
                
                    Popup {
                        id: filterPopUp
                        visible: false
                        x: (parent.width - width) / 2
                        y: parent.height + 1
                        width: 200
                        height: 300//implicitHeight: contentItem.implicitHeight
                        
                        background: Rectangle {
                            radius: 5
                            color: "#e0e0e0"
                        }
                        
                        contentItem: /*NeroshopComponents.FilterBox {*/Item {
                           Text {
                               text: qsTr("Coming soon!")
                               anchors.centerIn: parent
                           }
                        }
                    }
                }
                // SortComboBox
                NeroshopComponents.ComboBox {
                    id: sortBox
                    Accessible.name: qsTr("Sort by: %1").arg(currentText)
                    //anchors.verticalCenter: parent.verticalCenter
                    width: 200; height: 30//viewToggle.height
                    model: ["Default", "Most Recent", "Name - A to Z", "Price - Low to High", "Price - High to Low"]//, "Average Ratings"]
                    Component.onCompleted: {
                        currentIndex = find("Default")
                        font.pointSize = 10
                        indicator.children[2].text = qsTr(FontAwesome.sort)
                    }
                    displayText: currentText
                    indicatorDoNotPassBorder: true
                    onActivated: {
                        if(currentIndex == find("Default")) {
                            catalogPage.model.sorting = Enum.Sorting.SortByOldest//Enum.Sorting.SortNone)
                            settingsDialog.lastUsedListingSorting = Enum.Sorting.SortByOldest//Enum.Sorting.SortNone
                        }
                        if(currentIndex == find("Most Recent")) {
                            catalogPage.model.sorting = Enum.Sorting.SortByMostRecent
                            settingsDialog.lastUsedListingSorting = Enum.Sorting.SortByMostRecent
                        }
                        if(currentIndex == find("Name - A to Z")) {
                            catalogPage.model.sorting = Enum.Sorting.SortByAlphabeticalOrder
                            settingsDialog.lastUsedListingSorting = Enum.Sorting.SortByAlphabeticalOrder
                        }
                        if(currentIndex == find("Price - Low to High")) {
                            catalogPage.model.sorting = Enum.Sorting.SortByPriceLowest
                            settingsDialog.lastUsedListingSorting = Enum.Sorting.SortByPriceLowest
                        }
                        if(currentIndex == find("Price - High to Low")) {
                            catalogPage.model.sorting = Enum.Sorting.SortByPriceHighest
                            settingsDialog.lastUsedListingSorting = Enum.Sorting.SortByPriceHighest
                        }
                    }
                }
            } // Row
        } // Rectangle            
        StackLayout {
            id: catalogStack
            width: listView.boxWidth
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: topPanel.bottom; anchors.topMargin: 15
            anchors.bottom: pagination.top; anchors.bottomMargin: 10
            currentIndex: viewToggle.currentIndex
            clip: true

            NeroshopComponents.CatalogGrid {
                id: gridView
                model: pageModel
            }
            NeroshopComponents.CatalogList {
                id: listView
                model: pageModel
            }
        }
        NeroshopComponents.PaginationBar {
            id: pagination
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 10
            currentIndex: pageModel.currentPage - 1
            count: pageModel.pageCount
            onPageRequested: pageModel.currentPage = page
        }
} // Page
