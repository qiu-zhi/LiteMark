import QtQuick 2.15
import LiteMark
// 输入框：设计稿 .field（38 高、圆角 10、内嵌图标、右侧快捷键提示）
Rectangle {
    id: f

    property string placeholder: ""
    // 别名而不是普通属性：用户输入只写内部 TextInput，普通属性会一直停在初值，
    // 调用方读到的永远是空串（书内搜索曾因此永远搜不到东西）。
    property alias text: input.text
    property string icon: "search"
    property string hint: ""            // 右侧 kbd 提示，如 Ctrl K
    property bool readOnly: false
    signal accepted()
    signal edited(string text)

    // 程序化把焦点交给内部输入框（弹层打开时直接可打字）
    function takeFocus() {
        input.forceActiveFocus();
    }

    implicitHeight: Tokens.fieldH
    radius: height / 2
    color: Tokens.surface2
    border.width: 1
    border.color: input.activeFocus ? Tokens.accent : Tokens.line

    Icon {
        id: lead
        visible: f.icon !== ""
        anchors.left: parent.left
        anchors.leftMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        name: f.icon
        size: 16
        color: Tokens.ink3
    }

    TextInput {
        id: input
        anchors.left: lead.visible ? lead.right : parent.left
        anchors.leftMargin: lead.visible ? 8 : 13
        anchors.right: hintBox.visible ? hintBox.left : parent.right
        anchors.rightMargin: 12
        anchors.verticalCenter: parent.verticalCenter
        readOnly: f.readOnly
        color: Tokens.ink
        font.family: Tokens.uiFont
        font.pixelSize: 13
        selectByMouse: true
        clip: true
        onTextChanged: f.edited(text)
        onAccepted: f.accepted()

        Text {
            anchors.verticalCenter: parent.verticalCenter
            visible: input.text.length === 0
            text: f.placeholder
            color: Tokens.ink4
            font: input.font
        }
    }

    Rectangle {
        id: hintBox
        visible: f.hint !== ""
        anchors.right: parent.right
        anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        width: hint.implicitWidth + 12
        height: 20
        radius: 5
        color: Tokens.surface2
        border.width: 1
        border.color: Tokens.line2
        Text {
            id: hint
            anchors.centerIn: parent
            text: f.hint
            color: Tokens.ink3
            font.family: Tokens.uiFont
            font.pixelSize: 10
            font.weight: Font.DemiBold
            font.letterSpacing: 0.4
        }
    }
}
