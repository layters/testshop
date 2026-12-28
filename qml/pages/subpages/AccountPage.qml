// This page shows the logged in user their own account: picture, display name, user id, account age and ratings
import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
import QtGraphicalEffects 1.12 // ColorOverlay, OpacityMask

import FontAwesome 1.0

import "../../components" as NeroshopComponents

Page {
    id: accountPage
    background: Rectangle {
        color: "transparent"
    }
    property string userId: User.logged ? User.getId() : ""
    property var userModel: User.logged ? Backend.getUser(userId) : ({}) // empty if the account can't be found on the network
    property var ratingsModel: User.logged ? Backend.getSellerRatings(userId) : []
    property int ratingsCount: Backend.getSellerRatingsCount(ratingsModel)
    property date createdAt: new Date(userModel.hasOwnProperty("created_at") ? userModel.created_at : NaN)
    property int accountAge: isNaN(createdAt.getTime()) ? -1 : Math.max(0, Math.floor((Date.now() - createdAt.getTime()) / 86400000)) // in days

    property string textColor: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
    property string secondaryTextColor: (NeroshopComponents.Style.darkTheme) ? "#d0d0d0" : "#464646"
    property string baseColor: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#0e0e11" : "#101010") : "#f0f0f0"
    property string borderColor: (NeroshopComponents.Style.darkTheme) ? "#404040" : "#4d4d4d"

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
            y: 20
            anchors.horizontalCenter: parent.horizontalCenter
            width: Math.min(parent.width - 40, 1200)
            spacing: 20

            // Picture, name and id
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: identityRow.height + 40
                color: accountPage.baseColor
                border.color: accountPage.borderColor
                radius: 15

                RowLayout {
                    id: identityRow
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left; anchors.leftMargin: 20
                    anchors.right: parent.right; anchors.rightMargin: anchors.leftMargin
                    spacing: 20

                    Rectangle {
                        id: pictureRect
                        Accessible.role: Accessible.Graphic
                        Accessible.name: qsTr("Account picture")
                        Layout.preferredWidth: 128; Layout.preferredHeight: 128
                        Layout.alignment: Qt.AlignTop
                        color: NeroshopComponents.Style.getColorsFromTheme()[1]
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
                            color: "#ffffff"
                            visible: picture.status !== Image.Ready
                        }

                        Image {
                            id: picture
                            property string identicon: accountPage.userId ? "https://api.dicebear.com/6.x/identicon/png?seed=%1".arg(accountPage.userId) : ""
                            anchors.fill: parent
                            source: !accountPage.userModel.hasOwnProperty("avatar") ? identicon : "image://avatar?id=%1&image_id=%2".arg(accountPage.userModel.key).arg(accountPage.userModel.avatar.name)
                            fillMode: Image.PreserveAspectCrop
                            mipmap: true
                            asynchronous: true
                            onStatusChanged: {
                                if (picture.status === Image.Error && picture.source != picture.identicon) {
                                    picture.source = picture.identicon
                                }
                            }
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
                            text: hasName ? accountPage.userModel.display_name : qsTr("No display name")
                            textFormat: Text.PlainText
                            elide: Text.ElideRight
                            font.pixelSize: 24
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
                            color: accountPage.secondaryTextColor
                        }

                        Text {
                            Layout.topMargin: 10
                            text: qsTr("User ID")
                            font.bold: true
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
                                font.pixelSize: 13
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
                                Layout.preferredWidth: 40; Layout.preferredHeight: 40
                                text: qsTr("Copy user ID")
                                display: AbstractButton.IconOnly
                                enabled: accountPage.userId.length > 0
                                hoverEnabled: true
                                icon.source: "qrc:/assets/images/copy.png"
                                icon.color: accountPage.textColor
                                background: Rectangle {
                                    color: "transparent"
                                    border.color: (copyButton.hovered || copyButton.visualFocus) ? accountPage.borderColor : "transparent"
                                    radius: 5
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
                    }
                }
            }

            // Account age, reputation and rating counts
            RowLayout {
                Layout.fillWidth: true
                spacing: 15

                Repeater {
                    model: [
                        { icon: FontAwesome.clock, iconColor: "#4169e1", value: accountPage.accountAge >= 0 ? accountPage.accountAge : "-", title: accountPage.accountAge < 0 ? qsTr("Account age") : (accountPage.accountAge == 1) ? qsTr("Day old") : qsTr("Days old") },
                        { icon: FontAwesome.star, iconColor: "#ffd700", value: accountPage.ratingsCount > 0 ? Backend.getSellerReputation(accountPage.ratingsModel) + "%" : "-", title: accountPage.ratingsCount > 0 ? qsTr("Reputation") : qsTr("No ratings yet") },
                        { icon: FontAwesome.thumbsUp, iconColor: "#2cba78", value: Backend.getSellerGoodRatings(accountPage.ratingsModel), title: qsTr("Good ratings") },
                        { icon: FontAwesome.thumbsDown, iconColor: "#c32235", value: Backend.getSellerBadRatings(accountPage.ratingsModel), title: qsTr("Bad ratings") }
                    ]
                    delegate: Rectangle {
                        Accessible.role: Accessible.StaticText
                        Accessible.name: qsTr("%1: %2").arg(modelData.title).arg(modelData.value)
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1 // same width for every box
                        Layout.preferredHeight: 110
                        color: accountPage.baseColor
                        border.color: accountPage.borderColor
                        radius: 15

                        Row {
                            anchors.centerIn: parent
                            spacing: 15
                            Text {
                                anchors.verticalCenter: parent.verticalCenter
                                text: modelData.icon
                                font.family: FontAwesome.fontFamily
                                font.bold: true
                                font.pixelSize: 32
                                color: modelData.iconColor
                            }
                            Column {
                                anchors.verticalCenter: parent.verticalCenter
                                spacing: 5
                                Text {
                                    text: modelData.value
                                    font.bold: true
                                    font.pointSize: 20
                                    color: accountPage.textColor
                                }
                                Text {
                                    text: modelData.title
                                    color: accountPage.secondaryTextColor
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
