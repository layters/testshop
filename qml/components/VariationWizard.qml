import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15

//import FontAwesome 1.0

import "." as NeroshopComponents

Popup {
    id: variantPopup
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(mainWindow.width * 0.95, 1000)  // 95% of main window width, max 1000px
    height: Math.min(mainWindow.height * 0.6, 400)  // 60% of height, max 400px
    visible: false
    modal: true // blocks input and interaction to items outside of itself
    focus: true // automatically grab keyboard input focus
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    // Background
    background: Rectangle {
        color: "white"
        radius: 8
        border.color: "#999"
        border.width: 1
    }

    property string baseProductCondition: ""
    property real baseProductWeight: 0.0
    property real baseProductPrice: 0.0 // <- must be set
    property int baseProductQuantity: 0 // <- must be set (maybe default should be 1?)
    
    property string productCodeType: ""
    property string weightUnit: ""
    
    property alias optionCombo: optionCombo
    
    property var variantModel: []
    
    function buildVariantsForCpp() {
        let variantsList = []

        for (let i = 0; i < variantModel.length; i++) {
            let v = variantModel[i]
            
            // Determine condition or fallback to placeholder
            let conditionStr = (v.condition !== undefined && v.condition !== null && v.condition.toString().trim().length > 0)
                ? v.condition.toString().trim()
                : baseProductCondition;

            // Determine weight or fallback to placeholder
            let weightStr = v.weight && v.weight.trim().length > 0 ? v.weight : baseProductWeight
            let weight = parseFloat(weightStr)
            if (isNaN(weight)) weight = 0.0
            // Convert weight based on weightUnit property
            if (weightUnit !== "kg") {
                console.log("weight is in " + weightUnit + ". Converting to kg ...")
                weight = Backend.weightToKg(weight, weightUnit).toFixed(3)
            }

            // Determine price or fallback
            let priceStr = v.price && v.price.trim().length > 0 ? v.price : baseProductPrice
            let price = parseFloat(priceStr)
            if (isNaN(price)) price = 0.0

            // Determine quantity or fallback
            let quantityStr = v.quantity && v.quantity.trim().length > 0 ? v.quantity : baseProductQuantity
            let quantity = parseInt(quantityStr)
            if (isNaN(quantity)) quantity = 0

            // Ensure imageIndex defaults to -1 if missing or invalid
            let imageIndex = (v.imageIndex !== undefined && v.imageIndex !== null && v.imageIndex.toString().trim().length > 0)
                         ? parseInt(v.imageIndex)
                         : -1;
            if (isNaN(imageIndex)) imageIndex = -1;

            // Build options map with the single option/value pair
            let options = {}
            if (v.option && v.value) {
                options[v.option.toLowerCase()] = v.value
            }
            if (v.option2 && v.value2) {
                options[v.option2.toLowerCase()] = v.value2;
            }

            variantsList.push({
                options: options,
                condition: conditionStr,
                weight: weight,
                price: price,
                quantity: quantity,
                product_code: v.productCode,
                image_index: imageIndex
            })
        }

        return variantsList
    }

    ColumnLayout {
        anchors.fill: parent
        ////anchors.margins: 20 // <- add this back if not using "scale" prop
        spacing: 12
        scale: 0.9 // scale entire content down to 90%
        transformOrigin: Item.Center // scale relative to center (optional but recommended)

        // Add attribute section
        RowLayout {
            spacing: 10

            ComboBox {
                id: optionCombo
                width: 120
                Accessible.name: qsTr("Option: %1").arg(currentText)
                property string fixedOption: ""
                model: ["Color", "Size", "Material"]
                currentIndex: 0
                delegate: ItemDelegate {
                    text: modelData

                    // Enable only if either no fixedOption is set,
                    // or this option matches the fixedOption
                    enabled: (optionCombo.fixedOption === "") || (modelData === optionCombo.fixedOption)

                    // Optional: visually show disabled by adjusting color
                    // Not needed if default style already greys out disabled items
                    // color: enabled ? "black" : "gray"
                }
                onActivated: {
                    if(optionCombo.currentText == optionCombo2.currentText) {
                        valuesField2.text = ""
                    }
                }
            }

            TextField {
                id: valuesField
                Accessible.name: qsTr("Option values")
                placeholderText: "Enter values, separated by commas"
                Layout.fillWidth: true
                selectByMouse: true
            }
            
            // opt2
            ComboBox {
                id: optionCombo2
                width: 120
                Accessible.name: qsTr("Second option: %1").arg(currentText || qsTr("No Option"))
                enabled: optionCombo.currentText !== this.currentText // disables the whole combobox (greyed out and non-interactive)
                property string fixedOption: ""
                model: ["", "Size"]
                currentIndex: 0 // default to blank (no option)
                delegate: ItemDelegate {
                    text: modelData.length === 0 ? "(No Option)" : modelData
                    enabled: ((optionCombo2.fixedOption === "") || (modelData === optionCombo2.fixedOption)) && (modelData !== optionCombo.currentText) // disable if same as optionCombo selection
                }
                onActivated: {
                    if(this.currentText == "" && this.currentIndex == 0) {
                        valuesField2.text = ""
                    }
                }
            }

            TextField {
                id: valuesField2
                Accessible.name: qsTr("Second option values")
                placeholderText: "Enter values, separated by commas"
                Layout.fillWidth: true
                selectByMouse: true
                readOnly: (optionCombo.currentText === optionCombo2.currentText) || (optionCombo2.currentText === "" && optionCombo2.currentIndex === 0)
            }

            Button {
                text: "Add Variants"
                onClicked: {
                    let initialLength = variantModel.length;
                    
                    let option = optionCombo.currentText;
                    let values = valuesField.text.split(",").map(function(v) { return v.trim(); }).filter(function(v) { return v.length > 0 });
                    
                    let option2 = optionCombo2.currentText;
                    let values2 = valuesField2.text.split(",").map(v => v.trim()).filter(v => v.length > 0);

                    if (values2.length > 0 && option2 && option2.trim() !== "") {
                        // Add variants with both option1 and option2
                        for (let i = 0; i < values.length; i++) {
                            for (let j = 0; j < values2.length; j++) {
                                variantModel.push({
                                    option: option,
                                    value: values[i],
                                    option2: option2,
                                    value2: values2[j],
                                    condition: "",
                                    weight: "",
                                    price: "",
                                    quantity: "",
                                    productCode: "",
                                    imageIndex: ""
                                })
                            }
                        }
                    } else {
                        // Add variants with only option1, since option2 is empty or no values
                        for (let i = 0; i < values.length; i++) {
                            variantModel.push({
                                option: option,
                                value: values[i],
                                option2: "",
                                value2: "",
                                condition: "",
                                weight: "",
                                price: "",
                                quantity: "",
                                productCode: "",
                                imageIndex: ""
                            })
                        }
                    }
                    valuesField.text = ""
                    valuesField2.text = ""
                    variantListView.model = variantModel//.slice()
                    
                    let newVariantsAdded = variantModel.length - initialLength;
                    
                    if (initialLength === 0 && newVariantsAdded > 0) {////if(variantModel.length == 1 && values.length != 0) {
                        optionCombo.fixedOption = option
                        console.log("Fixed option set:",optionCombo.fixedOption)
                    }
                }
            }
        }

        // Table Header - start of wizard
        // Fixed header row (not scrollable)
        Item {
            id: headerRow
            width: parent.width  // or a fixed width if needed
            height: 30//40  // fixed header height
            
            Rectangle { 
                anchors.fill: parent
                color: "#e0e0e0"
                z: -1 // put behind the labels
                
                Label { id: optionHeader;    text: "Option";       x: 0;   width: 100; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                Label { id: valueHeader;     text: "Value";        x: 100; width: 120; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                Label { id: conditionHeader; text: "Condition";    x: 220; width: 120; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                Label { id: weightHeader;    text: "Weight";       x: 340; width: 80;  font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                Label { id: priceHeader;     text: "Price";        x: 420; width: 120; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                Label { id: qtyHeader;       text: "Quantity";     x: 540; width: 80;  font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                Label { id: prodCodeHeader;  text: "Product Code"; x: 620; width: 120; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                Label { id: imageIdHeader;   text: "Image Index";  x: 740; width: 90;  font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                Label { id: actionsHeader;   text: "Actions";      x: 830; width: 80;  font.bold: true; anchors.verticalCenter: parent.verticalCenter }
            }
        }

        // Variants List
        ListView {
            id: variantListView
            Layout.fillWidth: true
            Layout.fillHeight: true
            model: variantModel
            clip: true // makes sure contents don't overflow
            delegate: Item {
                id: delegateRoot
                property var popup: variantPopup
                readonly property string variantName: [modelData.value, modelData.value2].filter(v => v).join(", ")
                width: variantListView.width//parent.width
                height: 40

                // Option Display (fixed, no combobox here)
                Label {
                    text: {
                        let opts = [];
                        if (modelData.option && modelData.option.length > 0)
                            opts.push(modelData.option);
                        if (modelData.option2 && modelData.option2.length > 0)
                            opts.push(modelData.option2);
                        return opts.join(", ");
                    }////modelData.option
                    x: optionHeader.x
                    width: optionHeader.width//100
                    verticalAlignment: Text.AlignVCenter
                }

                // Value (editable TextField)
                TextField {
                    text: {
                        let vals = [];
                        if (modelData.value && modelData.value.length > 0)
                            vals.push(modelData.value);
                        if (modelData.value2 && modelData.value2.length > 0)
                            vals.push(modelData.value2);
                        return vals.join(", ");
                    }////modelData.value
                    x: valueHeader.x
                    Accessible.name: qsTr("Value of %1").arg(delegateRoot.variantName) + (text ? ": " + text : "")
                    width: valueHeader.width//120
                    verticalAlignment: Text.AlignVCenter
                    onTextChanged: {
                        //delegateRoot.popup.variantModel[index].value = text
                    }
                    readOnly:true
                }
                
                // Condition
                TextField {
                    text: modelData.condition
                    x: conditionHeader.x
                    Accessible.name: qsTr("Condition of %1").arg(delegateRoot.variantName)
                    width: conditionHeader.width
                    placeholderText: delegateRoot.popup.baseProductCondition
                    onTextChanged: {
                        delegateRoot.popup.variantModel[index].condition = text
                    }
                }

                // Weight
                TextField {
                    text: modelData.weight
                    x: weightHeader.x
                    Accessible.name: qsTr("Weight of %1").arg(delegateRoot.variantName)
                    width: weightHeader.width//80
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    validator: RegExpValidator{ regExp: new RegExp("^-?[0-9]+(\\.[0-9]{1," + 3 + "})?$") }
                    placeholderText: delegateRoot.popup.baseProductWeight
                    onTextChanged: {
                        delegateRoot.popup.variantModel[index].weight = text
                    }
                }

                // Price
                TextField {
                    text: modelData.price
                    x: priceHeader.x
                    Accessible.name: qsTr("Price of %1").arg(delegateRoot.variantName)
                    width: priceHeader.width//80
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    placeholderText: delegateRoot.popup.baseProductPrice
                    onTextChanged: {
                        delegateRoot.popup.variantModel[index].price = text
                    }
                }

                // Quantity
                TextField {
                    text: modelData.quantity
                    x: qtyHeader.x
                    Accessible.name: qsTr("Quantity of %1").arg(delegateRoot.variantName)
                    width: qtyHeader.width//80
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: RegExpValidator{ regExp: /[0-9]*/ }
                    maximumLength: 9
                    placeholderText: delegateRoot.popup.baseProductQuantity
                    onTextChanged: {
                        delegateRoot.popup.variantModel[index].quantity = text
                    }
                }

                // Product Code
                TextField {
                    text: modelData.productCode
                    x: prodCodeHeader.x
                    Accessible.name: qsTr("Product code of %1").arg(delegateRoot.variantName)
                    width: prodCodeHeader.width//120
                    onTextChanged: {
                        delegateRoot.popup.variantModel[index].productCode = text
                    }
                }

                // Parent Image Index
                TextField {
                    text: modelData.imageIndex
                    x: imageIdHeader.x
                    Accessible.name: qsTr("Image index of %1").arg(delegateRoot.variantName)
                    width: imageIdHeader.width//90
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: RegExpValidator{ regExp: /[0-9]*/ }
                    onTextChanged: {
                        delegateRoot.popup.variantModel[index].imageIndex = text
                    }
                }

                // Remove button
                Button {
                    text: "Remove"
                    Accessible.name: qsTr("Remove variant %1").arg(delegateRoot.variantName)
                    x: actionsHeader.x
                    width: actionsHeader.width//70
                    onClicked: {
                        delegateRoot.popup.variantModel.splice(index, 1)
                        variantListView.model = delegateRoot.popup.variantModel.slice()

                        if (delegateRoot.popup.variantModel.length > 0) {
                            delegateRoot.popup.optionCombo.fixedOption = delegateRoot.popup.variantModel[0].option
                        } else {
                            delegateRoot.popup.optionCombo.fixedOption = ""
                        }
                    }
                }
            }
        }
    }
}

