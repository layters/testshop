import QtQuick 2.12
import QtQuick.Layouts 1.12
import FontAwesome 1.0
import "." as NeroshopComponents

FocusScope {
    id: root
    property var listing
    property string listingKey: ""
    property var productImages: []
    property string fallbackThumbnail: ""
    property int currentImageIndex: 0
    signal selectImage(int idx)

    readonly property bool multi: productImages.length > 1
    readonly property string activeImageName: productImages.length > 0
        ? String((productImages[currentImageIndex] || {}).name || "") : fallbackThumbnail

    implicitHeight: galleryCol.implicitHeight
    activeFocusOnTab: multi
    Accessible.role: Accessible.Pane
    Accessible.name: multi
        ? qsTr("Product images, showing %1 of %2. Use left and right arrow keys to switch.").arg(currentImageIndex + 1).arg(productImages.length)
        : qsTr("Product image")
    Keys.onLeftPressed: selectImage(currentImageIndex - 1)
    Keys.onRightPressed: selectImage(currentImageIndex + 1)

    ColumnLayout {
        id: galleryCol
        anchors.fill: parent
        spacing: 16

        NeroshopComponents.ListingThumbnail {
            id: productImage
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: 320
            Layout.minimumHeight: 280
            listingKey: root.listingKey
            listing: root.listing
            imageIndex: root.currentImageIndex
            imageName: root.activeImageName
            fallbackToThumbnail: root.productImages.length > 0 && root.currentImageIndex === 0
            imagePadding: 12
            emptyText: qsTr("No photos provided by the seller")
            errorText: qsTr("This photo could not be loaded")
            border.color: root.activeFocus ? NeroshopComponents.Style.neroshopPurpleColor : NeroshopComponents.Style.borderColor
            border.width: root.activeFocus ? 2 : 1

            Repeater {
                model: root.multi ? [-1, 1] : []
                NeroshopComponents.ActionButton {
                    anchors.left: modelData < 0 ? parent.left : undefined
                    anchors.right: modelData > 0 ? parent.right : undefined
                    anchors.margins: 10
                    anchors.verticalCenter: parent.verticalCenter
                    variant: "icon"
                    iconText: modelData < 0 ? FontAwesome.angleLeft : FontAwesome.angleRight
                    Accessible.name: modelData < 0 ? qsTr("Previous image") : qsTr("Next image")
                    onClicked: root.selectImage(root.currentImageIndex + modelData)
                }
            }
            Rectangle {
                visible: root.multi
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 10
                radius: 4
                color: NeroshopComponents.Style.surfaceColor
                border.color: NeroshopComponents.Style.borderColor
                implicitWidth: counterText.implicitWidth + 14
                implicitHeight: counterText.implicitHeight + 6
                Text {
                    id: counterText
                    anchors.centerIn: parent
                    textFormat: Text.PlainText
                    text: "%1 / %2".arg(root.currentImageIndex + 1).arg(root.productImages.length)
                    font.pointSize: 9
                    font.bold: true
                    color: NeroshopComponents.Style.textColor
                }
            }
        }

        Flow {
            visible: root.multi
            Layout.fillWidth: true
            spacing: 8
            Repeater {
                model: root.productImages
                NeroshopComponents.ListingThumbnail {
                    readonly property bool active: thumbMouse.activeFocus || index === root.currentImageIndex
                    width: 66
                    height: 66
                    listingKey: root.listingKey
                    listing: root.listing
                    imageIndex: index
                    imageName: String(modelData.name || "")
                    fallbackToThumbnail: index === 0
                    imagePadding: 4
                    compact: true
                    border.color: active ? NeroshopComponents.Style.neroshopPurpleColor
                        : (thumbMouse.containsMouse ? NeroshopComponents.Style.linkColor : NeroshopComponents.Style.borderColor)
                    border.width: active ? 2 : 1
                    MouseArea {
                        id: thumbMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        activeFocusOnTab: true
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Show image %1").arg(index + 1)
                        Accessible.onPressAction: activate()
                        Keys.forwardTo: [root]
                        Keys.onSpacePressed: if (!event.isAutoRepeat) activate()
                        Keys.onReturnPressed: if (!event.isAutoRepeat) activate()
                        Keys.onEnterPressed: if (!event.isAutoRepeat) activate()
                        onClicked: activate()
                        function activate() {
                            parent.reload(true)
                            if (index === root.currentImageIndex) productImage.reload(true)
                            root.selectImage(index)
                        }
                    }
                }
            }
        }
    }
}
