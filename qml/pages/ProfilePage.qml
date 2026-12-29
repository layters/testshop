// This page represents the user's profile where all the user's listings, contact information, etc. will be displayed
import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import QtGraphicalEffects 1.12 // ColorOverlay

import FontAwesome 1.0

import neroshop.CurrencyExchangeRates 1.0
import neroshop.ListingsModel 1.0

import "../components" as NeroshopComponents

Page {
    id: profilePage
    background: Rectangle {
        color: "transparent"
    }
    property var productModel: null // The product listing that opened this page
    property var messagesModel: null
    readonly property var userModel: seller.user
    readonly property var ratingsModel: seller.ratings
    readonly property bool sellerReady: !!userModel.monero_address && userModel.monero_address === seller.sellerId

    SellerProfile {
        id: seller
        // A covered StackView page stays alive. Clear its outstanding requests.
        sellerId: !profilePage.visible || !User.logged ? "" : productModel ? productModel.seller_id : (messagesModel ? messagesModel.sender_id : "")
        hideNsfw: settingsDialog.hideNsfwProducts
        hideIllicit: settingsDialog.hideIllicitProducts
    }

    onSellerReadyChanged: {
        if (!sellerReady) {
            if (messageDialog.visible) messageDialog.reject()
            if (rateDialog.visible) rateDialog.reject()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.bottomMargin: 10
        spacing: 0//10 - topMargin already set for profilePictureRect
        
        // Rating dialog
        Dialog {
            id: rateDialog
            anchors.centerIn: parent
            width: 700; height: 500
            visible: false
            modal: true
            closePolicy: Popup.NoAutoClose | Popup.CloseOnEscape
            focus: true // The Popup will receive focus when it is shown
            
            onAccepted: {
                console.log("Ok clicked")
                if(commentTextArea.text.length > 0 && rateButtonGroup.checkedButton != null) {
                    User.rateSeller(userModel.monero_address, rateButtonGroup.checkedButton.buttonValue, commentTextArea.text)
                    commentTextArea.text = "" // clear message after sending it
                    rateButtonGroup.checkedButton = null
                }
            }
            onRejected: {
                console.log("Cancel clicked")
                commentTextArea.text = ""
                rateButtonGroup.checkedButton = null
            }
            // header
            header: Rectangle {
                id: titleBar1
                color: "#323232"
                height: 40
                width: parent.width
                anchors.left: parent.left
                anchors.right: parent.right
                radius: 6
                // Rounded top corners
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: parent.height / 2
                    color: parent.color
                }
            
                Label {
                    text: "Rate seller"
                    color: "#ffffff"
                    font.bold: true
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.verticalCenter: parent.verticalCenter
                }
            
                Button {
                    id: closeButton1
                    Accessible.name: qsTr("Close")
                    width: 25//20
                    height: this.width

                    anchors.verticalCenter: titleBar1.verticalCenter
                    anchors.right: titleBar1.right
                    anchors.rightMargin: 10
                    text: qsTr(FontAwesome.xmark)
                    contentItem: Text {  
                        text: closeButton1.text
                        color: "#ffffff"
                        font.bold: true
                        font.family: FontAwesome.fontFamily
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: "#ff4d4d"
                        radius: 100
                    }
                    onClicked: {
                        rateDialog.reject() // manually trigger onRejected signal and close dialog too
                    }
                }
            }
            // footer
            footer: Rectangle { // footer cant have margins cuz it is an integral part of the dialog
                width: parent.width; height: 50
                color: "transparent"
                //border.color: "red" // <- for debug purposes
                RowLayout {
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: rateDialogContent.width - spacing
                    Button {
                        Layout.fillWidth: true
                        implicitHeight: 40
                        text: "Cancel"
                        background: Rectangle {
                            color: "#f5c5c5"
                            radius: 18
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#000000"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse.accepted = false
                            cursorShape: Qt.PointingHandCursor
                        }
                        onClicked: {
                            rateDialog.reject()
                        }
                    }
                
                    Button {
                        Layout.fillWidth: true
                        implicitHeight: 40
                        text: "Rate"
                        background: Rectangle {
                            color: "#e0e0c0"//"#e0e0e0"
                            radius: 18
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#000000"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse.accepted = false
                            cursorShape: Qt.PointingHandCursor
                        }
                        onClicked: {
                            rateDialog.accept()
                        }
                    }
                }
            }
            // background
            background: Rectangle {
                color: "white" // Change this based on theme later
                radius: 10
            }
            
            // Dialog content
            Rectangle {
                id: rateDialogContent
                anchors.centerIn: parent
                anchors.margins: 20
                width: parent.width; height: parent.height
                color: "transparent"
                //border.color: "red" // <- for debug purposes
                
                ColumnLayout {
                    anchors.fill: parent
                    Row {
                        id: rateButtonsRow
                        Layout.fillWidth: true
                        spacing: 5
                        ButtonGroup { 
                            id: rateButtonGroup
                            exclusive: true
                            onClicked: { 
                                //button.checked = true
                            }
                        }
                        Button {
                            Accessible.name: qsTr("Negative rating")
                            width: commentTextArea.width / 2
                            height: 50
                            checkable: true
                            ButtonGroup.group: rateButtonGroup
                            property int buttonValue: 0
                            text: qsTr("0")
                            contentItem: Text {
                                text: parent.text
                                color: "#ffffff"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            background: Rectangle {
                                color: parent.checked ? "red" : "#808080"
                                radius: 5
                            }
                            MouseArea {
                                anchors.fill: parent
                                onPressed: mouse.accepted = false
                                cursorShape: Qt.PointingHandCursor
                            }
                        }
                        Button {
                            Accessible.name: qsTr("Positive rating")
                            width: (commentTextArea.width / 2) - parent.spacing
                            height: 50
                            checkable: true
                            ButtonGroup.group: rateButtonGroup
                            property int buttonValue: 1
                            text: qsTr("1")
                            contentItem: Text {
                                text: parent.text
                                color: "#ffffff"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            background: Rectangle {
                                color: parent.checked ? "green" : "#808080"
                                radius: 5
                            }
                            MouseArea {
                                anchors.fill: parent
                                onPressed: mouse.accepted = false
                                cursorShape: Qt.PointingHandCursor
                            }
                        }
                    }
                    
                    TextArea {
                        id: commentTextArea
                        Accessible.name: qsTr("Comment")
                        Keys.onTabPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason) // Tab leaves the box instead of typing a tab
                        Keys.onBacktabPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason)
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        wrapMode: Text.Wrap
                        readOnly: (rateButtonGroup.checkedButton === null)
                        selectByMouse: true
                        focus: true // will receive focus when the Popup is shown (rateDialog must have focus set to true as well for this to work)
                        property int maximumLength: 1024
                    
                        background: Rectangle {
                            color: "lightblue"
                            radius: 5
                        }
                    }
                    
                    Label {
                        text: "Characters: " + commentTextArea.text.length
                        color: (commentTextArea.text.length > commentTextArea.maximumLength) ? "red" : "black"
                    }
                }
            }
        }
        
        // Message dialog
        Dialog {
            id: messageDialog
            anchors.centerIn: parent
            width: 700; height: 500
            visible: false
            modal: true
            closePolicy: Popup.NoAutoClose | Popup.CloseOnEscape
            focus: true // The Popup will receive focus when it is shown
            
            onAccepted: {
                console.log("Ok clicked")
                if(messageTextArea.text.length > 0) {
                    User.sendMessage(userModel.monero_address, messageTextArea.text, userModel.public_key)
                    messageTextArea.text = "" // clear message after sending it
                }
            }
            onRejected: {
                console.log("Cancel clicked")
                messageTextArea.text = ""
            }
            // header
            header: Rectangle {
                id: titleBar
                color: "#323232"
                height: 40
                width: parent.width
                anchors.left: parent.left
                anchors.right: parent.right
                radius: 6
                // Rounded top corners
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: parent.height / 2
                    color: parent.color
                }
            
                Label {
                    text: "Message seller"
                    color: "#ffffff"
                    font.bold: true
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.verticalCenter: parent.verticalCenter
                }
            
                Button {
                    id: closeButton
                    Accessible.name: qsTr("Close")
                    width: 25//20
                    height: this.width

                    anchors.verticalCenter: titleBar.verticalCenter
                    anchors.right: titleBar.right
                    anchors.rightMargin: 10
                    text: qsTr(FontAwesome.xmark)
                    contentItem: Text {  
                        text: closeButton.text
                        color: "#ffffff"
                        font.bold: true
                        font.family: FontAwesome.fontFamily
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: "#ff4d4d"
                        radius: 100
                    }
                    onClicked: {
                        messageDialog.reject() // manually trigger onRejected signal and close dialog too
                    }
                }
            }
            // footer
            footer: Rectangle { // footer cant have margins cuz it is an integral part of the dialog
                width: parent.width; height: 50
                color: "transparent"
                //border.color: "red" // <- for debug purposes
                RowLayout {
                    id: standardButtonsRow
                    anchors.horizontalCenter: parent.horizontalCenter
                    width: messageDialogContent.width - spacing
                    Button {
                        Layout.fillWidth: true
                        implicitHeight: 40
                        text: "Cancel"
                        background: Rectangle {
                            color: "#f5c5c5"
                            radius: 18
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#000000"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse.accepted = false
                            cursorShape: Qt.PointingHandCursor
                        }
                        onClicked: {
                            messageDialog.reject()
                        }
                    }
                
                    Button {
                        Layout.fillWidth: true
                        implicitHeight: 40
                        text: "Send"
                        background: Rectangle {
                            color: "#e0c0e0"//"#e0e0e0"
                            radius: 18
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#000000"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse.accepted = false
                            cursorShape: Qt.PointingHandCursor
                        }
                        onClicked: {
                            messageDialog.accept()
                        }
                    }
                }
            }
            // background
            background: Rectangle {
                color: "white" // Change this based on theme later
                radius: 10
            }
            
            // Dialog content
            Rectangle {
                id: messageDialogContent
                anchors.centerIn: parent
                anchors.margins: 20
                width: parent.width; height: parent.height
                color: "transparent"
                //border.color: "red" // <- for debug purposes
                
                ColumnLayout {
                    anchors.fill: parent
                    TextArea {
                        id: messageTextArea
                        Keys.onTabPressed: nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason) // Tab leaves the box instead of typing a tab
                        Keys.onBacktabPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason)
                        Accessible.name: qsTr("Message")
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        wrapMode: Text.Wrap
                        selectByMouse: true
                        focus: true // will receive focus when the Popup is shown (messageDialog must have focus set to true as well for this to work)
                        property int maximumLength: 470
                    
                        background: Rectangle {
                            color: "lightblue"
                            radius: 5
                        }
                    }
                    
                    Label {
                        id: characterCountLabel
                        text: "Characters: " + messageTextArea.text.length
                        color: (messageTextArea.text.length > messageTextArea.maximumLength) ? "red" : "black"
                    }
                }
            }
        }
        // Back button
        Button {
            id: backButton
            Accessible.name: qsTr("Back")
            Layout.alignment: Qt.AlignTop | Qt.AlignLeft
            Layout.leftMargin: 24; Layout.topMargin: 20
            implicitWidth: contentItem.contentWidth + 40; implicitHeight: contentItem.contentHeight + 20
            text: qsTr("←  Back")//"⇦  Back")
            hoverEnabled: true
            contentItem: Text {
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: backButton.text
                color: "#ffffff"
            }
            background: Rectangle {
                radius: 5
                color: backButton.hovered ? NeroshopComponents.Style.neroshopPurpleColor : "#50446f"
            }
            onClicked: {
                pageStack.goBack()
            }
            MouseArea {
                anchors.fill: parent
                onPressed: mouse.accepted = false
                cursorShape: Qt.PointingHandCursor
            }
        }        
        
            ColumnLayout {
                Layout.alignment: Qt.AlignTop | Qt.AlignLeft
                Layout.leftMargin: 24; Layout.rightMargin: Layout.leftMargin
                Layout.topMargin: 20 
                Layout.fillWidth: true
                
                Rectangle {
                    id: profileCard
                    Layout.fillWidth: true//width: parent.width//width: 400//
                    Layout.preferredHeight: 300//height: 500//
                    color: (bannerImage.status != Image.Ready) ? "royalblue" : "transparent"
                    radius: 7

                    Image {
                        id: bannerImage
                        //source: "file:///" + "/path/to/cover_art.jpg"
                        width: parent.width; height: (parent.height - infoRect.height)//parent.height////anchors.fill: parent
                        fillMode: Image.PreserveAspectCrop
                        mipmap: true
                        // Apply rounded rectangle mask (radius)
                        layer.enabled: true
                        layer.effect: OpacityMask {
                            maskSource: Rectangle {
                                radius: profileCard.radius
                                width: profileCard.width
                                height: profileCard.height - infoRect.height // height is different from profileCard's height so we can't use profileCard directly or it'll cause issues
                            }
                        }
                    }
            
                    // Bottom rect
                    Rectangle {
                        id: infoRect
                        anchors.bottom: parent.bottom
                        anchors.left: parent.left // so that margins will also apply to left and right sides
                        anchors.right: parent.right
                        width: profileCard.width//400
                        height: profileCard.height - 150//profileCard.height / 2
                        color: profilePictureRect.border.color//"#0e0e11"//"transparent"
                        radius: profileCard.radius
                    }
            
                    // Hide radius in between profileCard and infoRect
                    Rectangle {
                        width: infoRect.width - (parent.border.width * 2); height: infoRect.height / 2
                        anchors.left: parent.left; anchors.leftMargin: 0
                        anchors.right: parent.right; anchors.rightMargin: 0
                        anchors.top: infoRect.top; anchors.topMargin: -10
                        color: infoRect.color
                        border.width: parent.border.width; border.color: infoRect.color
                        radius: 0
                    }
            
                    Rectangle {
                        id: profilePictureRect
                        anchors.left: parent.left; anchors.leftMargin: 10//30
                        anchors.top: parent.top; anchors.topMargin: 50
                    
                        width: 128//Layout.preferredWidth: 128
                        height: width//Layout.preferredHeight: Layout.preferredWidth
                        color: infoRect.color// originally no color was set for this so the default was white
                        radius: 5
                        border.width: 7
                        border.color: NeroshopComponents.Style.getColorsFromTheme()[1]//"#343434"//"#808080"//"#0e0e11"//"#000000"//"#ffffff"

                        Image {
                            id: profilePicture
                            property bool failed: false
                            readonly property string avatar: userModel.avatar ? "image://avatar?id=%1&image_id=%2".arg(userModel.key).arg(userModel.avatar.name) : ""
                            onAvatarChanged: failed = false
                            source: !profilePage.sellerReady ? "" : (avatar && !failed ? avatar : "https://api.dicebear.com/6.x/identicon/png?seed=%1".arg(userModel.monero_address))
                            anchors.centerIn: parent
                            width: parent.width - (profilePictureRect.border.width * 2); height: width
                            fillMode: Image.PreserveAspectFit
                            mipmap: true
                            asynchronous: true
                            onStatusChanged: {
                                if (status === Image.Error) failed = true
                            }
                            // Apply rounded rectangle mask (radius)
                            layer.enabled: true
                            layer.effect: OpacityMask {
                                maskSource: profilePictureRect
                            }
                        }
                    }
                    // user identity column
                    Column {
                        id: nameIdColumn
                        anchors.top: profilePictureRect.bottom
                        anchors.left: profilePictureRect.left
                        anchors.leftMargin: profilePictureRect.border.width
                        // display name
                        Text {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                            text: userModel.hasOwnProperty("display_name") ? userModel.display_name : ""
                            font.pixelSize: 16//32
                            font.bold: true
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }
                        // user id
                        TextArea {
                            Accessible.name: qsTr("Wallet address") + (text ? ": " + text : "")
                            text: userModel.monero_address || ""
                            font.pixelSize: 16
                            //font.bold: true
                            color: (NeroshopComponents.Style.darkTheme) ? "#d0d0d0" : "#464646"
                            readOnly: true
                            wrapMode: Text.Wrap //Text.Wrap moves text to the newline when it reaches the width
                            selectByMouse: true
                            //background: Rectangle { color: "transparent" }
                            padding: 0; leftPadding: 0
                            width: Math.min(infoRect.width, mainWindow.minimumWidth)//200
                        }
                    }
                    // buttonsRow
                    Row {
                        id: buttonsRow
                        enabled: profilePage.sellerReady
                        layoutDirection: Qt.RightToLeft
                        anchors.right: parent.right; anchors.rightMargin: 24
                        anchors.top: profilePictureRect.top
                        anchors.topMargin: profilePicture.height / 3
                        spacing: 10
                        property real buttonRadius: 6
                        property string buttonColor: infoRect.color//NeroshopComponents.Style.neroshopPurpleColor
                
                        Button {
                            width: contentItem.contentWidth + 30; height: contentItem.contentHeight + 20
                            text: qsTr("Message")
                            background: Rectangle {
                                color: buttonsRow.buttonColor
                                radius: buttonsRow.buttonRadius
                            }
                            contentItem: Text {
                                text: parent.text
                                color: "#ffffff"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: {
                                messageDialog.open()
                            }
                            MouseArea {
                                anchors.fill: parent
                                onPressed: mouse.accepted = false
                                cursorShape: Qt.PointingHandCursor
                            }
                        }
                        
                        Button {
                            width: contentItem.contentWidth + 30; height: contentItem.contentHeight + 20
                            text: qsTr("Rate")
                            background: Rectangle {
                                color: buttonsRow.buttonColor
                                radius: buttonsRow.buttonRadius
                            }
                            contentItem: Text {
                                text: parent.text
                                color: "#ffffff"
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            onClicked: {
                                rateDialog.open()
                            }
                            MouseArea {
                                anchors.fill: parent
                                onPressed: mouse.accepted = false
                                cursorShape: Qt.PointingHandCursor
                            }
                        }
                    }
                    // stats column
                    Column {
                        id: statsColumn
                        anchors.top: nameIdColumn.bottom
                        anchors.topMargin: 10
                        anchors.left: profilePictureRect.left
                        anchors.leftMargin: profilePictureRect.border.width
                        property int textIconSpacing: 5
                        property real iconSize: 24
                        width: profileCard.width
                        // stats row
                        Row {
                            id: statsRow
                            spacing: 100
                            // reputation
                            Row { // place thumbs in this row
                                    spacing: 5
                                Rectangle {
                                    //anchors.verticalCenter: parent.verticalCenter
                                    //anchors.left: parent.left; anchors.leftMargin: width / 2
                                    id: reputationRect
                                    Accessible.role: Accessible.StaticText
                                    Accessible.name: qsTr("Reputation: %1").arg(Backend.getSellerReputation(ratingsModel) + "%")
                                    width: 100; height: 32
                                    color: (NeroshopComponents.Style.darkTheme) ? "#101010" : "#efefef"
                                    border.color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                                    radius: 3
                                    property bool hovered: false
                                    
                                    Row {
                                        anchors.centerIn: parent
                                        spacing: 5
                                        Item {
                                            id: ratingIconRect
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: childrenRect.width
                                            height: childrenRect.height
                                    
                                            Image {
                                                id: ratingIcon
                                                source: "qrc:/assets/images/rating.png"
                                                width: statsColumn.iconSize; height: width
                                                mipmap: true
                                            }
                                
                                            ColorOverlay {
                                                anchors.fill: ratingIcon
                                                source: ratingIcon
                                                color: "#ffd700"//"#e6c200"
                                                visible: ratingIcon.visible
                                            }
                                        }
                                    
                                        Text {
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: Backend.getSellerReputation(ratingsModel) + "%"
                                            font.pixelSize: 16
                                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                                        }
                                    }
                                    
                                    NeroshopComponents.Hint {
                                        y: parent.height + 3
                                        visible: parent.hovered
                                        height: contentHeight + 20; width: contentWidth + 20
                                        text: qsTr("Reputation")
                                        pointer.visible: false;// delay: 0
                                    }
                                    
                                    MouseArea { 
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        onEntered: parent.hovered = true
                                        onExited: parent.hovered = false
                                    }
                                }
                                // thumbs up/thumbs down
                        Rectangle {
                            anchors.top: parent.children[0].top
                            width: 50 + thumbsUpCountText.contentWidth; height: reputationRect.height
                            Accessible.role: Accessible.StaticText
                            Accessible.name: qsTr("Positive ratings: %1").arg(Backend.getSellerGoodRatings(ratingsModel))
                            color: (NeroshopComponents.Style.darkTheme) ? "#101010" : "#efefef"
                            border.color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                            radius: 3
                            Row {
                                anchors.centerIn: parent
                                spacing: 5
                                Item {
                                    id: thumbsUpImageItem
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: childrenRect.width//statsColumn.iconSize
                                            height: childrenRect.height
                                            visible: (thumbsUpImage.status === Image.Ready)
                                    Image {
                                        id: thumbsUpImage
                                        source: "qrc:/assets/images/thumbs_up.png"
                                        width: 18; height: width
                                        mipmap: true
                                    }
                            
                                    ColorOverlay {
                                        id: thumbsUpImageOverlayer
                                        anchors.fill: thumbsUpImage
                                        source: thumbsUpImage
                                        color: "green"//"#506a1a"
                                        visible: thumbsUpImage.visible
                                    }
                                }
                                Text {
                                    id: fallbackThumbsUpIcon
                                    anchors.verticalCenter: parent.verticalCenter
                                    text:qsTr(FontAwesome.thumbsUp)
                                    visible: !thumbsUpImageItem.visible
                                    font.bold: true
                                    color: thumbsUpImageOverlayer.color
                                }
                                Text {
                                    id: thumbsUpCountText
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: Backend.getSellerGoodRatings(ratingsModel)
                                            font.pixelSize: 16
                                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                                        }
                            }
                          } // thumbsUp Rect
                          // thumbs down rect
                          Rectangle {
                            anchors.top: parent.children[0].top
                            width: 50 + thumbsDownCountText.contentWidth; height: reputationRect.height
                            Accessible.role: Accessible.StaticText
                            Accessible.name: qsTr("Negative ratings: %1").arg(Backend.getSellerBadRatings(ratingsModel))
                            color: (NeroshopComponents.Style.darkTheme) ? "#101010" : "#efefef"
                            border.color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                            radius: 3
                            Row {
                                anchors.centerIn: parent
                                spacing: 5
                                Item {
                                    id: thumbsDownImageItem
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: childrenRect.width//statsColumn.iconSize
                                            height: childrenRect.height
                                            visible: (thumbsDownImage.status === Image.Ready)
                                    Image {
                                        id: thumbsDownImage
                                        source: "qrc:/assets/images/thumbs_down.png"
                                        width: 18 + 2; height: width
                                        mipmap: true
                                    }
                            
                                    ColorOverlay {
                                        id: thumbsDownImageOverlayer
                                        anchors.fill: thumbsDownImage
                                        source: thumbsDownImage
                                        color: "red"//"firebrick"
                                        visible: thumbsDownImage.visible
                                    }
                                }
                                Text {
                                    id: fallbackThumbsDownIcon
                                    anchors.verticalCenter: parent.verticalCenter
                                    text:qsTr(FontAwesome.thumbsDown)
                                    visible: !thumbsDownImageItem.visible
                                    font.bold: true
                                    color: thumbsDownImageOverlayer.color
                                }
                                Text {
                                    id: thumbsDownCountText
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: Backend.getSellerBadRatings(ratingsModel)
                                            font.pixelSize: 16
                                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                                        }
                            }
                          } // thumbsDown Rect
                                Rectangle {
                                    id: tradesRect
                                    width: 50 + tradesCountText.contentWidth; height: reputationRect.height
                                    color: (NeroshopComponents.Style.darkTheme) ? "#101010" : "#efefef"
                                    border.color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                                    radius: 3
                                    property bool hovered: false
                                    visible: false // <- hide for now
                                    
                                    Row {
                                        anchors.centerIn: parent
                                        spacing: 5
                                        Item {
                                            id: tradesIconItem
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: childrenRect.width
                                            height: childrenRect.height
                                    
                                            Image {
                                                id: tradesIcon
                                                source: "qrc:/assets/images/handshake.png"
                                                width: statsColumn.iconSize; height: width
                                                mipmap: true
                                            }
                                
                                            ColorOverlay {
                                                anchors.fill: tradesIcon
                                                source: tradesIcon
                                                color: "blue"
                                                visible: tradesIcon.visible
                                            }
                                        }
                                    
                                        Text {
                                            id: tradesCountText
                                            anchors.verticalCenter: parent.verticalCenter
                                            text: "0"//Backend.getSellerSalesCount(salesModel)
                                            font.pixelSize: 16
                                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                                        }
                                    }
                                    
                                    NeroshopComponents.Hint {
                                        y: parent.height + 3
                                        visible: parent.hovered
                                        height: contentHeight + 20; width: contentWidth + 20
                                        text: qsTr("Trades (completed)")
                                        pointer.visible: false
                                    }
                                    
                                    MouseArea { 
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        onEntered: parent.hovered = true
                                        onExited: parent.hovered = false
                                    }
                                } // trades
                            } // row containing both thumbs and reputation
                        } // end of statsRow
                    } // end of statsColumn
            
                    // TODO: show mail letter icon for email, location icon for location, Link icon for website
                } // profileCard (Rectangle)
            } // ColumnLayout
        
            // Tabs
            Rectangle {
                id: tabsRect
                Layout.alignment: Qt.AlignTop | Qt.AlignLeft
                Layout.topMargin: 20; 
                Layout.leftMargin: 24; Layout.rightMargin: Layout.leftMargin
                Layout.fillWidth: true
                Layout.preferredHeight: 50
                color: "royalblue"//NeroshopComponents.Style.neroshopPurpleColor//infoRect.color
                radius: 0//profileCard.radius
                Row {       
                    id: tabButtonRow
                    anchors.bottom: parent.bottom//anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left; anchors.leftMargin: 10
                    spacing: 0////15
                    property real buttonRadius: 5
                    property string buttonCheckedColor: tabLayout.tabItemColor
                    property string buttonUncheckedColor: tabsRect.color
                    Button {
                        id: listingsTabButton
                        Accessible.name: qsTr("Listings (%1)").arg(listingsCountText.text)
                        width: (tabsRect.width / tabButtonRow.children.length) - tabButtonRow.anchors.leftMargin/*!listingsCountRect.visible ? 100 : 100 + listingsCountText.contentWidth*/; height: 40
                        text: qsTr("Listings")
                        autoExclusive: true
                        checkable: true
                        checked: true // default
                        background: Rectangle {
                            color: parent.checked ? tabButtonRow.buttonCheckedColor : tabButtonRow.buttonUncheckedColor
                            radius: tabButtonRow.buttonRadius
                            
                            // To hide bottom radius
                            Rectangle {
                                anchors.left: parent.left
                                anchors.bottom: parent.bottom
                                width: parent.width
                                height: 5
                                color: parent.color//"pink"// <- for testing
                            }
                        }
                        contentItem: Item {
                            anchors.fill: parent
                            Row { 
                                anchors.centerIn: parent
                                spacing: 10
                                Text {
                                    text: listingsTabButton.text
                                    color: "#ffffff"
                                    anchors.verticalCenter: parent.verticalCenter
                                    font.bold: true
                                }
                            
                                Rectangle {
                                    id: listingsCountRect
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: listingsCountText.contentWidth + 15; height: 20
                                    color: "#101010"//tabLayout.tabItemColor
                                    radius: 3
                                    visible: Number(listingsCountText.text) > 0 && !listingsTabButton.checked
                                    Text {
                                        id: listingsCountText
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: listingsGrid.count
                                        color: "#ffffff"
                                        font.pixelSize: 12
                                    }
                                }
                            }
                        }
                        onClicked: {
                            tabLayout.currentIndex = 0
                        }
                    }
                    
                    Button {
                        id: ratingsTabButton
                        Accessible.name: qsTr("Ratings (%1)").arg(ratingsCountText.text)
                        width: (tabsRect.width / tabButtonRow.children.length) - tabButtonRow.anchors.leftMargin/*!ratingsCountRect.visible ? 100 : 100 + ratingsCountText.contentWidth*/; height: 40
                        text: qsTr("Ratings")
                        autoExclusive: true
                        checkable: true
                        background: Rectangle {
                            color: parent.checked ? tabButtonRow.buttonCheckedColor : tabButtonRow.buttonUncheckedColor
                            radius: tabButtonRow.buttonRadius
                            
                            // To hide bottom radius
                            Rectangle {
                                anchors.left: parent.left
                                anchors.bottom: parent.bottom
                                width: parent.width
                                height: 5
                                color: parent.color
                            }
                        }
                        contentItem: Item {
                            anchors.fill: parent
                            Row {
                                anchors.centerIn: parent
                                spacing: 10
                                Text {
                                    text: ratingsTabButton.text
                                    color: "#ffffff"
                                    anchors.verticalCenter: parent.verticalCenter
                                    font.bold: true
                                }
                            
                                Rectangle {
                                    id: ratingsCountRect
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: ratingsCountText.contentWidth + 15; height: 20
                                    color: "#101010"//tabLayout.tabItemColor
                                    radius: 3
                                    visible: Number(ratingsCountText.text) > 0 && !ratingsTabButton.checked
                                    Text {
                                        id: ratingsCountText
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        anchors.verticalCenter: parent.verticalCenter
                                        text: Backend.getSellerRatingsCount(ratingsModel)
                                        color: "#ffffff"
                                        font.pixelSize: 12
                                    }
                                }
                            }
                        }
                        onClicked: {
                            tabLayout.currentIndex = 1
                        }
                    }
                    
                    Button {
                        id: userInfoTabButton
                        width: (tabsRect.width / tabButtonRow.children.length) - tabButtonRow.anchors.leftMargin/*!ratingsCountRect.visible ? 100 : 100 + ratingsCountText.contentWidth*/; height: 40
                        text: qsTr("User Info")
                        autoExclusive: true
                        checkable: true
                        background: Rectangle {
                            color: parent.checked ? tabButtonRow.buttonCheckedColor : tabButtonRow.buttonUncheckedColor
                            radius: tabButtonRow.buttonRadius
                            
                            // To hide bottom radius
                            Rectangle {
                                anchors.left: parent.left
                                anchors.bottom: parent.bottom
                                width: parent.width
                                height: 5
                                color: parent.color
                            }
                        }
                        contentItem: Item {
                            anchors.fill: parent
                            Row {
                                anchors.centerIn: parent
                                spacing: 10
                                Text {
                                    text: userInfoTabButton.text
                                    color: "#ffffff"
                                    anchors.verticalCenter: parent.verticalCenter
                                    font.bold: true
                                }
                            }
                        }
                        onClicked: {
                            tabLayout.currentIndex = 2
                        }
                    }
                }
            }
        // StackLayout
        StackLayout {
            id: tabLayout
            Layout.alignment: Qt.AlignTop | Qt.AlignLeft
            Layout.leftMargin: 24; Layout.rightMargin: Layout.leftMargin
            Layout.preferredWidth: tabsRect.width; Layout.fillHeight: true
            currentIndex: 0
            property string tabItemColor: NeroshopComponents.Style.getColorsFromTheme()[1]//"#101010"//NeroshopComponents.Style.getColorsFromTheme()[0]//"transparent"//""
            Rectangle {
                id: listingsTabItem
                color: tabLayout.tabItemColor
                // StackLayout child Items' Layout.fillWidth and Layout.fillHeight properties default to true
                clip: true
                
                GridView {
                    id: listingsGrid
                    anchors.fill: parent
                    property real margins: 15
                    anchors.topMargin: listingsGrid.margins; anchors.bottomMargin: anchors.topMargin
                    anchors.leftMargin: listingsGrid.margins; anchors.rightMargin: anchors.leftMargin
                    cellWidth: 200; cellHeight: 128//200
                    property int spacing: 5
                    model: seller
                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                    }
                    delegate: Rectangle {
                        id: productBox
                        width: listingsGrid.cellWidth - listingsGrid.spacing
                        height: listingsGrid.cellHeight - listingsGrid.spacing
                        color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#17171c" : "#181a1b") : "#c9c9cd"//"transparent"
                        border.color: (NeroshopComponents.Style.darkTheme) ? "#404040" : "#4d4d4d"
                        border.width: 0
                        radius: 5
                        
                        Rectangle {
                            id: productImageRect
                            anchors.fill: parent
                            anchors.margins: parent.border.width
                            color: "#ffffff"
                            radius: parent.radius
                             
                            Image {
                                id: productImage
                                source: "image://listing?id=%1&image_id=%2".arg(modelData.key).arg(modelData.product_images && modelData.product_images.length ? modelData.product_images[0].name : "thumbnail.jpg")
                                anchors.fill: parent
                                fillMode: Image.PreserveAspectFit
                                mipmap: true
                                asynchronous: true                    
                            }
                            
                            MouseArea {
                                Accessible.role: Accessible.Button
                                Accessible.name: modelData.product_name
                                Accessible.onPressAction: clicked(null)
                                activeFocusOnTab: true
                                onActiveFocusChanged: activeFocus ? entered() : exited() // same highlight and hint as hover
                                Keys.onSpacePressed: if (!event.isAutoRepeat) clicked(null)
                                Keys.onReturnPressed: if (!event.isAutoRepeat) clicked(null)
                                Keys.onEnterPressed: if (!event.isAutoRepeat) clicked(null) // keypad
                                anchors.fill: parent
                                hoverEnabled: true
                                acceptedButtons: Qt.LeftButton
                                onEntered: {
                                    productBox.border.width = 1
                                }
                                onExited: {
                                    productBox.border.width = 0
                                }
                                onClicked: { 
                                    navBar.uncheckAllButtons() // Uncheck all navigational buttons
                                    pageStack.pushPageWithProperties("qrc:/qml/pages/ProductPage.qml", { "model": modelData })
                                }
                                cursorShape: Qt.PointingHandCursor
                            }
                        }
                    }
                }
            }
            Rectangle {
                id: ratingsTabItem
                color: tabLayout.tabItemColor
                // StackLayout child Items' Layout.fillWidth and Layout.fillHeight properties default to true
                
                Flickable {
                    anchors.fill: parent
                    contentWidth: parent.width; contentHeight: ratingsList.contentHeight + (ratingsList.margins * 2) // to fill the top + bottom padding
                    clip: true
                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                    }
                    ListView {
                        id: ratingsList
                        /*property int margins: 10
                        anchors.left: parent.left; anchors.top: parent.top
                        anchors.margins: margins*/
                        anchors.fill: parent//width: parent.width
                        property real margins: 15
                        anchors.topMargin: ratingsList.margins; anchors.bottomMargin: anchors.topMargin
                        model: profilePage.ratingsModel
                        spacing: 10
                        property real delegateHeight: 100
                        delegate: Rectangle {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: qsTr("Rating from %1, score %2").arg(modelData.rater_id).arg(modelData.score) + ". " + modelData.comments
                            anchors.left: parent.left; anchors.right: parent.right
                            anchors.leftMargin: ratingsList.margins; anchors.rightMargin: anchors.leftMargin
                            width: parent.width; height: Math.max(ratingsList.delegateHeight, ratingsList.delegateHeight + commentsLabel.height)
                            color: "transparent"//(NeroshopComponents.Style.darkTheme) ? "#101010" : "#efefef"//index % 2 === 0 ? "#f0f0f0" : "#e0e0e0"
                            radius: 6
                            property string textColor: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                            // Display review data using Text elements
                            Component.onCompleted: console.log("commentsLabel.height",commentsLabel.height)
                            Rectangle {
                                id: avatarRect
                                anchors.left: parent.left
                                anchors.leftMargin: 10
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.height - 20; height: width
                                Image {
                                    anchors.centerIn: parent
                                    width: parent.width - (avatarRect.border.width * 2); height: width
                                    fillMode: Image.PreserveAspectCrop
                                    mipmap: true
                                    source: "https://api.dicebear.com/6.x/identicon/png?seed=%1".arg(modelData.rater_id)
                                }
                            }
                            Column {
                                anchors.left: avatarRect.right
                                anchors.leftMargin: 10
                                anchors.top: avatarRect.top
                                width: parent.width - (avatarRect.anchors.leftMargin + avatarRect.width + anchors.leftMargin + parent.anchors.rightMargin)
                                //height: parent.height
                                spacing: 30//15
                                Text {
                                    anchors.left: parent.left
                                    anchors.leftMargin: 0
                                    text: modelData.rater_id
                                    color: parent.parent.textColor
                                    font.bold: true
                                    wrapMode: Text.WordWrap
                                    elide: Text.ElideRight
                                    width: parent.width
                                }
                            
                                Text {//TextArea {
                                    id: commentsLabel
                                    //anchors.left: parent.left
                                    //anchors.leftMargin: 0
                                    text: modelData.comments// reviews cannot surpass 1024 bytes
                                    color: parent.parent.textColor
                                    ////readOnly: true
                                    wrapMode: Text.WordWrap////Text.Wrap//
                                    width: parent.width
                                    height: (text.length >= 1024) ? 200 : 100//Math.min(100, (text.length * 10) / parent.height)//200
                                    ////background: Rectangle { color: "transparent" }
                                    elide: Text.ElideRight
                                }
                            } // Column
                            // TODO: add timestamp too                    
                            Text {
                                id: scoreLabel
                                anchors.right: parent.right
                                anchors.rightMargin: 10
                                //anchors.top: parent.top
                                anchors.bottom: parent.bottom
                                anchors.bottomMargin: 10
                                text: "Score: " + modelData.score
                                color: parent.textColor
                            }
                        } // delegate
                    } // ListView
                } // Flickable
            }
            Rectangle {
                id: userInfoTabItem
                color: tabLayout.tabItemColor
                // StackLayout child Items' Layout.fillWidth and Layout.fillHeight properties default to true
                
                Flickable {
                    anchors.fill: parent
                    contentWidth: parent.width
                    contentHeight: userInfoTabItemColumn.contentHeight + (userInfoTabItemColumn.margins * 2) // to fill the top + bottom padding
                    clip: true
                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AlwaysOn//sNeeded
                    }
                    Column {
                        id: userInfoTabItemColumn
                        anchors.fill: parent
                        anchors.margins: 15//20
                        spacing: 10//15
                        // TODO: Display user info (e.g i2p sessions, last seen, # of trades, account age, etc.)
                        Text {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                            text: qsTr("Display name: %1").arg(userModel.hasOwnProperty("display_name") ? userModel.display_name : "(none)")
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }
                        Text {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                            text: qsTr("User ID: %1").arg(userModel.monero_address || "")
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }
                        Text {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                            text: profilePage.sellerReady ? qsTr("Account age: %1 days old").arg(Backend.getAccountAge(userModel)) : ""
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }
                        Text {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                            text: qsTr("Reputation: %1").arg(Backend.getSellerReputation(ratingsModel) + "%")
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }
                        Text {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                            text: qsTr("Positive feedback(s): %1").arg(Backend.getSellerGoodRatings(ratingsModel))
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }
                        Text {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                            text: qsTr("Negative feedback(s): %1").arg(Backend.getSellerBadRatings(ratingsModel))
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }
                        /*Text {
                            text: qsTr(": %1").arg()
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }*/
                    }
                }
            } // StackLayout Item
        } // StackLayout
    } // root ColumnLayout
} // end of Page
