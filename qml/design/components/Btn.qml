import QtQuick 2.15
import LiteMark
// 按钮：设计稿 .btn（pri/sec/gho/tint/dark），三档尺寸
Rectangle {
    id: b

    property string text: ""
    property string variant: "sec"       // pri | sec | ghost | tint | ink
    property string size: "md"           // sm | md | lg
    property string icon: ""
    // 菜单按钮的"菜单正开着"状态：ghost 变体下给一层浅底
    property bool active: false
    signal clicked()
    // 鼠标进入（菜单栏用：一个菜单开着时，划到另一个按钮能直接切过去）
    signal hoverEnter()

    readonly property bool hovered: ma.containsMouse && b.enabled
    readonly property int btnH: size === "sm" ? Tokens.btnSmH
                              : size === "lg" ? Tokens.btnLgH : Tokens.btnH
    readonly property int padH: size === "lg" ? 22 : (size === "sm" ? 11 : 15)

    implicitHeight: btnH
    implicitWidth: row.implicitWidth + padH * 2
    width: implicitWidth
    height: btnH
    radius: height / 2
    opacity: b.enabled ? 1 : 0.45

    color: {
        if (variant === "pri")
            return hovered ? Tokens.accentHover : Tokens.accent;
        if (variant === "tint")
            return Tokens.accentSoft;
        if (variant === "ink")
            return Tokens.ink;
        if (variant === "ghost")
            return (hovered || active) ? Tokens.surface2 : "transparent";
        return hovered ? Tokens.surface2 : Tokens.surface;
    }
    border.width: variant === "sec" || variant === "tint" ? 1 : 0
    border.color: variant === "tint" ? Tokens.accentLine : Tokens.line2

    Row {
        id: row
        anchors.centerIn: parent
        spacing: b.size === "sm" ? 6 : 7

        Icon {
            visible: b.icon !== ""
            name: b.icon
            size: b.size === "sm" ? 14 : 16
            anchors.verticalCenter: parent.verticalCenter
            color: b.variant === "pri" ? Tokens.accentInk
                 : b.variant === "tint" ? Tokens.accent
                 : b.variant === "ink" ? Tokens.bg : Tokens.ink
        }
        Text {
            visible: b.text !== ""
            text: b.text
            anchors.verticalCenter: parent.verticalCenter
            font.family: Tokens.uiFont
            font.pixelSize: b.size === "lg" ? 15 : (b.size === "sm" ? 13 : 14)
            font.weight: Font.Medium
            font.letterSpacing: 0.2
            color: b.variant === "pri" ? Tokens.accentInk
                 : b.variant === "tint" ? Tokens.accent
                 : b.variant === "ink" ? Tokens.bg
                 : b.variant === "ghost" ? Tokens.ink2 : Tokens.ink
        }
    }

    MouseArea {
        id: ma
        anchors.fill: parent
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onEntered: if (b.enabled) b.hoverEnter()
        onClicked: if (b.enabled) b.clicked()
    }
}
