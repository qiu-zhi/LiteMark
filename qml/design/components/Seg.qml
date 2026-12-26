import QtQuick 2.15
import LiteMark
// 分段控件：设计稿 .seg（外壳 surface2 + padding 3，选中段白底）
Rectangle {
    id: seg

    property var items: []
    property int currentIndex: 0
    // 手机上空间紧张：调用方可以把单格最小宽度调窄（单字标签用 34 就够）。
    property int minCellWidth: 52
    // 左右内边距合计（默认 28）；侧栏窄时调用方可调小，避免标签溢出头部。
    property int cellPadding: 28
    signal activated(int index)

    implicitWidth: row.implicitWidth + 6
    implicitHeight: 36
    width: implicitWidth
    radius: height / 2
    // 与次要按钮（新建文件）同款：主题表面色 + 1px 外边框。
    color: Tokens.surface
    border.width: 1
    border.color: Tokens.line2

    Row {
        id: row
        anchors.fill: parent
        anchors.margins: 3
        spacing: 2

        Repeater {
            model: seg.items
            delegate: Rectangle {
                id: cell
                required property int index
                required property var modelData

                readonly property bool sel: seg.currentIndex === index

                width: Math.max(seg.minCellWidth, Math.ceil(label.implicitWidth) + seg.cellPadding)
                height: row.height
                radius: height / 2
                // 选中态只用背景和文字颜色区分，内部不再加边框。
                color: cell.sel ? Tokens.surface3 : "transparent"
                border.width: 0

                Text {
                    id: label
                    anchors.centerIn: parent
                    text: cell.modelData
                    font.family: Tokens.uiFont
                    font.pixelSize: 13
                    font.weight: cell.sel ? 600 : 500
                    color: cell.sel ? Tokens.ink : Tokens.ink2
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: seg.activated(cell.index)
                }
            }
        }
    }
}
