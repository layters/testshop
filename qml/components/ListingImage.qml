import QtQuick 2.12

Image {
    id: view
    property bool showPlaceholder: true
    property var listing
    property int imageIndex: 0

    function imageSource(item, index) {
        const images = item && item.product_images
        const record = images && index >= 0 && index < images.length && images[index]
        if (!record || !record.name || !item.key) return ""
        return "image://listing/" + encodeURIComponent(item.key) + "/" + encodeURIComponent(record.name)
                + (record.manifest ? "/" + record.manifest : "") + (index === 0 ? "/cover" : "")
    }

    source: imageSource(listing, imageIndex)

    // A first request often fails while Tor is still opening the circuit, so ask again by itself
    property int retries: 0
    onListingChanged: { retry.stop(); retries = 0 }
    onImageIndexChanged: { retry.stop(); retries = 0 }
    onStatusChanged: if (status === Image.Error && retries < 3) retry.restart()
    function reload(manual) {
        if (status !== Image.Error) return
        retry.stop()
        retries = manual ? 0 : retries + 1
        source = ""
        source = Qt.binding(function() { return view.imageSource(view.listing, view.imageIndex) })
    }
    Timer {
        id: retry
        interval: [12000, 30000, 60000][Math.min(view.retries, 2)] + Math.floor(Math.random() * 3000)
        onTriggered: view.reload(false)
    }
    MouseArea {
        anchors.fill: parent
        enabled: view.status === Image.Error
        cursorShape: Qt.PointingHandCursor
        onClicked: view.reload(true)
    }
    asynchronous: true
    cache: false // Let a later visit retry a miss. The provider caches verified images.
    fillMode: Image.PreserveAspectFit
    mipmap: true

    Image {
        visible: view.showPlaceholder && view.status !== Image.Ready
        anchors.fill: parent
        fillMode: Image.PreserveAspectFit
        source: "qrc:/assets/images/image_gallery.png"
    }
}
