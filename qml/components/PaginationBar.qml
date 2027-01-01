import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12

import "." as NeroshopComponents
import FontAwesome 1.0

Row {
    id: paginationBar
    spacing: 5
    property alias firstButton: backButton
    property alias secondButton: forwardButton
    property alias numberField: currentPageTextField
    property int currentIndex: 0
    property int count: 0
    readonly property int pageNumber: count > 0 ? currentIndex + 1 : 0
    signal pageRequested(int page)

    function submitNumber(text) {
        if (count > 0 && /^[0-9]+$/.test(text))
            pageRequested(Math.max(1, Math.min(count, Number(text))))
        currentPageTextField.text = String(pageNumber)
    }
    onPageNumberChanged: currentPageTextField.text = String(pageNumber)

    property real buttonWidth: 150
    property string buttonColor: "#50446f"//NeroshopComponents.Style.neroshopPurpleColor
    property real buttonRadius: 5
    property real radius: buttonRadius
    property bool showDirectionalIcons: false
    width: childrenRect.width; height: childrenRect.height
    
    Button {
        id: backButton
        text: (!showDirectionalIcons) ? qsTr("Previous") : qsTr("%1  Previous").arg(FontAwesome.arrowAltCircleLeft)//.arg(FontAwesome.angleLeft)//qsTr("<")
        width: paginationBar.buttonWidth
        Accessible.name: qsTr("Previous") // text may carry an icon glyph
        enabled: paginationBar.pageNumber > 1
        activeFocusOnTab: true
        onClicked: paginationBar.pageRequested(paginationBar.pageNumber - 1)
        Keys.onReturnPressed: if (!event.isAutoRepeat) clicked()
        Keys.onEnterPressed: if (!event.isAutoRepeat) clicked()
        background: Rectangle {
            color: paginationBar.buttonColor
            radius: paginationBar.buttonRadius
            opacity: backButton.enabled ? 1.0 : 0.5
            border.width: backButton.visualFocus ? 2 : 0
            border.color: "#b5a5ff"
        }        
        contentItem: Text {
            text: backButton.text
            color: "#ffffff"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        MouseArea {
            anchors.fill: parent
            onPressed: mouse.accepted = false
            cursorShape: backButton.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        }
    }

    TextField {
        id: currentPageTextField
        width: 50
        enabled: paginationBar.count > 0
        activeFocusOnTab: true
        Accessible.name: qsTr("Page number")
        text: "0"
        horizontalAlignment: TextInput.AlignHCenter
        verticalAlignment: TextInput.AlignVCenter
        inputMethodHints: Qt.ImhDigitsOnly
        onEditingFinished: paginationBar.submitNumber(text)
        selectByMouse: true
        color: "#000000"
        background: Rectangle {
            radius: paginationBar.radius
            border.width: currentPageTextField.activeFocus ? 2 : 0
            border.color: paginationBar.buttonColor
        }
    }

    Button {
        id: forwardButton
        text: (!showDirectionalIcons) ? qsTr("Next") : qsTr("Next  %1").arg(FontAwesome.arrowAltCircleRight)//.arg(FontAwesome.angleRight)//qsTr(">")
        width: paginationBar.buttonWidth
        Accessible.name: qsTr("Next")
        enabled: paginationBar.pageNumber < paginationBar.count
        activeFocusOnTab: true
        onClicked: paginationBar.pageRequested(paginationBar.pageNumber + 1)
        Keys.onReturnPressed: if (!event.isAutoRepeat) clicked()
        Keys.onEnterPressed: if (!event.isAutoRepeat) clicked()
        background: Rectangle {
            color: paginationBar.buttonColor
            radius: paginationBar.buttonRadius
            opacity: forwardButton.enabled ? 1.0 : 0.5
            border.width: forwardButton.visualFocus ? 2 : 0
            border.color: "#b5a5ff"
        }
        contentItem: Text {
            text: forwardButton.text
            color: "#ffffff"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            //font.family: "Font Awesome 6 Free"//FontAwesome.fontFamily//FontAwesome.fontFamilySolid
            //font.weight: Font.Bold
        }    
        MouseArea {
            anchors.fill: parent
            onPressed: mouse.accepted = false
            cursorShape: forwardButton.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
        }    
    }
}
