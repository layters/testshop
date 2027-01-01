// This page shows the logged in user their own account: picture, display name, user id, account age, ratings, favorites and reviews
import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import QtGraphicalEffects 1.12 // ColorOverlay, OpacityMask
import Qt.labs.platform 1.1 as Platform // FileDialog, StandardPaths

import FontAwesome 1.0

import neroshop.ListingsModel 1.0

import "../../components" as NeroshopComponents

Page {
    id: accountPage
    background: Rectangle {
        color: "transparent"
    }
    property string userId: User.logged ? User.getId() : ""
    property var userModel: ({}) // empty until the account is found on the network
    readonly property var ratingsModel: seller.ratings
    property int ratingsCount: Backend.getSellerRatingsCount(ratingsModel)
    property date createdAt: new Date(userModel.hasOwnProperty("created_at") ? userModel.created_at : NaN)
    property int accountAge: isNaN(createdAt.getTime()) ? -1 : Math.max(0, Backend.getAccountAge(userModel)) // in days

    property var reviews: User.logged ? User.getWrittenRatings() : []

    SellerProfile { // loads the account and its ratings in the background
        id: seller
        sellerId: accountPage.userId
        onUserChanged: if (user.key) accountPage.userModel = user
    }

    // Look of the page. Style has no token on main yet for the ones with a colour written out
    readonly property bool dark: NeroshopComponents.Style.darkTheme
    readonly property color textColor: NeroshopComponents.Style.textColor
    readonly property color secondaryTextColor: NeroshopComponents.Style.mutedTextColor
    readonly property color cardColor: NeroshopComponents.Style.surfaceColor
    readonly property color borderColor: NeroshopComponents.Style.borderColor
    readonly property color dividerColor: NeroshopComponents.Style.subtleBorderColor
    readonly property color inputColor: dark ? NeroshopComponents.Style.getColorsFromTheme()[0] : "#ffffff"
    readonly property color focusColor: dark ? "#c4b8e8" : "#2f2259"
    readonly property color errorColor: dark ? "#f27474" : "#8c1616"
    readonly property color starColor: dark ? "#f2b84b" : "#8f5b00"
    readonly property color starEmptyColor: dark ? "#5a5a6e" : "#8a8a96"

    function showMessage(text) {
        messageBox.text = text
        messageBox.open()
    }
    function getPrice(listing) {
        const decimals = Backend.getCurrencyDecimals(listing.currency)
        const amount = Number(listing.price).toFixed(decimals)
        return qsTr("%1 %2").arg(decimals > 2 ? amount.replace(/\.?0+$/, "") : amount).arg(listing.currency.toUpperCase())
    }
    function openProduct(listing) {
        navBar.uncheckAllButtons()
        pageStack.pushPageWithProperties("qrc:/qml/pages/ProductPage.qml", { "model": listing })
    }
    function openUser(id) {
        navBar.uncheckAllButtons()
        pageStack.pushPageWithProperties("qrc:/qml/pages/ProfilePage.qml", { "messagesModel": { "sender_id": id } })
    }
    // Shows a picture before it is saved. Without a file the current picture is to be removed
    function previewPicture(file) {
        if (file) {
            const image = Backend.uploadImageToObject(Backend.urlToLocalFile(file), 0)
            if (!(image.width > 0)) return showMessage(qsTr("This file is not a picture that can be used"))
            if (!Backend.isSupportedImageDimension(image.width, image.height)) return showMessage(qsTr("Image dimensions must not exceed 1920x1280, 1280x1920, or 1600x1600"))
            if (!Backend.isSupportedImageSizeBytes(image.size)) return showMessage(qsTr("Image size must not exceed 2 MB"))
        }
        picture.newSource = file
        picture.changed = true
    }
    function savePicture() {
        const removed = picture.newSource == ""
        const changed = Backend.changeAvatar(User, userModel, Backend.urlToLocalFile(picture.newSource))
        if (!changed.key) return showMessage(qsTr("The picture could not be saved. Please try again"))
        userModel = changed
        picture.changed = false
        toast.showNotification(removed ? qsTr("Picture removed") : qsTr("Picture saved"))
    }
    function saveReview(review, value, comments) {
        if (review.seller_id) User.rateSeller(review.seller_id, value, comments)
        else User.rateItem(review.product_id, value, comments)
        reviews = User.getWrittenRatings()
        const saved = reviews.some(function(item) { return item.key === review.key && item.comments === comments && (item.seller_id ? item.score : item.stars) === value })
        if (saved) toast.showNotification(qsTr("Review saved"))
        else showMessage(qsTr("The review could not be saved. Please try again"))
        return saved
    }

    // Also when coming back from a product or a seller
    StackView.onActivated: {
        User.loadFavorites()
        reviews = User.getWrittenRatings()
    }

    Platform.FileDialog {
        id: pictureDialog
        fileMode: Platform.FileDialog.OpenFile
        folder: Platform.StandardPaths.writableLocation(Platform.StandardPaths.PicturesLocation)
        nameFilters: ["Image files (*.bmp *.gif *.jpeg *.jpg *.png *.tif *.tiff *.svg)"]
        onAccepted: accountPage.previewPicture(file)
    }

    NeroshopComponents.MessageBox {
        id: logoutBox
        x: mainWindow.x + (mainWindow.width - this.width) / 2
        y: mainWindow.y + (mainWindow.height - this.height) / 2
        title: qsTr("Log out")
        text: qsTr("Do you want to log out?") + "\n\n" + qsTr("You need your wallet file and its password, or your seed phrase, to log in again.")
        buttonModel: [qsTr("Cancel"), qsTr("Log out")]
        Component.onCompleted: {
            buttonAt(0).color = NeroshopComponents.Style.moneroGrayColor
            buttonAt(1).onClickedCallback = function() {
                logoutBox.close()
                pageStack.logout()
            }
        }
    }

    // Edit a review
    Dialog {
        id: reviewDialog
        property var review: ({})
        property int value: 0
        function edit(item) {
            review = item
            value = item.seller_id ? item.score : item.stars
            commentText.text = item.comments
            open()
            commentText.forceActiveFocus()
        }
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(480, parent.width - 40)
        padding: 20
        modal: true
        closePolicy: Popup.CloseOnEscape
        background: Rectangle {
            color: accountPage.cardColor
            border.color: accountPage.borderColor
            radius: 6
        }
        contentItem: ColumnLayout {
            spacing: 12
            Text {
                Layout.fillWidth: true
                text: qsTr("Edit review")
                font.bold: true
                font.pointSize: 13
                color: accountPage.textColor
            }
            Row {
                spacing: 5
                Repeater {
                    model: reviewDialog.review.seller_id ? [FontAwesome.thumbsUp, FontAwesome.thumbsDown] : 5
                    delegate: Button {
                        id: valueButton
                        readonly property bool isThumb: !!reviewDialog.review.seller_id
                        readonly property int buttonValue: isThumb ? 1 - index : index + 1
                        readonly property bool marked: isThumb ? reviewDialog.value === buttonValue : reviewDialog.value >= buttonValue
                        width: 40; height: 40
                        text: !isThumb ? qsTr("%1 out of 5 stars").arg(buttonValue) : buttonValue === 1 ? qsTr("Good") : qsTr("Bad")
                        contentItem: Text {
                            text: valueButton.isThumb ? modelData : FontAwesome.star
                            font.family: FontAwesome.fontFamily
                            font.bold: true
                            font.pixelSize: 22
                            color: !valueButton.marked ? accountPage.starEmptyColor : !valueButton.isThumb ? accountPage.starColor : valueButton.buttonValue === 1 ? NeroshopComponents.Style.successColor : accountPage.errorColor
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            color: valueButton.hovered ? NeroshopComponents.Style.surfaceAltColor : "transparent"
                            border.color: valueButton.visualFocus ? accountPage.focusColor : "transparent"
                            border.width: 2
                            radius: 5
                        }
                        onClicked: reviewDialog.value = buttonValue
                    }
                }
            }
            ScrollView {
                Layout.fillWidth: true
                Layout.preferredHeight: 150
                clip: true
                TextArea {
                    id: commentText
                    Accessible.name: qsTr("Comment")
                    KeyNavigation.priority: KeyNavigation.BeforeItem
                    KeyNavigation.tab: cancelReviewButton
                    wrapMode: Text.Wrap
                    selectByMouse: true
                    color: accountPage.textColor
                    font.pointSize: 10
                    background: Rectangle {
                        color: accountPage.inputColor
                        border.color: commentText.length > commentLength.maximumLength ? accountPage.errorColor : commentText.activeFocus ? accountPage.focusColor : accountPage.borderColor
                        border.width: commentText.activeFocus ? 2 : 1
                        radius: 4
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text {
                    readonly property int maximumLength: 1024 // the same as on the seller's page
                    id: commentLength
                    Layout.fillWidth: true
                    text: qsTr("Characters: %1 / %2").arg(commentText.length).arg(maximumLength)
                    font.pointSize: 9
                    color: commentText.length > maximumLength ? NeroshopComponents.Style.errorTextColor : accountPage.secondaryTextColor
                }
                NeroshopComponents.TextButton {
                    id: cancelReviewButton
                    text: qsTr("Cancel")
                    compact: true
                    onClicked: reviewDialog.close()
                }
                NeroshopComponents.TextButton {
                    text: qsTr("Save review")
                    variant: "primary"
                    compact: true
                    enabled: commentText.text.trim().length > 0 && commentText.length <= commentLength.maximumLength
                    onClicked: if (accountPage.saveReview(reviewDialog.review, reviewDialog.value, commentText.text)) reviewDialog.close()
                }
            }
        }
    }

    Flickable {
        anchors.fill: parent
        contentWidth: width
        contentHeight: accountColumn.height + (accountColumn.y * 2)
        clip: true
        ScrollBar.vertical: ScrollBar {
            policy: ScrollBar.AsNeeded
        }

        ColumnLayout {
            id: accountColumn
            readonly property int pageMargin: accountPage.width < 1024 ? 12 : 18
            y: pageMargin
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width - pageMargin * 2, 1200)
            spacing: 12

            Text {
                Layout.fillWidth: true
                text: qsTr("Account")
                textFormat: Text.PlainText
                font.bold: true
                font.pointSize: 17
                color: accountPage.textColor
                Accessible.role: Accessible.Heading
            }

            // Picture, name and id
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: identityRow.height + 32
                color: accountPage.cardColor
                border.color: accountPage.borderColor
                radius: 6

                RowLayout {
                    id: identityRow
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left; anchors.leftMargin: 16
                    anchors.right: parent.right; anchors.rightMargin: anchors.leftMargin
                    spacing: 16

                    Rectangle {
                        id: pictureRect
                        Accessible.role: Accessible.Graphic
                        Accessible.name: qsTr("Account picture")
                        Layout.preferredWidth: 128; Layout.preferredHeight: 128
                        Layout.alignment: Qt.AlignTop
                        color: NeroshopComponents.Style.surfaceAltColor
                        radius: 5

                        // Shown until there is a picture
                        Image {
                            id: placeholderIcon
                            anchors.centerIn: parent
                            width: 64; height: width
                            source: "qrc:/assets/images/user.png"
                            mipmap: true
                            visible: false
                        }
                        ColorOverlay {
                            anchors.fill: placeholderIcon
                            source: placeholderIcon
                            color: accountPage.secondaryTextColor
                            visible: picture.status !== Image.Ready
                        }

                        Image {
                            id: picture
                            property bool changed: false // not saved yet
                            property url newSource: ""
                            property url broken: "" // could not be loaded
                            property string identicon: accountPage.userId ? "image://identicon/%1".arg(accountPage.userId) : ""
                            anchors.fill: parent
                            property url savedSource: !accountPage.userModel.key ? "" : !accountPage.userModel.hasOwnProperty("avatar") ? identicon : "image://avatar?id=%1&image_id=%2".arg(accountPage.userModel.key).arg(accountPage.userModel.avatar.name)
                            source: changed && newSource != "" ? newSource : (changed || savedSource == broken) ? identicon : savedSource
                            fillMode: Image.PreserveAspectCrop
                            mipmap: true
                            asynchronous: true
                            onStatusChanged: if (status === Image.Error && source == savedSource) broken = savedSource
                            layer.enabled: true
                            layer.effect: OpacityMask {
                                maskSource: pictureRect
                            }
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        spacing: 5

                        Text {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                            property bool hasName: accountPage.userModel.hasOwnProperty("display_name") && accountPage.userModel.display_name.length > 0
                            Layout.fillWidth: true
                            text: hasName ? accountPage.userModel.display_name : accountPage.userModel.key ? qsTr("No display name") : ""
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            font.pointSize: 13
                            font.bold: hasName
                            color: hasName ? accountPage.textColor : accountPage.secondaryTextColor
                        }

                        Text {
                            Accessible.role: Accessible.StaticText
                            Accessible.name: text
                            Layout.fillWidth: true
                            visible: accountPage.accountAge >= 0
                            text: qsTr("Member since %1").arg(Qt.formatDate(accountPage.createdAt, "MMMM d, yyyy"))
                            elide: Text.ElideRight
                            font.pointSize: 9.5
                            color: accountPage.secondaryTextColor
                        }

                        Text {
                            Layout.topMargin: 6
                            text: qsTr("User ID")
                            font.bold: true
                            font.pointSize: 9
                            color: accountPage.textColor
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 5

                            TextArea {
                                id: userIdText
                                Accessible.name: qsTr("User ID") + (text ? ": " + text : "")
                                Layout.fillWidth: true
                                Layout.maximumWidth: Math.ceil(userIdMetrics.advanceWidth) + 5 // keeps the copy button next to the id
                                text: accountPage.userId
                                font.family: "monospace"
                                font.pointSize: 9.5
                                color: accountPage.secondaryTextColor
                                readOnly: true
                                selectByMouse: true
                                wrapMode: Text.WrapAnywhere
                                background: Rectangle { color: "transparent" }
                                padding: 0; leftPadding: 0

                                TextMetrics {
                                    id: userIdMetrics
                                    font: userIdText.font
                                    text: userIdText.text
                                }
                            }

                            Button {
                                id: copyButton
                                Layout.preferredWidth: 34; Layout.preferredHeight: 34
                                text: qsTr("Copy user ID")
                                display: AbstractButton.IconOnly
                                enabled: accountPage.userId.length > 0
                                hoverEnabled: true
                                icon.source: "qrc:/assets/images/copy.png"
                                icon.color: copyButton.hovered ? "#ffffff" : accountPage.textColor
                                icon.width: 16; icon.height: 16
                                background: Rectangle {
                                    radius: height / 2
                                    color: copyButton.hovered ? NeroshopComponents.Style.neroshopPurpleColor : accountPage.cardColor
                                    border.color: copyButton.visualFocus ? accountPage.focusColor : accountPage.borderColor
                                    border.width: copyButton.visualFocus ? 2 : 1
                                }
                                onClicked: {
                                    Backend.copyTextToClipboard(accountPage.userId)
                                    toast.showNotification(qsTr("User ID copied"))
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onPressed: mouse.accepted = false
                                    cursorShape: Qt.PointingHandCursor
                                }
                                NeroshopComponents.Hint {
                                    visible: copyButton.hovered
                                    text: copyButton.text
                                    pointer.visible: false
                                }
                            }
                        }

                        // Flow, since the texts may be longer in other languages
                        Flow {
                            Layout.fillWidth: true
                            Layout.topMargin: 8
                            spacing: 8

                            NeroshopComponents.TextButton {
                                visible: picture.changed
                                text: picture.newSource == "" ? qsTr("Save without picture") : qsTr("Save picture")
                                variant: "primary"
                                compact: true
                                onClicked: accountPage.savePicture()
                            }
                            NeroshopComponents.TextButton {
                                visible: picture.changed
                                text: qsTr("Cancel")
                                compact: true
                                onClicked: picture.changed = false
                            }
                            NeroshopComponents.TextButton {
                                visible: !picture.changed
                                enabled: accountPage.userModel.hasOwnProperty("key")
                                text: qsTr("Change picture")
                                compact: true
                                onClicked: pictureDialog.open()
                            }
                            NeroshopComponents.TextButton {
                                visible: !picture.changed && accountPage.userModel.hasOwnProperty("avatar")
                                text: qsTr("Remove picture")
                                compact: true
                                onClicked: accountPage.previewPicture("")
                            }
                            NeroshopComponents.TextButton {
                                text: qsTr("Log out")
                                variant: "danger"
                                compact: true
                                onClicked: logoutBox.open()
                            }
                        }
                    }
                }
            }

            // Account age, reputation and rating counts
            RowLayout {
                Layout.fillWidth: true
                spacing: 12

                Repeater {
                    model: [
                        { icon: FontAwesome.clock, iconColor: NeroshopComponents.Style.linkColor, value: accountPage.accountAge >= 0 ? accountPage.accountAge : "-", title: accountPage.accountAge < 0 ? qsTr("Account age") : (accountPage.accountAge == 1) ? qsTr("Day old") : qsTr("Days old") },
                        { icon: FontAwesome.star, iconColor: accountPage.starColor, value: accountPage.ratingsCount > 0 ? Backend.getSellerReputation(accountPage.ratingsModel) + "%" : "-", title: accountPage.ratingsCount > 0 ? qsTr("Reputation") : qsTr("No ratings yet") },
                        { icon: FontAwesome.thumbsUp, iconColor: NeroshopComponents.Style.successColor, value: Backend.getSellerGoodRatings(accountPage.ratingsModel), title: qsTr("Good ratings") },
                        { icon: FontAwesome.thumbsDown, iconColor: accountPage.errorColor, value: Backend.getSellerBadRatings(accountPage.ratingsModel), title: qsTr("Bad ratings") }
                    ]
                    delegate: Rectangle {
                        Accessible.role: Accessible.StaticText
                        Accessible.name: qsTr("%1: %2").arg(modelData.title).arg(modelData.value)
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1 // same width for every box
                        Layout.preferredHeight: 76
                        color: accountPage.cardColor
                        border.color: accountPage.borderColor
                        radius: 6

                        Row {
                            anchors.centerIn: parent
                            spacing: 12
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: modelData.icon
                                font.family: FontAwesome.fontFamily
                                font.bold: true
                                font.pixelSize: 22
                                color: modelData.iconColor
                            }
                            Column {
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 2
                                Text {
                                    text: modelData.value
                                    font.bold: true
                                    font.pointSize: 15
                                    color: accountPage.textColor
                                }
                                Text {
                                    text: modelData.title
                                    font.pointSize: 9
                                    color: accountPage.secondaryTextColor
                                }
                            }
                        }
                    }
                }
            }

            // Favorites
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: favoritesColumn.height + 32
                color: accountPage.cardColor
                border.color: accountPage.borderColor
                radius: 6

                ColumnLayout {
                    id: favoritesColumn
                    y: 16
                    anchors.left: parent.left; anchors.leftMargin: 16
                    anchors.right: parent.right; anchors.rightMargin: anchors.leftMargin
                    spacing: 10

                    Text {
                        Layout.fillWidth: true
                        text: favoritesRepeater.count > 0 ? qsTr("My favorites (%1)").arg(favoritesRepeater.count) : qsTr("My favorites")
                        font.bold: true
                        font.pointSize: 13
                        color: accountPage.textColor
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: favoritesRepeater.count === 0
                        text: qsTr("No favorites yet. Click the heart on a product to add it.")
                        font.pointSize: 10
                        wrapMode: Text.Wrap
                        color: accountPage.secondaryTextColor
                    }

                    Repeater {
                        id: favoritesRepeater
                        model: User.favorites
                        delegate: ColumnLayout {
                            Layout.fillWidth: true
                            spacing: favoritesColumn.spacing
                            Rectangle { // between the rows
                                Layout.fillWidth: true
                                Layout.preferredHeight: 1
                                visible: index > 0
                                color: accountPage.dividerColor
                            }
                            RowLayout {
                                id: favoriteRow
                                readonly property bool found: modelData.hasOwnProperty("product_name")
                                Layout.fillWidth: true
                                spacing: 12

                                Rectangle {
                                    Layout.preferredWidth: 56; Layout.preferredHeight: 56
                                    color: favoriteRow.found ? "#ffffff" : NeroshopComponents.Style.surfaceAltColor
                                    border.color: accountPage.dividerColor
                                    radius: 5
                                    Image {
                                        readonly property string source_: "image://listing?id=%1&image_id=%2"
                                        anchors.fill: parent
                                        anchors.margins: 2
                                        visible: favoriteRow.found
                                        source: favoriteRow.found ? source_.arg(modelData.key).arg(modelData.product_images[0].name) : ""
                                        fillMode: Image.PreserveAspectFit
                                        mipmap: true
                                        asynchronous: true
                                        onStatusChanged: if (status === Image.Error) source = source_.arg(modelData.key).arg("thumbnail.jpg")
                                    }
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3
                                    NeroshopComponents.LinkButton {
                                        Layout.maximumWidth: parent.width
                                        visible: favoriteRow.found
                                        text: favoriteRow.found ? modelData.product_name : ""
                                        onClicked: accountPage.openProduct(modelData)
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: !favoriteRow.found
                                        text: modelData.loading ? qsTr("Loading...") : qsTr("This product was not found. It may no longer be listed.")
                                        wrapMode: Text.Wrap
                                        font.pointSize: 10
                                        color: accountPage.secondaryTextColor
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: favoriteRow.found
                                        text: !favoriteRow.found ? "" : modelData.quantity > 0 ? accountPage.getPrice(modelData) : qsTr("%1 (out of stock)").arg(accountPage.getPrice(modelData))
                                        elide: Text.ElideRight
                                        font.pointSize: 9
                                        color: accountPage.secondaryTextColor
                                    }
                                }
                                NeroshopComponents.TextButton {
                                    text: qsTr("Remove")
                                    Accessible.name: favoriteRow.found ? qsTr("Remove %1 from favorites").arg(modelData.product_name) : qsTr("Remove from favorites")
                                    variant: "danger"
                                    compact: true
                                    onClicked: User.removeFromFavorites(modelData.key)
                                }
                            }
                        }
                    }
                }
            }

            // Reviews by this user
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: reviewsColumn.height + 32
                color: accountPage.cardColor
                border.color: accountPage.borderColor
                radius: 6

                ColumnLayout {
                    id: reviewsColumn
                    y: 16
                    anchors.left: parent.left; anchors.leftMargin: 16
                    anchors.right: parent.right; anchors.rightMargin: anchors.leftMargin
                    spacing: 15

                    Text {
                        Layout.fillWidth: true
                        text: accountPage.reviews.length > 0 ? qsTr("My reviews (%1)").arg(accountPage.reviews.length) : qsTr("My reviews")
                        font.bold: true
                        font.pointSize: 13
                        color: accountPage.textColor
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: accountPage.reviews.length === 0
                        text: qsTr("You have not written any reviews on this computer yet.")
                        font.pointSize: 10
                        wrapMode: Text.Wrap
                        color: accountPage.secondaryTextColor
                    }

                    Repeater {
                        model: accountPage.reviews
                        delegate: ColumnLayout {
                            Layout.fillWidth: true
                            spacing: favoritesColumn.spacing
                            Rectangle { // between the rows
                                Layout.fillWidth: true
                                Layout.preferredHeight: 1
                                visible: index > 0
                                color: accountPage.dividerColor
                            }
                            RowLayout {
                                id: reviewRow
                                readonly property bool isSeller: modelData.hasOwnProperty("seller_id")
                                readonly property var review: modelData
                                readonly property date date: new Date(modelData.date)
                                Layout.fillWidth: true
                                spacing: 12

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 4
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 10
                                        Row {
                                            Accessible.role: Accessible.StaticText
                                            Accessible.name: !reviewRow.isSeller ? qsTr("%1 out of 5 stars").arg(modelData.stars) : modelData.score === 1 ? qsTr("Good") : qsTr("Bad")
                                            Repeater {
                                                model: reviewRow.isSeller ? 1 : 5
                                                delegate: Text {
                                                    readonly property var review: reviewRow.review
                                                    text: !reviewRow.isSeller ? FontAwesome.star : review.score === 1 ? FontAwesome.thumbsUp : FontAwesome.thumbsDown
                                                    font.family: FontAwesome.fontFamily
                                                    font.bold: true
                                                    color: reviewRow.isSeller ? (review.score === 1 ? NeroshopComponents.Style.successColor : accountPage.errorColor) : (index < review.stars ? accountPage.starColor : accountPage.starEmptyColor)
                                                }
                                            }
                                        }
                                        NeroshopComponents.LinkButton {
                                            Layout.fillWidth: true
                                            enabled: reviewRow.isSeller || modelData.hasOwnProperty("listing")
                                            text: reviewRow.isSeller ? qsTr("Seller: %1").arg(Backend.getDisplayNameByUserId(modelData.seller_id)) : enabled ? modelData.listing.product_name : qsTr("A product that is no longer listed")
                                            onClicked: reviewRow.isSeller ? accountPage.openUser(modelData.seller_id) : accountPage.openProduct(modelData.listing)
                                        }
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: modelData.comments
                                        textFormat: Text.PlainText
                                        wrapMode: Text.Wrap
                                        font.pointSize: 10
                                        color: accountPage.textColor
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        visible: !isNaN(reviewRow.date.getTime())
                                        text: Qt.formatDate(reviewRow.date, "MMMM d, yyyy")
                                        font.pointSize: 9
                                        color: accountPage.secondaryTextColor
                                    }
                                }
                                NeroshopComponents.TextButton {
                                    text: qsTr("Edit")
                                    compact: true
                                    onClicked: reviewDialog.edit(modelData)
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
