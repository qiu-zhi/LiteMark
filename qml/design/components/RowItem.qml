import QtQuick 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 设置行：设计稿 .row（最小高 60，左标题 + 右控件）
//
// 只放标题，不再带说明小字：同一类设置靠分组标题区分，
// 每条再配一句描述会让面板变吵。同类设置的相邻行可以用 divider: false 去掉分隔线。
Item {
    id: row

    property string title: ""
    property bool first: false
    // 本行上方是否画分隔线（first: true 同样不画）
    property bool divider: true
    default property alias control: holder.data

    width: parent ? parent.width : 0
    height: Math.max(Tokens.rowH, col.implicitHeight + 28)
    implicitHeight: height

    Rectangle {
        visible: !row.first && row.divider
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 18
        anchors.rightMargin: 18
        height: 1
        color: Tokens.line
    }

    RowLayout {
        id: col
        anchors.fill: parent
        anchors.leftMargin: 18
        anchors.rightMargin: 18
        anchors.topMargin: 14
        anchors.bottomMargin: 14
        spacing: 14

        Text {
            Layout.fillWidth: true
            text: row.title
            font.family: Tokens.uiFont
            font.pixelSize: 14
            font.weight: Font.Medium
            font.letterSpacing: 0.1
            color: Tokens.ink
            elide: Text.ElideRight
        }

        Row {
            id: holder
            Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
            spacing: 8
        }
    }
}
