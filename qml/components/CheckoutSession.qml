pragma Singleton
import QtQuick 2.12

// The page is destroyed when the buyer goes back to the cart.
QtObject {
    property string owner: User.logged ? User.getId() : ""
    property var draft: ({})
    property int option: -1
    property int generation: 0

    function reset() {
        owner = User.logged ? User.getId() : ""
        draft = {}
        option = -1
        ++generation
    }

    property Connections account: Connections {
        target: User
        function onUserChanged() { reset() }
        function onUserLogged() { reset() }
    }
}
