import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 通用模态框；调用方通过 actionTriggered(index) 决定关闭时机。
Popup {
    id: dlg

    property string title: ""
    property string message: ""
    // [{ text, variant }]
    property var buttons: [{ text: Tr.t("确定"), variant: "pri" }]
    property int preferredWidth: 440

    signal actionTriggered(int index)

    width: Math.min(preferredWidth, parent ? parent.width - 80 : preferredWidth)
    modal: true
    focus: true
    padding: 0
    closePolicy: Popup.NoAutoClose
    anchors.centerIn: Overlay.overlay

    background: Rectangle {
        color: Tokens.surface
        radius: Tokens.rL
        border.width: 1
        border.color: Tokens.line2
    }

    contentItem: ColumnLayout {
        spacing: 14

        Text {
            Layout.fillWidth: true
            Layout.topMargin: 22
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            text: dlg.title
            visible: dlg.title !== ""
            font.family: Tokens.uiFont
            font.pixelSize: 16
            font.weight: Font.DemiBold
            color: Tokens.ink
            wrapMode: Text.WordWrap
        }

        Text {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            text: dlg.message
            font.family: Tokens.uiFont
            font.pixelSize: 13
            color: Tokens.ink2
            lineHeight: 1.6
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.bottomMargin: 20
            Layout.topMargin: 4
            spacing: 8

            Item { Layout.fillWidth: true }

            Repeater {
                model: dlg.buttons
                delegate: Btn {
                    required property int index
                    required property var modelData
                    text: modelData.text
                    variant: modelData.variant !== undefined ? modelData.variant : "sec"
                    onClicked: dlg.actionTriggered(index)
                }
            }
        }
    }
}
