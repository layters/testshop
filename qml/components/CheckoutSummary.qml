import QtQuick 2.12
import QtQuick.Layouts 1.12
import FontAwesome 1.0
import "." as C

C.SectionCard {
    id: root
    property var groups
    property bool compact: false
    signal showChange(Item row)
    property string preferredFiat
    title: qsTr("Order Summary")
    cardPadding: compact ? 10 : 16
    contentSpacing: compact ? 5 : 12

    Repeater {
        model: root.groups
        ColumnLayout {
            id: seller
            readonly property var group: modelData
            Layout.fillWidth: true
            spacing: 0
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: header.implicitHeight + (root.compact ? 8 : 14)
                color: C.Style.surfaceAltColor
                border.color: C.Style.borderColor
                RowLayout {
                    id: header
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 8
                    Text {
                        text: FontAwesome.store
                        font.family: FontAwesome.fontFamilySolid
                        font.weight: Font.Black
                        font.pixelSize: 12
                        color: C.Style.mutedTextColor
                        Accessible.ignored: true
                    }
                    Text {
                        Layout.fillWidth: true
                        text: seller.group.display
                        textFormat: Text.PlainText
                        font.bold: true
                        font.pointSize: 10
                        color: C.Style.linkHoverColor
                        elide: Text.ElideMiddle
                    }
                    C.PriceDisplay {
                        visible: seller.group.priced
                        amount: seller.group.total
                        currency: "XMR"
                        preferredFiat: root.preferredFiat
                        compact: true
                        inline: true
                        showIcon: false
                    }
                }
            }
            Repeater {
                model: seller.group.items
                Rectangle {
                    id: line
                    readonly property var item: modelData
                    Component.onCompleted: if (item.highlight) root.showChange(line)
                    Layout.fillWidth: true
                    implicitHeight: row.implicitHeight + (root.compact ? 8 : 16)
                    color: C.Style.surfaceColor
                    border.color: C.Style.subtleBorderColor
                    RowLayout {
                        id: row
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 10
                        C.ListingThumbnail {
                            Layout.preferredWidth: root.compact ? 39 : 52
                            Layout.preferredHeight: Layout.preferredWidth
                            errorText: qsTr("—")
                            compact: true
                            listingKey: line.item.key
                            imageName: line.item.image
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: root.compact ? 2 : 4
                            Text {
                                Layout.fillWidth: true
                                text: line.item.title
                                textFormat: Text.PlainText
                                color: C.Style.textColor
                                font.bold: true
                                font.pointSize: 10
                                wrapMode: Text.Wrap
                                maximumLineCount: root.compact ? 1 : 2
                                elide: Text.ElideRight
                            }
                            RowLayout {
                                spacing: 6
                                Text {
                                    text: qsTr("Qty %1").arg(line.item.quantity)
                                    color: C.Style.mutedTextColor
                                    font.pointSize: 9.5
                                }
                                Text {
                                    visible: line.item.xmr > 0
                                    text: "×"
                                    color: C.Style.mutedTextColor
                                }
                                C.PriceDisplay {
                                    visible: line.item.xmr > 0
                                    amount: line.item.xmr
                                    currency: "XMR"
                                    preferredFiat: root.preferredFiat
                                    compact: true
                                    inline: true
                                }
                            }
                            Text {
                                visible: text.length > 0
                                Layout.fillWidth: true
                                text: line.item.note
                                textFormat: Text.PlainText
                                color: C.Style.warningColor
                                font.pointSize: 9.5
                                font.bold: true
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }
            }
        }
    }
}
