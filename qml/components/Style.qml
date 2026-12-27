pragma Singleton

import QtQuick 2.12 //import QtQml

QtObject {
    // Fonts
    property QtObject fontFiraCodeBold: FontLoader { id: _fontFiraCodeBold; source: "qrc:/assets/fonts/FiraCode-Bold.ttf" }
    property QtObject fontFiraCodeLight: FontLoader { id: _fontFiraCodeLight; source: "qrc:/assets/fonts/FiraCode-Light.ttf" }
    property QtObject fontFiraCodeMedium: FontLoader { id: _fontFiraCodeMedium; source: "qrc:/assets/fonts/FiraCode-Medium.ttf" }
    property QtObject fontFiraCodeRegular: FontLoader { id: _fontFiraCodeRegular; source: "qrc:/assets/fonts/FiraCode-Regular.ttf" }
    property QtObject fontFiraCodeRetina: FontLoader { id: _fontFiraCodeRetina; source: "qrc:/assets/fonts/FiraCode-Retina.ttf" }
    property QtObject fontFiraCodeSemiBold: FontLoader { id: _fontFiraCodeSemiBold; source: "qrc:/assets/fonts/FiraCode-SemiBold.ttf" }
    ////readonly property QtObject font<name><style>: FontLoader { id: _font<name><style>; source: "qrc:/assets/fonts/" }
    // General settings
    property bool darkTheme: Settings.getBool("dark_theme")//true
    property string themeName: Settings.getString("theme")//"DefaultDark"
    // Colors    
    property string neroshopPurpleColor: "#6b5b95"
    property string neroshopPurpleTintedColor: "#8071a8"
    property string neroshopPurpleShadedColor: "#39304f"//"#50446f"//"#39304f"
    property string disabledColor: "#808080"
    property string moneroGrayColor: "#4c4c4c"
    property string moneroOrangeColor: "#ff6600"

    // Semantic theme tokens (all body/status pairs >= 4.5:1 WCAG contrast)
    readonly property bool isPurpleDust: darkTheme && themeName.indexOf("PurpleDust") !== -1
    readonly property string surfaceColor: darkTheme ? (isPurpleDust ? "#1c1c24" : "#1b1c1e") : "#e8e8ec"
    readonly property string surfaceAltColor: darkTheme ? (isPurpleDust ? "#252530" : "#242629") : "#d7d7da"
    readonly property string borderColor: darkTheme ? (isPurpleDust ? "#383847" : "#36383d") : "#a8a8b0"
    readonly property string subtleBorderColor: darkTheme ? (isPurpleDust ? "#2d2d3a" : "#2d2f33") : "#b8b8c0"
    readonly property string textColor: darkTheme ? (isPurpleDust ? "#f2f2f7" : "#f2f2f2") : "#141419"
    readonly property string mutedTextColor: darkTheme ? (isPurpleDust ? "#b4b4c6" : "#b3b6bc") : "#3f3f4a"
    readonly property string linkColor: darkTheme ? "#a899d4" : "#453775"
    readonly property string linkHoverColor: darkTheme ? "#c4b8e8" : "#2f2259"
    readonly property string successColor: darkTheme ? "#6dd17c" : "#165221"
    readonly property string warningColor: darkTheme ? "#f2b84b" : "#663d00"
    readonly property string errorColor: darkTheme ? "#f27474" : "#8c1616"
    readonly property string warningBgColor: darkTheme ? "#332a18" : "#f4e8cc"
    readonly property string warningTextColor: darkTheme ? "#f5cb6e" : "#633c00"
    readonly property string errorBgColor: darkTheme ? "#381d22" : "#f5dada"
    readonly property string errorTextColor: darkTheme ? "#f7a1a1" : "#7d1515"
    readonly property string primaryButtonColor: neroshopPurpleColor
    readonly property string primaryButtonHoverColor: darkTheme ? "#7867a3" : "#5c4d84"
    readonly property string primaryButtonTextColor: "#ffffff"
    readonly property string starColor: darkTheme ? "#f2b84b" : "#8f5b00"
    readonly property string starEmptyColor: darkTheme ? "#5a5a6e" : "#8a8a96"
    // Functions
    function getColorsFromTheme() {
        let primaryColor = ""
        let secondaryColor = ""
        let tertiaryColor = ""
        
        if(darkTheme) {
            if(themeName.match("PurpleDust")) {
                primaryColor = "#141419"
                secondaryColor = "#292933"
                tertiaryColor = "#515162"//"#4f4f63"
            }
            else { //"DefaultDark"
                primaryColor = "#131415"//"#1a1a1a"//"#202020"////"#141414"
                secondaryColor = "#202020"//"#2e2e2e"////"#1a1a1a"
                tertiaryColor = "#595959"
            }
        }
        else if(!darkTheme) { //"DefaultLight"
            primaryColor = "#c1c1c5"
            secondaryColor = "#909093"
            tertiaryColor = "#d7d7da"
        }
        return [primaryColor, secondaryColor, tertiaryColor];
    }    
    
}
