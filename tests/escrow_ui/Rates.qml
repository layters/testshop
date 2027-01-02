pragma Singleton
import QtQuick 2.12

QtObject {
    readonly property int reevaluate: 0
    signal ratesUpdated()
    function getXmrPrice(currency) { return 200 }
}
