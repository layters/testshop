import QtQuick 2.12
import QtQuick.Controls 2.12
import QtQuick.Layouts 1.12
//import QtGraphicalEffects 1.12
import Qt.labs.platform 1.1 // FileDialog (since Qt 5.8) // change to "import QtQuick.Dialogs" if using Qt 6.2

import FontAwesome 1.0

import neroshop.CurrencyExchangeRates 1.0

import "." as NeroshopComponents
// This page provides an interface for modifying the configuration file, "settings.lua"
// Stuff like themes, preferred currency, language, etc. will go here and will not be associated with an account but with the application config itself. This is to preserve privacy and reduce the size of the database
// default monero nodes cannot be modified but user may add addtional nodes to the nodelist

Popup {
    id: settingsDialog
    width: Overlay.overlay ? Math.min(700, Overlay.overlay.width - 16) : 700
    visible: false
    focus: true
    modal: true//clip: true
    closePolicy: Popup.CloseOnEscape
    property alias currentIndex: settingsStack.currentIndex
    // General tab properties
    property alias theme: themeBox
    property alias currency: currencyBox
    property alias language: languageBox
    property alias hideHomepageButton: hideHomepageButtonSwitch.checked
    property alias hidePriceDisplay: priceDisplaySwitch.checked
    property alias hideWalletSyncBarOnFull: walletSyncBarSwitch.checked
    // Wallet settings
    property alias balanceDisplay: balanceDisplayBox.currentIndex//property alias balanceDisplay: balanceDisplayBox.currentText
    property alias balanceAmountPrecision: balancePrecisionBox.currentText
    property alias showCurrencySign: showCurrencySignSwitch.checked
    property alias blockExplorer: blockExplorerBox.currentText
    property alias requirePasswordOnWithdrawal: requirePasswordOnWithdrawalSwitch.checked
    // Catalog settings
    property alias catalogPriceBox: priceDisplayBox
    property alias hideProductDetails: hideProductDetailsSwitch.checked
    property alias gridDetailsAlignCenter: gridDetailsAlignCenterSwitch.checked
    property alias catalogViewBox: viewBox
    property alias hideIllicitProducts: hideIllicitProductsSwitch.checked
    property alias hideNsfwProducts: hideNsfwProductsSwitch.checked
    // Monero tab properties
    property alias moneroNodeType: nodeTypeStackLayout.currentIndex//nodeTypeGroup.checkedButton.stackLayoutIndex
    property string monerodPath: monerodPathField.text
    property string moneroDataDir: (moneroDataDirField.text.length < 1) ? moneroDataDirField.placeholderText : moneroDataDirField.text
    property bool confirmExternalBind: confirmExternalBindSwitch.checked
    property bool restrictedRpc: restrictedRpcSwitch.checked
    property string moneroDaemonUsername: moneroDaemonRpcLoginUser.text
    property string moneroDaemonPassword: moneroDaemonRpcLoginPwd.text
    property bool moneroDaemonAutoSync: (nodeTypeStackLayout.currentIndex == remoteNodeButton.stackLayoutIndex) ? autoNodeSyncSwitch.checked : autoDaemonSyncSwitch.checked
    property Button moneroDaemonConnectButton: (nodeTypeStackLayout.currentIndex == remoteNodeButton.stackLayoutIndex) ? remoteNodeConnectButton : localNodeConnectButton
    property string lastSelectedNode: Settings.getString("monero/daemon/last_selected_node")
    property bool rememberWallet: Settings.getBool("remember_wallet")
    property string lastOpenedWallet: Settings.getString("last_opened_wallet")
    // Listing properties
    property int lastUsedListingSorting: 0
    
    property bool manualConnection: false
    property bool pendingRemoteSync: false
    onManualConnectionChanged: if (manualConnection) pendingRemoteSync = false
    onMoneroDaemonAutoSyncChanged: if (!moneroDaemonAutoSync && !manualConnection) cancelNodeSync()
    onMoneroNodeTypeChanged: cancelNodeSync()

    function cancelNodeSync() {
        pendingRemoteSync = false
        if (Wallet.opened) Wallet.cancelNodeSync()
    }

    function resumeRemoteSync() {
        if (pendingRemoteSync && moneroDaemonAutoSync && moneroNodeType === 0)
            connectRemoteNode(true)
    }

    function nodeAddress(host, port) {
        // Keep the scheme and bracketed IPv6 host together. Reject inline logins.
        if (!host) return ""
        const match = /^(?:(https?):\/\/)?(\[[0-9a-f:.]+\]|[a-z0-9._-]+)(?::([0-9]+))?\/?$/i.exec(host.trim())
        if (!match) return ""
        port = port.trim()
        if (port && match[3] && port !== match[3]) return ""
        port = port || match[3] || Wallet.getNetworkPort()
        if (!/^[0-9]+$/.test(port) || Number(port) < 1 || Number(port) > 65535) return ""
        return (match[1] ? match[1].toLowerCase() + "://" : "") + match[2] + ":" + Number(port)
    }

    function nodeKey(address) {
        return nodeAddress(address, "").toLowerCase().replace(/^http:\/\//, "")
    }

    function clearCustomNode() {
        moneroNodeIPField.text = ""
        moneroNodePortField.text = ""
    }

    function connectRemoteNode(automatic) {
        if (!Wallet.opened || (automatic && manualConnection)) return
        const custom = !automatic && moneroNodeIPField.text.length > 0
        const address = custom ? nodeAddress(moneroNodeIPField.text, moneroNodePortField.text)
                               : nodeAddress(moneroRemoteNodeList.selectedNode, "")
        // The login timer can fire before the directory or the saved row arrives.
        pendingRemoteSync = automatic && (!address || (!!lastSelectedNode && nodeKey(lastSelectedNode) !== nodeKey(address)))
        if (pendingRemoteSync) return
        if (!address) {
            messageBox.text = qsTr("Choose a remote node or enter a valid address and port.")
            messageBox.open()
            return
        }
        if (!automatic) manualConnection = true
        const split = address.lastIndexOf(":")
        const useLogin = nodeKey(remoteLogin.loginNode) === nodeKey(address) &&
                         nodeKey(remoteLogin.node) === nodeKey(address)
        Wallet.nodeConnect(address.slice(0, split), address.slice(split + 1),
                           useLogin ? remoteUsername.text : "", useLogin ? remotePassword.text : "")
    }

    Connections {
        target: Wallet
        function onIsOpenedChanged() {
            settingsDialog.manualConnection = false
            settingsDialog.pendingRemoteSync = false
        }
    }

    function resetScrollBar() {
        scrollView.ScrollBar.vertical.position = 0.0
    }
    
    function save() {
        // SettingsManager returns the startup snapshot. Keep later edits across unrelated saves.
        const initial = Settings.getJsonRootObject()
        const monero = initial.monero || {}
        const settings_obj = Object.assign({}, initial, {
            // general
            preferred_currency: currencyBox.currentText,
            price_source: Settings.getString("price_source"),
            dark_theme: NeroshopComponents.Style.darkTheme,//(themeBox.currentText != "DefaultLight"),
            theme: themeBox.currentText,
            language: languageBox.currentText,//currentIndex,
            hide_homepage_button: hideHomepageButtonSwitch.checked,
            hide_price_display: priceDisplaySwitch.checked,
            hide_wallet_sync_bar_on_full: walletSyncBarSwitch.checked,
            remember_wallet: rememberWallet,
            last_opened_wallet: lastOpenedWallet,
            /*window_width: Settings.getInt()("window_width"),
            window_height: Settings.getInt()("window_height"),
            window_mode: Settings.getInt()("window_mode"),*/
            // catalog
            catalog: Object.assign({}, initial.catalog, {
                price_display: priceDisplayBox.currentText,//currentIndex,
                hide_product_details: hideProductDetailsSwitch.checked,
                catalog_view: viewBox.currentText,//currentIndex,
                grid_details_align_center: gridDetailsAlignCenterSwitch.checked,
                hide_illegal_products: hideIllicitProductsSwitch.checked,
            }),
            // nodes / network
            monero: Object.assign({}, monero, {
                daemon: Object.assign({}, monero.daemon, {
                    //network_type: Wallet.getNetworkTypeString(),
                    confirm_external_bind: confirmExternalBindSwitch.checked,
                    restricted_rpc: restrictedRpcSwitch.checked,
                    data_dir: settingsDialog.moneroDataDir,
                    auto_sync: settingsDialog.moneroDaemonAutoSync,
                    node_type: settingsDialog.moneroNodeType,
                    executable: settingsDialog.monerodPath,
                    last_selected_node: nodeAddress(lastSelectedNode || moneroRemoteNodeList.selectedNode, ""),
                }),
                wallet: Object.assign({}, monero.wallet, {
                    balance_display: balanceDisplayBox.currentText,//currentIndex,
                    balance_amount_precision: Number(balancePrecisionBox.currentText),
                    show_currency_sign: showCurrencySignSwitch.checked,
                    block_explorer: blockExplorerBox.currentText,//currentIndex,
                    ////require_password_on_withdrawal: requirePasswordOnWithdrawalSwitch.checked,
                    seed_language: seedLanguageBox.currentText,
                }),
            }),
            // proxy / privacy
            // dht / privacy
            data_expiration: Object.assign({}, initial.data_expiration, {
                ////user: userExpBox.currentText,
                listing: listingExpBox.currentText,
                product_rating: productRatingExpBox.currentText,
                ////seller_rating: sellerRatingExpBox.currentText,
                order: orderExpBox.currentText,
                message: messageExpBox.currentText,
            }),
            // paths
            wallet_directory: (Settings.getString("wallet_directory").length > 0) ? Settings.getString("wallet_directory") : neroshopDefaultWalletDirPath,
        }, escrowPanel.changes)
        
        const settings_json = JSON.stringify(settings_obj);
        //console.log("Settings changed: ")
        //console.log("Saving to ", neroshopDataDirPath + "/settings.json")
        Settings.saveJson(settings_json)
        
        //-----------------------------------------------------------------
        
        // Update QSettings
        Settings.setString("preferred_currency", currencyBox.currentText)
        Settings.setBool("dark_theme", NeroshopComponents.Style.darkTheme)
        // Note: Theme has some sort of bug where it resets to an empty string
        if(themeBox.currentText.length > 0) {
            Settings.setString("theme", themeBox.currentText)
        }
        Settings.setString("language", languageBox.currentText)
        Settings.setBool("hide_homepage_button", hideHomepageButtonSwitch.checked)
        Settings.setBool("hide_price_display", priceDisplaySwitch.checked)
        Settings.setBool("hide_wallet_sync_bar_on_full", walletSyncBarSwitch.checked)
        Settings.setBool("remember_wallet", rememberWallet)
        Settings.setString("last_opened_wallet", lastOpenedWallet)
        
        // Catalog group
        Settings.setString("catalog/price_display", priceDisplayBox.currentText);
        Settings.setBool("catalog/hide_product_details", hideProductDetailsSwitch.checked);
        Settings.setString("catalog/catalog_view", viewBox.currentText);
        Settings.setBool("catalog/grid_details_align_center", gridDetailsAlignCenterSwitch.checked);
        Settings.setBool("catalog/hide_illegal_products", hideIllicitProductsSwitch.checked);
        Settings.setBool("catalog/hide_nsfw_products", hideNsfwProductsSwitch.checked);

        // Monero daemon group
        Settings.setBool("monero/daemon/confirm_external_bind", confirmExternalBindSwitch.checked);
        Settings.setBool("monero/daemon/restricted_rpc", restrictedRpcSwitch.checked);
        Settings.setString("monero/daemon/data_dir", settingsDialog.moneroDataDir);
        Settings.setBool("monero/daemon/auto_sync", settingsDialog.moneroDaemonAutoSync);
        Settings.setInt("monero/daemon/node_type", settingsDialog.moneroNodeType);
        Settings.setString("monero/daemon/executable", settingsDialog.monerodPath);
        lastSelectedNode = settings_obj.monero.daemon.last_selected_node
        Settings.setString("monero/daemon/last_selected_node", lastSelectedNode)

        // Monero wallet group
        Settings.setString("monero/wallet/balance_display", balanceDisplayBox.currentText);
        Settings.setInt("monero/wallet/balance_amount_precision", Number(balancePrecisionBox.currentText));
        Settings.setBool("monero/wallet/show_currency_sign", showCurrencySignSwitch.checked);
        Settings.setString("monero/wallet/block_explorer", blockExplorerBox.currentText);
        //Settings.setBool("monero/wallet/require_password_on_withdrawal", requirePasswordOnWithdrawalSwitch.checked); // Uncomment if used
        Settings.setString("monero/wallet/seed_language", seedLanguageBox.currentText);

        // Data expiration group
        Settings.setString("data_expiration/listing", listingExpBox.currentText);
        Settings.setString("data_expiration/product_rating", productRatingExpBox.currentText);
        Settings.setString("data_expiration/order", orderExpBox.currentText);
        Settings.setString("data_expiration/message", messageExpBox.currentText);

        // Paths
        if (Settings.getString("wallet_directory").length > 0) {
            Settings.setString("wallet_directory", Settings.getString("wallet_directory"));
        } else {
            Settings.setString("wallet_directory", neroshopDefaultWalletDirPath);
        }
    }
    
    background: Rectangle {
        implicitWidth: 700
        implicitHeight: 500
        color: NeroshopComponents.Style.getColorsFromTheme()[2]
        ////border.color: "white"//; border.width: 1
        radius: 8
        //DragHandler { target: settingsDialog }   
        
        Rectangle {
            id: titleBar
            color: "#323232"
            height: 40//settingsDialog.topPadding
            width: parent.width
            anchors.left: parent.left
            anchors.right: parent.right
            radius: 6
            // Rounded top corners??
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: parent.height / 2
                color: parent.color
            }
            
            Label {
                text: "Settings"
                color: "#ffffff"
                font.bold: true
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.verticalCenter: parent.verticalCenter
            }
            
            Button {
                id: closeButton
                Accessible.name: qsTr("Close settings")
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
                    settingsDialog.close()
                }
            }
        }
    }
              
        TabBar {
            id: settingsBar
            anchors.top: parent.top
            anchors.topMargin: titleBar.height
            anchors.horizontalCenter: parent.horizontalCenter
            property string buttonOnColor: "#030380"
            property string buttonOffColor: "transparent"//"#ffffff"
            background: Rectangle { color: "transparent" } // hide white corners when tabButton radius is set
            property real buttonRadius: 3
            
            TabButton { 
                id: generalSettingsButton
                text: qsTr("General")
                Accessible.name: text
                width: implicitWidth + 20
                onClicked: {
                    settingsStack.currentIndex = 0
                    resetScrollBar()
                }
                display: AbstractButton.TextOnly
                checkable: true
                checked: (settingsStack.currentIndex == 0)                
                background: Rectangle {
                    color: (parent.checked) ? settingsBar.buttonOnColor : settingsBar.buttonOffColor
                    radius: settingsBar.buttonRadius//;border.color: parent.hovered ? settingsBar.buttonOnColor : settingsBar.buttonOffColor
                }
                // This will remove the icon :(
                contentItem: Text {
                    text: parent.text
                    color: (parent.checked) ? "#ffffff" : ((NeroshopComponents.Style.darkTheme) ? "#e0e0e0" : "#353637")//"#000000" : "#ffffff"
                    horizontalAlignment: Text.AlignHCenter//anchors.horizontalCenter: parent.horizontalCenter
                    verticalAlignment: Text.AlignVCenter                    
                    font.bold: true//(parent.checked) ? true : false
                    //font.family: FontAwesome.fontFamily
                }         
                MouseArea {
                    anchors.fill: parent
                    onPressed: mouse.accepted = false
                    cursorShape: !parent.checked ? Qt.PointingHandCursor : Qt.ArrowCursor
                }       
            }
            
            TabButton { 
                text: qsTr("Network")
                Accessible.name: text
                width: implicitWidth + 20
                onClicked: {
                    settingsStack.currentIndex = 1
                    resetScrollBar()
                }
                display: AbstractButton.TextOnly
                checkable: true
                checked: (settingsStack.currentIndex == 1)
                background: Rectangle {
                    color: (parent.checked) ? settingsBar.buttonOnColor : settingsBar.buttonOffColor
                    radius: settingsBar.buttonRadius
                }
                contentItem: Text {
                    text: parent.text
                    color: (parent.checked) ? "#ffffff" : ((NeroshopComponents.Style.darkTheme) ? "#e0e0e0" : "#353637")
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter                    
                    font.bold: true
                    //font.family: FontAwesome.fontFamily
                }
                MouseArea {
                    anchors.fill: parent
                    onPressed: mouse.accepted = false
                    cursorShape: !parent.checked ? Qt.PointingHandCursor : Qt.ArrowCursor
                }
            }   
            
            TabButton { 
                text: qsTr("Privacy")
                Accessible.name: text
                width: implicitWidth + 20
                onClicked: {
                    settingsStack.currentIndex = 2
                    resetScrollBar()
                }
                display: AbstractButton.TextOnly
                checkable: true
                checked: (settingsStack.currentIndex == 2)
                background: Rectangle {
                    color: (parent.checked) ? settingsBar.buttonOnColor : settingsBar.buttonOffColor
                    radius: settingsBar.buttonRadius
                }
                contentItem: Text {
                    text: parent.text
                    color: (parent.checked) ? "#ffffff" : ((NeroshopComponents.Style.darkTheme) ? "#e0e0e0" : "#353637")
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter                    
                    font.bold: true
                    //font.family: FontAwesome.fontFamily
                }
                MouseArea {
                    anchors.fill: parent
                    onPressed: mouse.accepted = false
                    cursorShape: !parent.checked ? Qt.PointingHandCursor : Qt.ArrowCursor
                }
            }
            TabButton {
                text: qsTr("Escrow")
                Accessible.name: text
                width: implicitWidth + 20
                checked: settingsStack.currentIndex === 3
                onClicked: {
                    settingsStack.currentIndex = 3
                    resetScrollBar()
                }
                background: Rectangle {
                    color: parent.checked ? settingsBar.buttonOnColor : settingsBar.buttonOffColor
                    radius: settingsBar.buttonRadius
                    border.width: parent.visualFocus ? 2 : 0
                    border.color: parent.checked ? "white" : settingsStack.contentBoxBorderColor
                }
                contentItem: Text {
                    text: parent.text
                    color: parent.checked ? "white" : settingsStack.contentBoxBorderColor
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    font.bold: true
                }
            }
        }
        /*Rectangle {
            id : decorator
            property real targetX: settingsBar.currentItem.x// - width * 2//settingsBar.currentItem.x + settingsBar.x// - width//generalSettingsButton.width// + width * 2
            anchors.top: settingsBar.bottom
            width: settingsBar.currentItem.width
            height: 2
            color: "#ffffff"//"#030380"
            NumberAnimation on x {
                duration: 200;
                to: decorator.targetX
                running: decorator.x != decorator.targetX
            }
        }*/        
    ScrollView {    
        id: scrollView
        width: parent.width; height: 385//anchors.fill: parent
        anchors.top: settingsBar.bottom
        anchors.topMargin: 10
        anchors.leftMargin: 10; anchors.rightMargin: anchors.leftMargin
        contentWidth: availableWidth
        contentHeight: settingsStack.currentIndex === 3 ? escrowPanel.implicitHeight : settingsStack.implicitHeight
        clip: true
        ScrollBar.vertical.policy: ScrollBar.AsNeeded//ScrollBar.AlwaysOn
        background: Rectangle { color: "transparent"; /*border.color: "blue"*/ } // todo: remove border from ScrollView
    
        StackLayout {
            id: settingsStack
            anchors.fill: parent//anchors.top: parent.top//settingsBar.bottom
            
            property real contentBoxWidth: Math.min(600, scrollView.availableWidth - 16)
            property string contentBoxColor: "transparent"
            property string contentBoxBorderColor: (NeroshopComponents.Style.darkTheme) ? "#f0f0f0" : "#4d4d4d"//"#030380"
            property real comboBoxWidth: Math.min(300, contentBoxWidth / 2)
            property real comboBoxButtonWidth: 50
            property bool comboBoxNestedButton: true
            
        ColumnLayout {
            id: generalSettings
            Layout.preferredWidth: parent.width//Layout.minimumWidth: parent.width - 10 // 10 is the scrollView's right margin
            //Layout.topMargin: 20 //Layout.fillWidth: true//Layout.alignment//anchors.fill: parent
            spacing: 30
            GroupBox {
                //Layout.row: 0
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: settingsStack.contentBoxWidth
                title: qsTr("Appearance")
                //width: scrollView.width//contentWidth // does nothing
                background: Rectangle {
                    y: parent.topPadding - parent.bottomPadding
                    width: parent.width
                    height: parent.height - parent.topPadding + parent.bottomPadding
                    color: settingsStack.contentBoxColor
                    border.color: settingsStack.contentBoxBorderColor
                    radius: 2
                }
                label: Label {
                    x: parent.leftPadding
                    width: parent.availableWidth
                    text: parent.title
                    color: parent.background.border.color//"#030380"
                    elide: Text.ElideRight
                }
                
                ColumnLayout {
                    id: appColumn
                    width: parent.width; height: childrenRect.height
                    //spacing: 200 // spacing between Row items
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            text: qsTr("Theme:")
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                            anchors.verticalCenter: themeBox.verticalCenter//Layout.alignment: Qt.AlignLeft; Layout.leftMargin: 0
                        }
                        NeroshopComponents.ComboBox {
                            id: themeBox
                            Accessible.name: qsTr("Theme: %1").arg(displayText)
                            anchors.right: parent.right//Layout.alignment: Qt.AlignRight; Layout.rightMargin: 0
                            width: settingsStack.comboBoxWidth
                            currentIndex: model.indexOf(Settings.getString("theme"))//Component.onCompleted: currentIndex = model.indexOf(NeroshopComponents.Style.themeName) // Set the initial currentIndex to the index in the array containing themeName string
                            displayText: currentText
                            property string lastUsedDarkTheme: Settings.getBool("dark_theme") ? Settings.getString("theme") : "DefaultDark"
                            property string lastUsedLightTheme: !Settings.getBool("dark_theme") ? Settings.getString("theme") : "DefaultLight"
                            model: ["DefaultDark", "DefaultLight", "PurpleDust"]
                            onActivated: {
                                if(currentText == "PurpleDust") {
                                    NeroshopComponents.Style.darkTheme = true
                                    lastUsedDarkTheme = currentText
                                }
                                if(currentText == "DefaultDark") {
                                    NeroshopComponents.Style.darkTheme = true
                                    lastUsedDarkTheme = currentText
                                }
                                if(currentText == "DefaultLight") {
                                    NeroshopComponents.Style.darkTheme = false
                                    lastUsedLightTheme = currentText
                                }
                                NeroshopComponents.Style.themeName = currentText//displayText // update the actual theme (name)
                                themeSwitcher.checked = !NeroshopComponents.Style.darkTheme // update the theme switch                           
                                console.log("Theme set to", currentText)
                                settingsDialog.save()
                            }
                            indicatorWidth: settingsStack.comboBoxButtonWidth
                            indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            color: "#f2f2f2"
                        } // ComboBox   
                    }
                    // Display currency    
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: currencyBox.verticalCenter
                            text: qsTr("Display currency:")
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                            //Layout.alignment: Qt.AlignLeft; Layout.leftMargin: 0
                        }
                      
                        NeroshopComponents.ComboBox {
                            id: currencyBox
                            Accessible.name: qsTr("Display currency: %1").arg(displayText)
                            anchors.right: parent.right//Layout.alignment: Qt.AlignRight; Layout.rightMargin: 0
                            width: settingsStack.comboBoxWidth
                            currentIndex: model.indexOf(Settings.getString("preferred_currency").toUpperCase())
                            displayText: currentText
                            //editable: true; selectTextByMouse: true
                            model: Backend.getCurrencyList()
                            //implicitContentWidthPolicy: ComboBox.WidestText//ComboBox.ContentItemImplicitWidth
                            onActivated: {
                                priceDisplayText.currency = displayText
                            }
                            onCurrentTextChanged: settingsDialog.save()
                            indicatorWidth: settingsStack.comboBoxButtonWidth
                            indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            color: "#f2f2f2"//(NeroshopComponents.Style.darkTheme) ? "#101010" : "#f0f0f0"
                            //textColor: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }
                    }
                    // Price source
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: priceSourceBox.verticalCenter
                            text: qsTr("Price source:")
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        }

                        NeroshopComponents.ComboBox {
                            id: priceSourceBox
                            anchors.right: parent.right
                            width: settingsStack.comboBoxWidth
                            model: [qsTr("Automatic"), "Haveno"]
                            currentIndex: Settings.getString("price_source") === "Haveno" ? 1 : 0
                            displayText: currentText
                            onActivated: {
                                // save() can run before the combo box has finished loading.
                                Settings.setString("price_source", index === 1 ? "Haveno" : "Automatic")
                                settingsDialog.save()
                            }
                            indicatorWidth: settingsStack.comboBoxButtonWidth
                            indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            color: "#f2f2f2"
                        }
                    }
                    // Hide homepage button
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: hideHomepageButtonSwitch.verticalCenter
                            text: qsTr("Hide homepage button:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.Switch {
                            id: hideHomepageButtonSwitch
                            Accessible.name: qsTr("Hide homepage button")
                            anchors.right: parent.right; anchors.rightMargin: 5
                            //width: settingsStack.comboBoxWidth
                            checked: Settings.getBool("hide_homepage_button")//true
                            radius: 13
                            backgroundCheckedColor: "#605185"
                            onToggled: settingsDialog.save()
                        }
                    }
                    // hide price display
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: priceDisplaySwitch.verticalCenter
                            text: qsTr("Hide price display:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.Switch {
                            id: priceDisplaySwitch
                            Accessible.name: qsTr("Hide price display")
                            anchors.right: parent.right; anchors.rightMargin: 5
                            //width: settingsStack.comboBoxWidth
                            checked: Settings.getBool("hide_price_display")//false
                            radius: 13
                            backgroundCheckedColor: "#605185"
                            onToggled: settingsDialog.save()
                        }
                    }
                    // hide wallet sync bar(s)
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: walletSyncBarSwitch.verticalCenter
                            text: qsTr("Hide wallet sync bar on full:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.Switch {
                            id: walletSyncBarSwitch
                            Accessible.name: qsTr("Hide wallet sync bar on full")
                            anchors.right: parent.right; anchors.rightMargin: 5
                            //width: settingsStack.comboBoxWidth
                            checked: Settings.getBool("hide_wallet_sync_bar_on_full")//false
                            radius: 13
                            backgroundCheckedColor: "#605185"
                            onToggled: settingsDialog.save()
                        }
                    }                                                    
                } // RowLayout2
           } // GroupBox2        
           GroupBox {
               //Layout.row: 2
               Layout.alignment: Qt.AlignHCenter
               Layout.preferredWidth: settingsStack.contentBoxWidth
               title: qsTr("Localization")
                
                background: Rectangle {
                    y: parent.topPadding - parent.bottomPadding
                    width: parent.width
                    height: parent.height - parent.topPadding + parent.bottomPadding
                    color: settingsStack.contentBoxColor
                    border.color: settingsStack.contentBoxBorderColor
                    radius: 2
                }
                label: Label {
                    x: parent.leftPadding
                    width: parent.availableWidth
                    text: parent.title
                    color: parent.background.border.color//"#030380"
                    elide: Text.ElideRight
                }
            ColumnLayout {
                    id: languageColumn
                    width: parent.width; height: childrenRect.height
                    //spacing: 200 // spacing between Row items
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                Label {
                    text: qsTr("Language:")
                    color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                    anchors.verticalCenter: languageBox.verticalCenter
                }

                NeroshopComponents.ComboBox {
                    id: languageBox
                    Accessible.name: qsTr("Language: %1").arg(displayText)
                    anchors.right: parent.right//Layout.alignment: Qt.AlignRight; Layout.rightMargin: 0
                    width: settingsStack.comboBoxWidth
                    currentIndex: model.indexOf(Settings.getString("language"))
                    model: ["English"]
                    onCurrentTextChanged: settingsDialog.save()
                    indicatorWidth: settingsStack.comboBoxButtonWidth
                    indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                    color: "#f2f2f2"
                }
                }
            }                
            } // GroupBox3  
            // Wallet settings
            GroupBox {
                title: qsTr("Wallet")
                //Layout.row: 3
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: settingsStack.contentBoxWidth
                background: Rectangle {
                    y: parent.topPadding - parent.bottomPadding
                    width: parent.width
                    height: parent.height - parent.topPadding + parent.bottomPadding
                    color: settingsStack.contentBoxColor
                    border.color: settingsStack.contentBoxBorderColor
                    radius: 2
                }
                label: Label {
                    x: parent.leftPadding
                    width: parent.availableWidth
                    text: parent.title
                    color: parent.background.border.color//"#030380"
                    elide: Text.ElideRight
                }
                // TODO: balance display (show total balance, show unlocked, show all), decimals (3, 6, 12, etc.)  
                ColumnLayout {
                    id: walletSetColumn
                    width: parent.width; height: childrenRect.height
                    // Seed language
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height                        
                        Text {
                            anchors.verticalCenter: seedLanguageBox.verticalCenter
                            text: qsTr("Seed language:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }

                        NeroshopComponents.ComboBox {
                            id: seedLanguageBox
                            Accessible.name: qsTr("Seed language: %1").arg(displayText)
                            anchors.right: parent.right
                            width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                            model: Wallet.getSeedLanguages()
                            currentIndex: model.indexOf(Settings.getString("monero/wallet/seed_language"))
                            onCurrentTextChanged: settingsDialog.save()
                            color: "#f2f2f2"
                            indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                        }
                    }
                    // Balance display
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height                        
                        Text {
                            anchors.verticalCenter: balanceDisplayBox.verticalCenter
                            text: qsTr("Balance display:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }

                        NeroshopComponents.ComboBox {
                            id: balanceDisplayBox
                            Accessible.name: qsTr("Balance display: %1").arg(displayText)
                            anchors.right: parent.right//; anchors.rightMargin: 0
                            width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                            model: ["All balances", "Locked balance only", "Unlocked balance only"]
                            currentIndex: model.indexOf(Settings.getString("monero/wallet/balance_display"))
                            onCurrentTextChanged: settingsDialog.save()
                            color: "#f2f2f2"
                            indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                        }
                    }
                    // Precision/Decimal places
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: balancePrecisionBox.verticalCenter
                            text: qsTr("Decimals:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }

                        NeroshopComponents.ComboBox {
                            id: balancePrecisionBox
                            Accessible.name: qsTr("Decimals: %1").arg(displayText)
                            anchors.right: parent.right
                            width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                            model: [3, 6, 9, 12]
                            currentIndex: model.indexOf(Settings.getInt("monero/wallet/balance_amount_precision"))
                            onCurrentTextChanged: settingsDialog.save()
                            color: "#f2f2f2"
                            indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                        }
                    }
                    // Currency sign
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: showCurrencySignSwitch.verticalCenter
                            text: qsTr("Show currency code:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.Switch {
                            id: showCurrencySignSwitch
                            Accessible.name: qsTr("Show currency code")
                            anchors.right: parent.right; anchors.rightMargin: 5
                            //width: settingsStack.comboBoxWidth
                            checked: Settings.getBool("monero/wallet/show_currency_sign")//false
                            radius: 13
                            backgroundCheckedColor: "#605185"
                            onToggled: settingsDialog.save()
                        }
                    }                    
                    // Block explorer
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: blockExplorerBox.verticalCenter
                            text: qsTr("Block explorer:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.ComboBox {
                            id: blockExplorerBox
                            Accessible.name: qsTr("Block explorer: %1").arg(displayText)
                            anchors.right: parent.right
                            width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                            model: ["xmrchain.net", "monerohash.com/explorer", "localmonero.co/blocks"]
                            currentIndex: model.indexOf(Settings.getString("monero/wallet/block_explorer"))
                            onCurrentTextChanged: settingsDialog.save()
                            color: "#f2f2f2"
                            indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                        }
                    }
                    // Require password on withdrawal
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: requirePasswordOnWithdrawalSwitch.verticalCenter
                            text: qsTr("Require password on withdrawal:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.Switch {
                            id: requirePasswordOnWithdrawalSwitch
                            Accessible.name: qsTr("Require password on withdrawal")
                            anchors.right: parent.right; anchors.rightMargin: 5
                            //width: settingsStack.comboBoxWidth
                            checked: true // can NEVER be modified!!
                            radius: 13
                            backgroundCheckedColor: "#605185"
                            onToggled: settingsDialog.save()
                            enabled: false // cannot be turned off unless done manually
                        }
                    }
                }
            } // Balance GroupBox
            // Hide or Show price display
            // TODO: Privacy tab: Tor, I2P settings
            // TODO: Paths selection
            // TODO: Lock on inactivity
            // Catalog settings
            GroupBox {
                title: qsTr("Catalog")
                //Layout.row: 3
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: settingsStack.contentBoxWidth
                background: Rectangle {
                    y: parent.topPadding - parent.bottomPadding
                    width: parent.width
                    height: parent.height - parent.topPadding + parent.bottomPadding
                    color: settingsStack.contentBoxColor
                    border.color: settingsStack.contentBoxBorderColor
                    radius: 2
                }
                label: Label {
                    x: parent.leftPadding
                    width: parent.availableWidth
                    text: parent.title
                    color: parent.background.border.color//"#030380"
                    elide: Text.ElideRight
                }
                // TODO: catalog display (show xmr price, show fiat price, show all)
                ColumnLayout {
                    id: catalogSetColumn
                    width: parent.width; height: childrenRect.height
                    // Catalog view display
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: viewBox.verticalCenter
                            text: qsTr("Display:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.ComboBox {
                            id: viewBox
                            Accessible.name: qsTr("Display: %1").arg(displayText)
                            anchors.right: parent.right
                            width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                            model: ["Grid view", "List view"]
                            currentIndex: model.indexOf(Settings.getString("catalog/catalog_view"))
                            onCurrentTextChanged: settingsDialog.save()
                            color: "#f2f2f2"
                            indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                        }
                    }                    
                    // Product details
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: hideProductDetailsSwitch.verticalCenter
                            text: qsTr("Hide product details:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.Switch {
                            id: hideProductDetailsSwitch
                            Accessible.name: qsTr("Hide product details")
                            anchors.right: parent.right; anchors.rightMargin: 5
                            //width: settingsStack.comboBoxWidth
                            checked: Settings.getBool("catalog/hide_product_details")//false
                            radius: 13
                            backgroundCheckedColor: "#605185"
                            onToggled: settingsDialog.save()
                        }
                    }
                    // Catalog price display
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        Text {
                            anchors.verticalCenter: priceDisplayBox.verticalCenter
                            text: qsTr("Price display:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.ComboBox {
                            id: priceDisplayBox
                            Accessible.name: qsTr("Price display: %1").arg(displayText)
                            anchors.right: parent.right
                            width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                            model: ["All prices", "Fiat price only", "Monero price only"]
                            currentIndex: model.indexOf(Settings.getString("catalog/price_display"))
                            onCurrentTextChanged: settingsDialog.save()
                            color: "#f2f2f2"
                            indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                        }
                    }                    
                    // Grid product details aligned center
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        visible: false // hide this option as it is not necessary
                        Text {
                            anchors.verticalCenter: gridDetailsAlignCenterSwitch.verticalCenter
                            text: qsTr("Align product details at center (Grid):")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.Switch {
                            id: gridDetailsAlignCenterSwitch
                            Accessible.name: qsTr("Align product details at center (Grid)")
                            anchors.right: parent.right; anchors.rightMargin: 5
                            //width: settingsStack.comboBoxWidth
                            checked: Settings.getBool("catalog/grid_details_align_center")//false
                            radius: 13
                            backgroundCheckedColor: "#605185"
                            onToggled: settingsDialog.save()
                        }
                    }
                    // Show/Hide NSFW products
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        visible: true
                        Text {
                            anchors.verticalCenter: hideNsfwProductsSwitch.verticalCenter
                            text: qsTr("Hide NSFW products:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.Switch {
                            id: hideNsfwProductsSwitch
                            Accessible.name: qsTr("Hide NSFW products")
                            anchors.right: parent.right; anchors.rightMargin: 5
                            checked: Settings.getBool("catalog/hide_nsfw_products")
                            radius: 13
                            backgroundCheckedColor: "#605185"
                            onToggled: settingsDialog.save()
                        }
                    }
                    // Show/Hide illicit products
                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: childrenRect.height
                        visible: true
                        Text {
                            anchors.verticalCenter: hideIllicitProductsSwitch.verticalCenter
                            text: qsTr("Hide illicit products:")
                            color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                        }
                        
                        NeroshopComponents.Switch {
                            id: hideIllicitProductsSwitch
                            Accessible.name: qsTr("Hide illicit products")
                            anchors.right: parent.right; anchors.rightMargin: 5
                            //width: settingsStack.comboBoxWidth
                            checked: Settings.getBool("catalog/hide_illegal_products")//true // ALWAYS hide illicit products by default!!
                            radius: 13
                            backgroundCheckedColor: "#605185"
                            onToggled: settingsDialog.save()
                            enabled: false // cannot be turned off unless done manually
                        }
                    }
                }
            }            
            
        } // generalSettings ColumnLayout
        
        // Network settings
            ColumnLayout {
                id: networkSettings
                Layout.minimumWidth: parent.width - 10 // 10 is the scrollView's right margin
                Layout.minimumHeight: 555 // Leave room for the remote login fields
                //rowSpacing:  // The default value is 5 but we'll set this later

                    
                    RowLayout {
                        //Layout.row: 0
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: 500
                        //spacing: 5
                        property string checkedColor: NeroshopComponents.Style.moneroOrangeColor////"#0069d9"
                                        
                        ButtonGroup { 
                            id: nodeTypeGroup 
                            onClicked: { 
                                nodeTypeStackLayout.currentIndex = button.stackLayoutIndex
                                settingsDialog.save()
                            }
                        }
                        
                        Rectangle {
                            color: (remoteNodeButton.checked) ? parent.checkedColor : "#ffffff"//"transparent"
                            border.color: (remoteNodeButton.checked) ? parent.checkedColor : "#989999"
                            border.width: (remoteNodeButton.checked) ? 0 : 2
                            radius: 3
                            Layout.preferredWidth: 250
                            Layout.preferredHeight: 50//Layout.fillHeight: true
                            
                        MouseArea {
                            anchors.fill: parent
                            ////cursorShape: Qt.PointingHandCursor
                            onClicked: { 
                                remoteNodeButton.checked = true 
                                nodeTypeStackLayout.currentIndex = remoteNodeButton.stackLayoutIndex
                                settingsDialog.save()
                            }
                        }

                        NeroshopComponents.RadioButton {
                            id: remoteNodeButton
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.verticalCenter: parent.verticalCenter
                            checked: (Settings.getInt("monero/daemon/node_type") == remoteNodeButton.stackLayoutIndex)//true
                            ButtonGroup.group: nodeTypeGroup
                            text: qsTr("Remote node")//FontAwesome.cloud
                            color: checked ? parent.parent.checkedColor : "#d9dada"
                            borderColor: checked ? "#ffffff" : "#d9dada"
                            textColor: checked ? "#ffffff" : "#989999"
                            textObject.font.bold: true
                            ////innercolor: borderColor
                            property int stackLayoutIndex: 0
                            //font.family: FontAwesome.fontFamily
                            //font.pointSize: 15                       
                        }
                        
                        }

                        Rectangle {
                            color: (localNodeButton.checked) ? parent.checkedColor : "#ffffff"//"transparent"
                            border.color: (localNodeButton.checked) ? parent.checkedColor : "#989999"
                            border.width: (localNodeButton.checked) ? 0 : 2
                            radius: 3
                            Layout.preferredWidth: 250 - parent.spacing
                            Layout.preferredHeight: 50//Layout.fillHeight: true
                            
                        MouseArea {
                            anchors.fill: parent
                            ////cursorShape: Qt.PointingHandCursor
                            onClicked: { 
                                localNodeButton.checked = true 
                                nodeTypeStackLayout.currentIndex = localNodeButton.stackLayoutIndex
                                settingsDialog.save()
                            }
                        }
                        
                        NeroshopComponents.RadioButton {
                            id: localNodeButton
                            anchors.horizontalCenter: parent.horizontalCenter
                            anchors.verticalCenter: parent.verticalCenter
                            checked: (Settings.getInt("monero/daemon/node_type") == localNodeButton.stackLayoutIndex)//false
                            ButtonGroup.group: nodeTypeGroup
                            text: qsTr("Local node")//FontAwesome.house
                            color: checked ? parent.parent.checkedColor : "#d9dada"
                            borderColor: checked ? "#ffffff" : "#d9dada"
                            textColor: checked ? "#ffffff" : "#989999"
                            textObject.font.bold: true
                            ////innercolor: borderColor
                            property int stackLayoutIndex: 1                 
                        }        
                        }                                        
                    }               
                //} // GroupBox or Frame                         
                
                StackLayout {
                    id: nodeTypeStackLayout
                    //Layout.row: 1
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: Settings.getInt("monero/daemon/node_type")
                    
Item {
    Layout.preferredWidth: remoteNodeColumn.childrenRect.width
    Layout.preferredHeight: remoteNodeColumn.childrenRect.height
    ColumnLayout {
        id: remoteNodeColumn
        anchors.horizontalCenter: parent.horizontalCenter//anchors.fill: parent
        spacing: 5
            Frame {
                    Layout.alignment: Qt.AlignHCenter | Qt.AlignTop
                    Layout.preferredWidth: 500
                    Layout.preferredHeight: 300//200//Layout.fillHeight: true
                    background: Rectangle {
                        radius: 3
                        color: "transparent"
                        border.color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#7d7d97" : "#a8a8a8") : "#989999"
                        //border.width: 1
                    }

                NeroshopComponents.NodeList {
                    id: moneroRemoteNodeList
                    // Let the selection handler finish saving the address first.
                    onSelectedNodeChanged: if (selectedNode) Qt.callLater(settingsDialog.resumeRemoteSync)
                    anchors.fill: parent
                }
            }
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter | Qt.AlignTop
                    width: 500
                    // Default row spacing is 5 so 3 items=2 spaces=width is reduced by 10
                    
                    TextField {
                        id: moneroNodeIPField
                        Accessible.name: qsTr("Custom node IP address")
                        Layout.preferredWidth: 315
                        Layout.preferredHeight: 50
                        placeholderText: qsTr("Custom node IP address"); placeholderTextColor: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        selectByMouse: true
                
                        background: Rectangle { 
                            color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#4b4751" : "#4c4c4c") : "#ffffff"
                            border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                            radius: 3
                        }
                    }
                
                    TextField {
                        id: moneroNodePortField
                        Accessible.name: qsTr("Custom node port")
                        Layout.preferredWidth: 125
                        Layout.preferredHeight: 50
                        placeholderText: Wallet.getNetworkPort()
                        placeholderTextColor: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        selectByMouse: true
                
                        background: Rectangle { 
                            color: moneroNodeIPField.background.color
                            border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                            radius: 3
                        }     
                    }
                    
                    Button {
                        id: addMoneroNodeButton
                        Accessible.name: qsTr("Add node")
                        Layout.preferredWidth: 50
                        Layout.preferredHeight: 50
                        Layout.fillWidth: true
                        text: qsTr("+")
                        background: Rectangle {
                            color: parent.hovered ? "#698b22" : "#506a1a"
                            radius: 5
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#ffffff"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: {
                            const address = settingsDialog.nodeAddress(moneroNodeIPField.text, moneroNodePortField.text)
                            if (!address) {
                                messageBox.text = qsTr("Enter a valid node address and port without a login.")
                                messageBox.open()
                                return
                            }
                            const list = moneroRemoteNodeList
                            settingsDialog.lastSelectedNode = address
                            if (list.customNodes.indexOf(address) < 0)
                                list.customNodes = list.customNodes.concat([address])
                            list.restoreSelection()
                            settingsDialog.save()
                            settingsDialog.clearCustomNode()
                        }
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse.accepted = false
                            cursorShape: Qt.PointingHandCursor
                        }
                    }
                }
                
                RowLayout {
                    id: remoteLogin
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 500
                    property string node: moneroNodeIPField.text.length > 0
                        ? settingsDialog.nodeAddress(moneroNodeIPField.text, moneroNodePortField.text)
                        : settingsDialog.nodeAddress(moneroRemoteNodeList.selectedNode, "")
                    property string loginNode: ""
                    onNodeChanged: {
                        // A directory update can temporarily hide the saved row.
                        const key = settingsDialog.nodeKey(node || (!moneroNodeIPField.text ? settingsDialog.lastSelectedNode : ""))
                        if (key && key === settingsDialog.nodeKey(loginNode)) return
                        loginNode = ""
                        if (remoteUsername) remoteUsername.clear()
                        if (remotePassword) remotePassword.clear()
                    }
                    TextField {
                        id: remoteUsername
                        Layout.fillWidth: true
                        placeholderText: qsTr("Remote username (optional)")
                        Accessible.name: placeholderText
                        inputMethodHints: Qt.ImhSensitiveData
                        enabled: remoteLogin.node.length > 0
                        onTextEdited: remoteLogin.loginNode = remoteLogin.node
                    }
                    TextField {
                        id: remotePassword
                        Layout.fillWidth: true
                        placeholderText: qsTr("Remote password")
                        Accessible.name: placeholderText
                        echoMode: TextInput.Password
                        inputMethodHints: Qt.ImhSensitiveData
                        enabled: remoteLogin.node.length > 0
                        onTextEdited: remoteLogin.loginNode = remoteLogin.node
                    }
                }

                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 500
                    
                    Button {
                        id: remoteNodeConnectButton
                        Layout.preferredWidth: parent.width////contentItem.contentWidth + 30
                        Layout.preferredHeight: contentItem.contentHeight + 30
                        text: qsTr("Connect")
                        enabled: Wallet.opened
                        background: Rectangle {
                            color: !remoteNodeConnectButton.enabled ? NeroshopComponents.Style.disabledColor : NeroshopComponents.Style.moneroOrangeColor
                            radius: 3//6
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#ffffff"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: {
                            if(!remoteNodeConnectButton.enabled) return;
                            if(!Wallet.isOpened()) {messageBox.text="Wallet must be opened first before connecting to a node";messageBox.open();return;}
                            settingsDialog.connectRemoteNode(false)
                        }
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse.accepted = false
                            cursorShape: Qt.PointingHandCursor
                        }
                    }
                }                
                
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 500

                    Label {
                        Layout.alignment: Qt.AlignLeft
                        Layout.leftMargin: 0
                        text: qsTr("Automatically sync to daemon on login")
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        font.bold: true
                    }
                                        
                    NeroshopComponents.Switch {
                        id: autoNodeSyncSwitch
                        Accessible.name: qsTr("Automatically sync to daemon on login")
                        Layout.alignment: Qt.AlignRight
                        Layout.rightMargin: 5
                        checked: Settings.getBool("monero/daemon/auto_sync")//true
                        radius: 13
                        backgroundCheckedColor: NeroshopComponents.Style.moneroOrangeColor
                        onToggled: settingsDialog.save()
                    }                
                }                            
    }
} // Item 0                    
                    
                    Item {
                        Layout.preferredWidth: localNodeColumn.childrenRect.width
                        Layout.preferredHeight: localNodeColumn.childrenRect.height
            ColumnLayout {
                id: localNodeColumn
                anchors.horizontalCenter: parent.horizontalCenter////anchors.fill: parent//Layout.fillWidth: true
                spacing: 5
                
                TextField {
                    id: monerodPathField
                    Accessible.name: qsTr("Path to monerod")
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 500//Layout.fillWidth: true
                    Layout.preferredHeight: 50
                    placeholderText: qsTr((isWindows) ? "monerod.exe" : "monerod"); placeholderTextColor: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                    color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                    selectByMouse: true
                    text: Settings.getString("monero/daemon/executable")////moneroDaemonFileDialog.file
                
                    background: Rectangle { 
                        color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#4b4751" : "#4c4c4c") : "#ffffff"
                        border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                        radius: 3
                    }       
                    // 
                    rightPadding: 15 + moneroDaemonFileSelectionButton.width
                    // 
                    Button {
                        id: moneroDaemonFileSelectionButton
                        Accessible.name: qsTr("Choose monerod file")
                        text: FontAwesome.ellipsis
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        implicitWidth: 32; implicitHeight: 24
                        hoverEnabled: true
                        onClicked: moneroDaemonFileDialog.open()
                        background: Rectangle {
                            color: "#808080"
                            radius: 5
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#ffffff"
                            verticalAlignment: Text.AlignVCenter
                            horizontalAlignment: Text.AlignHCenter
                            font.bold: true
                            font.family: FontAwesome.fontFamily
                        }
                    }                                 
                }
                
                TextField {
                    id: moneroDataDirField
                    Accessible.name: qsTr("Monero data directory") + (text ? ": " + text : "")
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 500
                    Layout.preferredHeight: 50
                    property string defaultMoneroDataDirFolder: (isWindows) ? StandardPaths.writableLocation(StandardPaths.AppDataLocation) + "/bitmonero" : StandardPaths.writableLocation(StandardPaths.HomeLocation) + "/.bitmonero" // C:/ProgramData/bitmonero (Windows) or ~/.bitmonero (Linux and Mac OS X)
                    placeholderText: qsTr(Backend.urlToLocalFile(defaultMoneroDataDirFolder)); placeholderTextColor: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                    color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                    selectByMouse: true
                    readOnly: true
                    text: Settings.getString("monero/daemon/data_dir")
                    
                    background: Rectangle { 
                        color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#4b4751" : "#4c4c4c") : "#ffffff"
                        border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                        radius: 3
                    }      
                    rightPadding: 15 + moneroDataDirFolderSelectionButton.width
                    Button {
                        id: moneroDataDirFolderSelectionButton
                        Accessible.name: qsTr("Choose data directory")
                        text: FontAwesome.ellipsis
                        anchors.right: parent.right
                        anchors.rightMargin: 10
                        anchors.verticalCenter: parent.verticalCenter
                        implicitWidth: 32; implicitHeight: 24
                        hoverEnabled: true
                        onClicked: moneroDataDirFolderDialog.open()
                        background: Rectangle {
                            color: "#808080"
                            radius: 5
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#ffffff"
                            verticalAlignment: Text.AlignVCenter
                            horizontalAlignment: Text.AlignHCenter
                            font.bold: true
                            font.family: FontAwesome.fontFamily
                        }
                    }                                  
                }

                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    
                    TextField {
                        id: moneroDaemonIPField
                        Accessible.name: qsTr("Daemon IP address")
                        Layout.preferredWidth: (moneroDaemonPortField.width * 3) - parent.spacing // Default row spacing is 5 so the width is reduced by 5
                        Layout.preferredHeight: 50
                        placeholderText: qsTr((confirmExternalBindSwitch.checked) ? "0.0.0.0" : "localhost"); placeholderTextColor: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        selectByMouse: true
                        readOnly: localNodeButton.checked
                
                        background: Rectangle { 
                            color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#4b4751" : "#4c4c4c") : "#ffffff"
                            border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                            radius: 3
                        }               
                    }
                
                    TextField {
                        id: moneroDaemonPortField
                        Accessible.name: qsTr("Daemon port")
                        Layout.preferredWidth: (500 / 4)
                        Layout.preferredHeight: 50
                        placeholderText: Wallet.getNetworkPort()
                        placeholderTextColor: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        selectByMouse: true
                        readOnly: localNodeButton.checked
                
                        background: Rectangle { 
                            color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#4b4751" : "#4c4c4c") : "#ffffff"
                            border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                            radius: 3
                        }     
                    }          
                }          
                        
                // Full node mainainers can require a login in order for others to connect to their daemon
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    
                    TextField {
                        id: moneroDaemonRpcLoginUser
                        Accessible.name: qsTr("Daemon Username (optional)")
                        Layout.preferredWidth: (500 / 2) - parent.spacing // Default row spacing is 5 so the width is reduced by 5
                        Layout.preferredHeight: 50
                        placeholderText: qsTr("Daemon Username (optional)"); placeholderTextColor: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        selectByMouse: true
                
                        background: Rectangle { 
                            color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#4b4751" : "#4c4c4c") : "#ffffff"
                            border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                            radius: 3
                        }               
                    }
                
                    TextField {
                        id: moneroDaemonRpcLoginPwd
                        Accessible.name: qsTr("Daemon Password")
                        Layout.preferredWidth: (500 / 2)
                        Layout.preferredHeight: 50
                        placeholderText: qsTr("Daemon Password"); placeholderTextColor: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        selectByMouse: true
                        echoMode: TextInput.PasswordEchoOnEdit
                        inputMethodHints: Qt.ImhSensitiveData
                
                        background: Rectangle { 
                            color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#4b4751" : "#4c4c4c") : "#ffffff"
                            border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                            radius: 3
                        }     
                    }          
                }
                
                /*TextField {
                        id: moneroDaemonOptFlags
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: 500 // Default row spacing is 5 so the width is reduced by 5
                        Layout.preferredHeight: 50
                        placeholderText: qsTr("Daemon flags (optional)"); placeholderTextColor: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        selectByMouse: true
                
                        background: Rectangle { 
                            color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#4b4751" : "#4c4c4c") : "#ffffff"
                            border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                            radius: 3
                        }               
                    }*/                              
                        
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 500
                    
                    Label {
                        Layout.alignment: Qt.AlignLeft
                        Layout.leftMargin: 0
                        text: qsTr("Confirm external bind")
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        font.bold: true
                    }
                    
                    NeroshopComponents.Switch {
                        id: confirmExternalBindSwitch
                        Accessible.name: qsTr("Confirm external bind")
                        Layout.alignment: Qt.AlignRight
                        Layout.rightMargin: 5
                        checked: Settings.getBool("monero/daemon/confirm_external_bind");//false
                        radius: 13
                        backgroundCheckedColor: NeroshopComponents.Style.moneroOrangeColor
                        onToggled: settingsDialog.save()
                    }
                }
                
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 500

                    Label {
                        Layout.alignment: Qt.AlignLeft
                        Layout.leftMargin: 0
                        text: qsTr("Restricted RPC")
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        font.bold: true
                    }
                                        
                    NeroshopComponents.Switch {
                        id: restrictedRpcSwitch
                        Accessible.name: qsTr("Restricted RPC")
                        Layout.alignment: Qt.AlignRight
                        Layout.rightMargin: 5
                        checked: Settings.getBool("monero/daemon/restricted_rpc");//true
                        radius: 13
                        backgroundCheckedColor: NeroshopComponents.Style.moneroOrangeColor
                        onToggled: settingsDialog.save()
                    }                
                }
                // manage daemon buttons: stop daemon, start daemon, etc.
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 500
                    
                    Button {
                        Layout.preferredWidth: 250 - parent.spacing////parent.width////contentItem.contentWidth + 30
                        Layout.preferredHeight: contentItem.contentHeight + 30
                        text: qsTr("Launch")////("Launch and connect")
                        background: Rectangle {
                            color: NeroshopComponents.Style.moneroOrangeColor
                            radius: 3
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#ffffff"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: {
                            if(Backend.isWalletDaemonRunning()) { messageBox.text = "monerod is already running in the background"; messageBox.open(); return; }
                            if(monerodPathField.text.length < 1) {messageBox.text="monerod not found. Please set the path to monerod or use a remote node instead";messageBox.open();return;}
                            Wallet.daemonExecute(monerodPathField.text, confirmExternalBindSwitch.checked, restrictedRpcSwitch.checked, settingsDialog.moneroDataDir,
                                Wallet.getNetworkTypeString(), 0); // 0 = placeholder restore_height
                           // Connect to local node
                           /*if(!Wallet.isOpened()) return; // no need for this if we are only launching the monerod executable
                           Wallet.daemonConnect()//(moneroDaemonRpcLoginUser.text, moneroDaemonRpcLoginPwd.text)*/
                        }
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse.accepted = false
                            cursorShape: Qt.PointingHandCursor
                        }
                    }
                    
                    Button {
                        id: localNodeConnectButton
                        Layout.preferredWidth: 250////contentItem.contentWidth + 30
                        Layout.preferredHeight: contentItem.contentHeight + 30
                        text: qsTr("Connect")
                        enabled: Wallet.opened
                        background: Rectangle {
                            color: !localNodeConnectButton.enabled ? NeroshopComponents.Style.disabledColor : NeroshopComponents.Style.moneroOrangeColor
                            radius: 3
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#ffffff"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: {
                            if (!localNodeConnectButton.enabled || !Wallet.opened) return
                            settingsDialog.manualConnection = true
                            Wallet.daemonConnect(settingsDialog.moneroDaemonUsername, settingsDialog.moneroDaemonPassword)
                        }
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse.accepted = false
                            cursorShape: Qt.PointingHandCursor
                        }
                    }                    
                }
                
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 500

                    Label {
                        Layout.alignment: Qt.AlignLeft
                        Layout.leftMargin: 0
                        text: qsTr("Automatically sync to daemon on login")
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        font.bold: true
                    }
                                        
                    NeroshopComponents.Switch {
                        id: autoDaemonSyncSwitch
                        Accessible.name: qsTr("Automatically sync to daemon on login")
                        Layout.alignment: Qt.AlignRight
                        Layout.rightMargin: 5
                        checked: Settings.getBool("monero/daemon/auto_sync")//true
                        radius: 13
                        backgroundCheckedColor: NeroshopComponents.Style.moneroOrangeColor
                        onToggled: settingsDialog.save()
                    }                
                }
                                   
                } // ColumnLayout
    FileDialog {
        id: moneroDaemonFileDialog
        fileMode: FileDialog.OpenFile
        currentFile: monerodPathField.text // currentFile is deprecated since Qt 6.3. Use selectedFile instead
        folder: (isWindows) ? StandardPaths.writableLocation(StandardPaths.DocumentsLocation) + "/neroshop" : StandardPaths.writableLocation(StandardPaths.HomeLocation) + "/neroshop"
        nameFilters: ["Executable files (*.exe *.AppImage *)"]
        onAccepted: {
            monerodPathField.text = Backend.urlToLocalFile(moneroDaemonFileDialog.file)
            settingsDialog.monerodPath = Backend.urlToLocalFile(moneroDaemonFileDialog.file)
            settingsDialog.save()
        }
    }   
    
    FolderDialog {
        id: moneroDataDirFolderDialog
        currentFolder: moneroDataDirField.text
        onAccepted: {
            moneroDataDirField.text = Backend.urlToLocalFile(moneroDataDirFolderDialog.folder)
            settingsDialog.moneroDataDir = Backend.urlToLocalFile(moneroDataDirFolderDialog.folder)
            settingsDialog.save()
        }
    }                
                } // Item 1
                } // StackLayout (node)
                // DHT section of network settings
                Column {     
                    Layout.alignment: Qt.AlignHCenter | Qt.AlignTop
                    Layout.preferredWidth: 500//Layout.fillWidth: true
                    Layout.preferredHeight: childrenRect.height
                    spacing: 5
                    Column {
                        width: parent.width
                        spacing: 3
                        Text {
                            text: (networkMonitor.networkStatus == null) ? "My address" : qsTr("My %1 address").arg((networkMonitor.networkStatus.hasOwnProperty("network_type") ? networkMonitor.networkStatus.network_type : ""))
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                            font.bold: true
                        }
                        TextField {
                            Accessible.name: qsTr("This node's address") + (text ? ": " + text : "")
                            width: parent.width
                            text: qsTr((networkMonitor.networkStatus == null) ? "" : (networkMonitor.networkStatus.hasOwnProperty("host") ? networkMonitor.fullAddress : ""))
                            font.pointSize: 10
                            color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                            selectByMouse: true
                            readOnly: true
                            background: Rectangle { 
                                color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#4b4751" : "#4c4c4c") : "#ffffff"
                                border.color: (NeroshopComponents.Style.darkTheme) ? "#a9a9a9" : "#696969"
                                radius: 3
                            }
                        }
                    }
                    Frame {
                        width: 500
                        height: 300//200
                        background: Rectangle {
                            radius: 3
                            color: "transparent"
                            border.color: (NeroshopComponents.Style.darkTheme) ? (NeroshopComponents.Style.themeName == "PurpleDust" ? "#7d7d97" : "#a8a8a8") : "#989999"
                            //border.width: 1
                        }

                        NeroshopComponents.PeerList {
                            id: peerList
                            anchors.fill: parent
                            currentIndex: 0
                        }
                    }
                    Text {
                        id: hashTableSizeText
                        text: qsTr("Hash table size: %1").arg(hashTableSizeText.value)
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        font.bold: true
                        property int value: (networkMonitor.networkStatus == null) ? -1 : (networkMonitor.networkStatus.hasOwnProperty("data_count") ? networkMonitor.networkStatus.data_count : -1)
                    }
                    Text {
                        text: qsTr("Estimated RAM usage: %1 bytes").arg((networkMonitor.networkStatus == null) ? "-1" : (networkMonitor.networkStatus.hasOwnProperty("data_ram_usage") ? networkMonitor.networkStatus.data_ram_usage : "-1"))
                        color: (NeroshopComponents.Style.darkTheme) ? "#ffffff" : "#000000"
                        font.bold: true
                    }
                    //ProgressBar???
                    Button {
                        width: parent.width
                        text: qsTr("Clear hash table")
                        enabled: (Number(hashTableSizeText.value) > 0)
                        hoverEnabled: true
                        background: Rectangle {
                            color: !parent.enabled ? "#808080" : "#b22222"
                            radius: 5
                        }
                        contentItem: Text {
                            text: parent.text
                            color: "#ffffff"
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        onClicked: {
                            Backend.clearHashTable()
                        }
                        
                        MouseArea {
                            anchors.fill: parent
                            onPressed: mouse.accepted = false
                            cursorShape: Qt.PointingHandCursor
                        }
                    }
                }
            } // networkSettings
            
            // Privacy settings
            ColumnLayout {
                id: privacySettings
                Layout.preferredWidth: parent.width
                spacing: 30
                
                GroupBox {
                    id: proxyGroupBox
                    title: qsTr("Proxy")
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: settingsStack.contentBoxWidth
                    background: Rectangle {
                        y: parent.topPadding - parent.bottomPadding
                        width: parent.width
                        height: parent.height - parent.topPadding + parent.bottomPadding
                        color: settingsStack.contentBoxColor
                        border.color: settingsStack.contentBoxBorderColor
                        radius: 2
                    }
                    
                    label: Row { // GroupBox label prop must be an Item that visualizes title prop
                        x: parent.leftPadding
                        width: parent.availableWidth
                        spacing: 10
                        Label {
                            text: proxyGroupBox.title
                            color: proxyGroupBox.background.border.color
                            elide: Text.ElideRight
                        }
                        Text {
                            text: qsTr(FontAwesome.questionCircle)
                            color: "#708090"
                            font.bold: true
                            font.family: FontAwesome.fontFamily
                            anchors.verticalCenter: parent.children[0].verticalCenter
                            property bool hovered: false
                            NeroshopComponents.Hint {
                                x: parent.width + 10; y: ((parent.height - height) / 2)
                                visible: parent.hovered
                                width: 400 + 20; height: contentHeight + 20
                                text: qsTr("Route network requests made to\n price aggregators, exchanges, and dicebear\n via clearnet, Tor, or i2p")
                                pointer.visible: false
                            }
                            MouseArea { 
                                anchors.fill: parent
                                hoverEnabled: true
                                onEntered: parent.hovered = true
                                onExited: parent.hovered = false
                            }
                        }
                    }
                    // Proxy settings content
                    ColumnLayout {
                        id: proxySetColumn
                        width: parent.width; height: parent.height//childrenRect.height
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: childrenRect.height
                            Text {
                                anchors.verticalCenter: proxyBox.verticalCenter
                                text: qsTr("Proxy:")
                                color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                            }

                            NeroshopComponents.ComboBox {
                                id: proxyBox
                                Accessible.name: qsTr("Proxy: %1").arg(displayText)
                                anchors.right: parent.right
                                width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                                model: ["None", "Tor"]
                                currentIndex: model.indexOf("None")//model.indexOf(Settings.getString("proxy/type"))
                                Component.onCompleted: {
                                    // Wait and see if external tor is ready to be used
                                    ProxyManager.waitTorDaemon()
                                }
                                Connections {
                                    target: ProxyManager

                                    function onTorProgressChanged(percent) {
                                        //console.log(percent)
                                    }

                                    function onTorReady() {
                                        ProxyManager.useTorProxy();
                                        proxyBox.currentIndex = proxyBox.model.indexOf("Tor")
                                        toast.showNotification("Tor is ready")
                                    }
                                }
                                onActivated: {
                                    if(currentText == "None") {
                                        ProxyManager.stopTorDaemon()
                                        ProxyManager.useDefaultProxy()

                                        if(!ProxyManager.isTorEnabled()) {
                                            toast.showNotification("Tor disabled")
                                        }
                                    }
                                    if(currentText == "Tor") {
                                        if(ProxyManager.isTorReady()) { // daemon tor instance
                                            ProxyManager.useTorProxy()
                                        } else {
                                            //ProxyManager.startTorDaemon() // calls useTorProxy()
                                            // This mode assumes internal tor process controlled by the GUI itself
                                        }

                                        if(ProxyManager.isTorEnabled()) {
                                            toast.showNotification("Tor enabled")
                                        }
                                    }
                                }
                                onCurrentTextChanged: settingsDialog.save()
                                color: "#f2f2f2"
                                indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            }
                        }
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: childrenRect.height
                            visible: (proxyBox.currentText == "Tor" && !ProxyManager.externalProcess)
                            ScrollView {
                                id: processOutputScroller
                                width: parent.width; height: 125//250
                                ScrollBar.vertical.policy: ScrollBar.AlwaysOn
                                // TODO: Scroll to the bottom when new text is added
                                clip: true
                                TextArea {
                                    id: processOutputArea
                                    Accessible.name: qsTr("Tor output")
                                    text: ProxyManager.torOutput
                                    wrapMode: Text.Wrap
                                    selectByMouse: true
                                    readOnly: true
                                    color: "#000000"
                                    onTextChanged: {}
                            
                                    background: Rectangle {
                                        color: "#ffffff"
                                        border.color: "#404040"
                                        border.width: parent.activeFocus ? 2 : 1
                                        radius: 3
                                    }
                                }
                            }
                        }
                    }
                }
                
                GroupBox {
                    title: qsTr("Data expiration")
                    //Layout.row: 3
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: settingsStack.contentBoxWidth
                    background: Rectangle {
                        y: parent.topPadding - parent.bottomPadding
                        width: parent.width
                        height: parent.height - parent.topPadding + parent.bottomPadding
                        color: settingsStack.contentBoxColor
                        border.color: settingsStack.contentBoxBorderColor
                        radius: 2
                    }
                    
                    label: Label {
                        x: parent.leftPadding
                        width: parent.availableWidth
                        text: parent.title
                        color: parent.background.border.color//"#030380"
                        elide: Text.ElideRight
                    }
                    // Privacy settings content
                    ColumnLayout {
                        id: dataExpSetColumn
                        width: parent.width; height: childrenRect.height
                        // User account data expiration
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: childrenRect.height
                            visible: false
                            Text {
                                anchors.verticalCenter: userExpBox.verticalCenter
                                text: qsTr("User accounts:")
                                color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                            }

                            NeroshopComponents.ComboBox {
                                id: userExpBox
                                anchors.right: parent.right//; anchors.rightMargin: 0
                                width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                                model: ["Never"]
                                currentIndex: 0
                                onCurrentTextChanged: settingsDialog.save()
                                color: "#f2f2f2"
                                indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            }
                        }
                        // Listing expiration
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: childrenRect.height                        
                            Text {
                                anchors.verticalCenter: listingExpBox.verticalCenter
                                text: qsTr("Listings:")
                                color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                            }

                            NeroshopComponents.ComboBox {
                                id: listingExpBox
                                Accessible.name: qsTr("Listings expiration: %1").arg(displayText)
                                anchors.right: parent.right
                                width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                                model: ["Never", "30 days", "3 months", "6 months", 
                                    "1 year", "2 years", "3 years", "4 years", "5 years"]
                                currentIndex: model.indexOf(Settings.getString("data_expiration/listing"))
                                onCurrentTextChanged: settingsDialog.save()
                                color: "#f2f2f2"
                                indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            }
                        }
                        // Product rating expiration
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: childrenRect.height                        
                            Text {
                                anchors.verticalCenter: productRatingExpBox.verticalCenter
                                text: qsTr("Product ratings:")
                                color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                            }

                            NeroshopComponents.ComboBox {
                                id: productRatingExpBox
                                Accessible.name: qsTr("Product ratings expiration: %1").arg(displayText)
                                anchors.right: parent.right
                                width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                                model: ["Never", "2 years", "3 years", "4 years", "5 years"]
                                currentIndex: model.indexOf(Settings.getString("data_expiration/product_rating"))
                                onCurrentTextChanged: settingsDialog.save()
                                color: "#f2f2f2"
                                indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            }
                        }
                        // Seller rating expiration
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: childrenRect.height
                            visible: false
                            Text {
                                anchors.verticalCenter: sellerRatingExpBox.verticalCenter
                                text: qsTr("Seller ratings:")
                                color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                            }

                            NeroshopComponents.ComboBox {
                                id: sellerRatingExpBox
                                anchors.right: parent.right
                                width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                                model: ["Never"]
                                currentIndex: model.indexOf(Settings.getString("data_expiration/seller_rating"))
                                onCurrentTextChanged: settingsDialog.save()
                                color: "#f2f2f2"
                                indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            }
                        }
                        // Order history expiration
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: childrenRect.height                        
                            Text {
                                anchors.verticalCenter: orderExpBox.verticalCenter
                                text: qsTr("Orders:")
                                color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                            }

                            NeroshopComponents.ComboBox {
                                id: orderExpBox
                                Accessible.name: qsTr("Orders expiration: %1").arg(displayText)
                                anchors.right: parent.right
                                width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                                model: ["2 years", "3 years", "4 years", "5 years"]
                                    //"Until Transaction Completion", "Until Dispute Resolution"]
                                currentIndex: model.indexOf(Settings.getString("data_expiration/order"))
                                onCurrentTextChanged: settingsDialog.save()
                                color: "#f2f2f2"
                                indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            }
                        }
                        // Message expiration
                        Item {
                            Layout.fillWidth: true
                            Layout.preferredHeight: childrenRect.height                        
                            Text {
                                anchors.verticalCenter: messageExpBox.verticalCenter
                                text: qsTr("Messages:")
                                color: NeroshopComponents.Style.darkTheme ? "#ffffff" : "#000000"
                            }

                            NeroshopComponents.ComboBox {
                                id: messageExpBox
                                Accessible.name: qsTr("Messages expiration: %1").arg(displayText)
                                anchors.right: parent.right
                                width: settingsStack.comboBoxWidth; indicatorWidth: settingsStack.comboBoxButtonWidth
                                model: ["30 days", "3 months", "6 months", "1 year"]
                                currentIndex: model.indexOf(Settings.getString("data_expiration/message"))
                                onCurrentTextChanged: settingsDialog.save()
                                color: "#f2f2f2"
                                indicatorDoNotPassBorder: settingsStack.comboBoxNestedButton
                            }
                        }
                    }
                }
            }    
            Item {
                implicitHeight: escrowPanel.implicitHeight
                Column {
                    id: escrowPanel
                    objectName: "escrowPanel"
                    width: settingsStack.contentBoxWidth
                    anchors.horizontalCenter: parent.horizontalCenter
                    spacing: 8

                    readonly property var initial: Settings.getJsonRootObject()
                    property var changes: ({})
                    readonly property var arbiter: changes.escrow_arbiter || initial.escrow_arbiter || {}
                    readonly property string userId: arbiterId.text.trim()
                    readonly property string fee: arbiterFeeAddress.text.trim()
                    readonly property string error: checkArbiter(userId, fee)
                    readonly property bool dirty: userId !== (arbiter.id || "") || fee !== (arbiter.fee_address || "")
                    readonly property bool dark: NeroshopComponents.Style.darkTheme
                    readonly property color ink: dark ? "#ffffff" : "#202020"

                    function checkArbiter(id, fee) {
                        if (!id && !fee) return ""
                        // A user ID must be a primary address on mainnet, testnet or stagenet.
                        if (id.length !== 95 || !/^[49A5]/.test(id) || !Wallet.isValidAddress(id))
                            return qsTr("Use the arbiter’s primary Monero address on your network.")
                        if (fee.length !== 95 || !Wallet.isValidAddress(fee))
                            return qsTr("Use a standard Monero address or subaddress on your network.")
                        return ""
                    }

                    RowLayout {
                        width: parent.width
                        Label {
                            id: escrowLabel
                            text: qsTr("Escrow (experimental)")
                            color: escrowPanel.ink
                            font.bold: true
                            font.pixelSize: 18
                            Layout.fillWidth: true
                        }
                        NeroshopComponents.Switch {
                            id: escrowSwitch
                            objectName: "escrowSwitch"
                            Accessible.name: escrowLabel.text
                            padding: 0
                            checked: escrowPanel.initial.experimental_escrow === true
                            backgroundCheckedColor: NeroshopComponents.Style.neroshopPurpleColor
                            background: Rectangle {
                                color: "transparent"
                                radius: 14
                                border.width: parent.visualFocus ? 2 : 0
                                border.color: escrowPanel.ink
                                z: 1
                            }
                            onToggled: {
                                escrowPanel.changes.experimental_escrow = checked
                                settingsDialog.save()
                            }
                        }
                    }
                    Label {
                        width: parent.width
                        text: qsTr("Sign out and sign in again to apply changes.")
                        color: escrowPanel.ink
                        wrapMode: Text.Wrap
                    }
                    Rectangle {
                        width: parent.width
                        height: 1
                        color: escrowPanel.ink
                        opacity: 0.25
                    }
                    Label {
                        width: parent.width
                        text: qsTr("If you use an arbiter, everyone must enter the same two addresses.")
                        color: escrowPanel.ink
                        wrapMode: Text.Wrap
                    }
                    Label {
                        id: idLabel
                        text: qsTr("Arbiter ID")
                        color: escrowPanel.ink
                        font.bold: true
                    }
                    component ArbiterField: TextArea {
                        readonly property bool dark: NeroshopComponents.Style.darkTheme
                        width: parent.width
                        // Allow a 95-character address to wrap at larger font sizes.
                        height: Math.max(52, Math.min(144, contentHeight + topPadding + bottomPadding))
                        clip: true
                        textFormat: TextEdit.PlainText
                        wrapMode: TextEdit.WrapAnywhere
                        font.family: NeroshopComponents.Style.fontFiraCodeRegular.name || (Qt.platform.os === "osx" ? "Menlo" : "monospace")
                        font.pixelSize: 14
                        selectByMouse: true
                        Keys.onTabPressed: nextItemInFocusChain().forceActiveFocus(Qt.TabFocusReason)
                        Keys.onBacktabPressed: nextItemInFocusChain(false).forceActiveFocus(Qt.BacktabFocusReason)
                        placeholderTextColor: dark ? "#bfbfc6" : "#666666"
                        color: dark ? "#ffffff" : "#202020"
                        background: Rectangle {
                            color: parent.dark ? NeroshopComponents.Style.getColorsFromTheme()[1] : "#ffffff"
                            radius: 5
                            border.color: parent.color
                            border.width: parent.activeFocus ? 2 : 0
                        }
                    }
                    ArbiterField {
                        id: arbiterId
                        objectName: "arbiterId"
                        Accessible.name: idLabel.text
                        text: escrowPanel.arbiter.id || ""
                        placeholderText: qsTr("Primary Monero address")
                    }
                    Label {
                        id: feeLabel
                        text: qsTr("Fee address")
                        color: escrowPanel.ink
                        font.bold: true
                    }
                    ArbiterField {
                        id: arbiterFeeAddress
                        objectName: "arbiterFeeAddress"
                        Accessible.name: feeLabel.text
                        text: escrowPanel.arbiter.fee_address || ""
                        placeholderText: qsTr("Standard Monero address or subaddress")
                    }
                    Label {
                        width: parent.width
                        visible: text.length > 0
                        text: escrowPanel.error
                        color: escrowPanel.dark ? "#ffdfb0" : "#942b15"
                        wrapMode: Text.Wrap
                    }
                    NeroshopComponents.EscrowButton {
                        text: escrowPanel.userId ? qsTr("Save arbiter") : qsTr("Remove arbiter")
                        highlighted: true
                        visible: escrowPanel.dirty && !escrowPanel.error
                        onClicked: {
                            const pair = Object.assign({}, escrowPanel.arbiter,
                                                       {id: escrowPanel.userId, fee_address: escrowPanel.fee})
                            escrowPanel.changes = Object.assign({}, escrowPanel.changes, {escrow_arbiter: pair})
                            settingsDialog.save()
                        }
                    }
                }
            }
        } // StackLayout (settings)
    } // ScrollView 
}
