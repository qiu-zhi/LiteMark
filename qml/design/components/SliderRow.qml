import QtQuick 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 滑杆行：标题 + 数值 + 轨道（设计稿 08/09 屏的字号/行距/页边距）
Item {
    id: row

    property string title: ""
    property string value: ""
    property real from: 0
    property real to: 100
    property real step: 1
    property real current: 0
    property bool first: false
    signal moved(real v)

    width: parent ? parent.width : 0
    height: content.implicitHeight + 28
    implicitHeight: height

    Rectangle {
        visible: !row.first
        anchors.top: parent.top
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.leftMargin: 18
        anchors.rightMargin: 18
        height: 1
        color: Tokens.line
    }

    ColumnLayout {
        id: content
        anchors.fill: parent
        anchors.leftMargin: 18
        anchors.rightMargin: 18
        anchors.topMargin: 13
        anchors.bottomMargin: 15
        spacing: 6

        RowLayout {
            Layout.fillWidth: true
            Text {
                text: row.title
                font.family: Tokens.uiFont
                font.pixelSize: 13
                font.weight: Font.Medium
                color: Tokens.ink2
            }
            Item { Layout.fillWidth: true }
            Text {
                text: row.value
                font.family: Tokens.uiFont
                font.pixelSize: 13
                font.weight: Font.DemiBold
                color: Tokens.ink
            }
        }

        BarSlider {
            Layout.fillWidth: true
            from: row.from
            to: row.to
            step: row.step
            value: row.current
            onMoved: (v) => row.moved(v)
        }
    }
}
