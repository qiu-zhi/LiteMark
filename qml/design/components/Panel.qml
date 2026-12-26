import QtQuick 2.15
import LiteMark
// 分组容器：设计稿 .grp（圆角 14、1px 描边、标题行带图标与徽章）
Rectangle {
    id: panel

    property string title: ""
    property string icon: ""
    default property alias content: body.data

    implicitHeight: col.implicitHeight
    height: implicitHeight
    radius: Tokens.rL
        color: Tokens.surfaceSolid
    border.width: 1
    border.color: Tokens.line

    Column {
        id: col
        width: parent.width

        Item {
            width: parent.width
            height: 50

            Row {
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                spacing: 9
                Icon {
                    visible: panel.icon !== ""
                    name: panel.icon
                    size: 18
                    anchors.verticalCenter: parent.verticalCenter
                    color: Tokens.ink3
                }
                Text {
                    text: panel.title
                    anchors.verticalCenter: parent.verticalCenter
                    font.family: Tokens.uiFont
                    font.pixelSize: 14
                    font.weight: Font.DemiBold
                    color: Tokens.ink
                }
            }

        }

        Column {
            id: body
            width: parent.width
        }
    }
}
