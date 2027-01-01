import QtQuick 2.12
import FontAwesome 1.0
import "." as NeroshopComponents

Rectangle {
    id: root
    property string listingKey: ""
    property string imageName: ""
    property bool fallbackToThumbnail: true
    property string emptyText: qsTr("No photo")
    property string errorText: qsTr("Image unavailable")
    property int imagePadding: 6
    property bool compact: false
    property bool primaryFailed: false
    property bool fallbackFailed: false

    readonly property string primarySource: (listingKey && imageName)
        ? "image://listing?id=%1&image_id=%2".arg(listingKey).arg(imageName) : ""
    readonly property string resolvedSource: (primarySource && !primaryFailed) ? primarySource
        : (listingKey && fallbackToThumbnail && imageName !== "thumbnail.jpg" && !fallbackFailed
            ? "image://listing?id=%1&image_id=thumbnail.jpg".arg(listingKey) : "")
    // Where a missing photo is normal, errorText equals emptyText and no warning is shown.
    readonly property bool isBroken: !resolvedSource && (primaryFailed || fallbackFailed) && errorText !== emptyText
    readonly property bool isLoading: resolvedSource.length > 0 && img.status === Image.Loading
    onPrimarySourceChanged: {
        primaryFailed = false
        fallbackFailed = false
    }

    color: NeroshopComponents.Style.surfaceAltColor
    border.color: NeroshopComponents.Style.subtleBorderColor
    radius: 5
    clip: true

    Image {
        id: img
        anchors.fill: parent
        anchors.margins: root.imagePadding
        source: root.resolvedSource
        fillMode: Image.PreserveAspectFit
        mipmap: true
        asynchronous: true
        visible: status === Image.Ready
        onStatusChanged: {
            if (status === Image.Error && root.resolvedSource) {
                if (root.primarySource && !root.primaryFailed) root.primaryFailed = true
                else root.fallbackFailed = true
            }
        }
    }
    Column {
        anchors.centerIn: parent
        width: Math.max(0, parent.width - (root.compact ? 6 : 16))
        spacing: root.compact ? 3 : 8
        visible: !(root.resolvedSource && img.status === Image.Ready)
        Rectangle {
            visible: !root.isLoading && !root.isBroken
            anchors.horizontalCenter: parent.horizontalCenter
            width: root.compact ? 20 : 40
            height: root.compact ? 15 : 30
            radius: 3
            color: "transparent"
            border.color: NeroshopComponents.Style.mutedTextColor
            border.width: root.compact ? 1.5 : 2
            opacity: 0.7
            Rectangle {
                width: root.compact ? 3 : 6
                height: width
                radius: width / 2
                x: root.compact ? 4 : 7
                y: root.compact ? 3 : 6
                color: NeroshopComponents.Style.mutedTextColor
            }
        }
        Text {
            visible: root.isLoading || root.isBroken
            anchors.horizontalCenter: parent.horizontalCenter
            text: root.isLoading ? FontAwesome.clock : FontAwesome.triangleExclamation
            Accessible.ignored: true
            font.family: FontAwesome.fontFamilySolid
            font.weight: Font.Black
            font.pixelSize: root.compact ? 15 : 26
            color: root.isBroken ? NeroshopComponents.Style.warningColor : NeroshopComponents.Style.mutedTextColor
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: root.compact ? Text.NoWrap : Text.WordWrap
            elide: Text.ElideRight
            textFormat: Text.PlainText
            text: root.isLoading ? qsTr("Loading...") : (root.isBroken ? root.errorText : root.emptyText)
            font.pointSize: root.compact ? 7 : 10
            color: NeroshopComponents.Style.mutedTextColor
        }
    }
}
