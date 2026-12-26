import QtQuick 2.15
import QtQuick.Controls 2.15
import LiteMark
// 行模型探针（P0 交付物之一）。
// 只回答一个问题：C++ 数据层给出的"这一行是什么"，画出来对不对。
// 刻意不做样式：每行等高的色条 + 类型标签 + 原文，skip 行也照常显示（不折叠成 0 高）。
Window {
    id: win
    width: 1020
    height: 760
    visible: true
    color: Tokens.bg
    title: "行模型探针 · 只验数据，不做样式"

    function kindColor(k) {
        // 颜色只用来区分类型，不代表最终视觉
        if (k === 0) return "#F1EFE8";                  // blank
        if (k >= 2 && k <= 10) return "#FCEBEB";        // h1..h9（枚举插了 H7~H9，后面的值整体后移 3）
        if (k === 8) return "#E1F5EE";                  // quote
        if (k === 9 || k === 10) return "#FAEEDA";      // list / 续行
        if (k === 11) return "#EEEDFE";                 // fence open
        if (k === 12) return "#E6F1FB";                 // fence body
        if (k === 13) return "#EEEDFE";                 // fence close
        if (k === 14) return "#E6F1FB";                 // 缩进代码
        if (k >= 15 && k <= 17) return "#FBEAF0";       // 表格
        if (k === 18) return "#D3D1C7";                 // hr
        if (k === 19) return "#F1EFE8";                 // linkdef
        if (k === 20) return "#EAE8DE";                 // html
        if (k === 21) return "#F1EFE8";                 // setext
        return "#FFFFFF"
    }

    function kindBar(k) {
        if (k === 0) return "#D3D1C7"
        if (k >= 2 && k <= 10) return "#E24B4A"
        if (k === 8) return "#1D9E75"
        if (k === 9 || k === 10) return "#BA7517"
        if (k === 11 || k >= 13 && k <= 14) return "#7F77DD"
        if (k === 12) return "#378ADD"
        if (k >= 15 && k <= 17) return "#D4537E"
        if (k === 18) return "#5F5E5A"
        if (k === 20) return "#888780"
        return "#B4B2A9"
    }

    Rectangle {
        id: header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 54
        color: Tokens.surface

        Column {
            anchors.left: parent.left
            anchors.leftMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            spacing: 3
            Text {
                text: "行模型探针 · " + lineModel.count + " 行"
                font.family: Tokens.uiFont
                font.pixelSize: 13
                font.weight: Font.DemiBold
                color: Tokens.ink
            }
            Text {
                text: "左条 = 行类型；skip 行照常显示，用来核对标记是否正确"
                font.family: Tokens.uiFont
                font.pixelSize: 11
                color: Tokens.ink4
            }
        }

        Text {
            anchors.right: parent.right
            anchors.rightMargin: 16
            anchors.verticalCenter: parent.verticalCenter
            text: "list=" + list.width + " win=" + win.width
            font.family: Tokens.uiFont
            font.pixelSize: 11
            color: Tokens.ink4
        }

        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Tokens.line
        }
    }

    ListView {
        id: list
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        clip: true
        model: lineModel
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}

        delegate: Rectangle {
            required property int index
            required property int lineNo
            required property string text
            required property int kind
            required property string kindName
            required property bool skip
            required property int block
            required property bool firstOfBlock
            required property string marker
            required property string lang
            required property int foldStart

            readonly property string rowText: text

            width: win.width
            height: 22
            color: win.kindColor(kind)

            Rectangle {
                width: 4
                height: parent.height
                color: win.kindBar(kind)
            }

            Text {
                x: 10
                width: 48
                anchors.verticalCenter: parent.verticalCenter
                text: lineNo
                font.family: "Consolas"
                font.pixelSize: 11
                color: "#6B6963"
                horizontalAlignment: Text.AlignRight
            }

            Text {
                x: 66
                width: 72
                anchors.verticalCenter: parent.verticalCenter
                text: kindName
                font.family: "Consolas"
                font.pixelSize: 11
                color: "#3A3733"
            }

            Text {
                x: 142
                width: 120
                anchors.verticalCenter: parent.verticalCenter
                text: (firstOfBlock ? "▏" : " ") + "b" + block
                      + (skip ? "  skip" : "")
                font.family: "Consolas"
                font.pixelSize: 11
                color: skip ? "#8A877F" : "#3A3733"
            }

            Text {
                x: 268
                width: Math.max(60, parent.width - 276)
                anchors.verticalCenter: parent.verticalCenter
                // 注意：不能直接写 text，那会指向 Text 自己的 text 属性（自引用 → 空）
                text: (lang !== "" ? "[" + lang + "] " : "") + parent.rowText
                font.family: "Consolas"
                font.pixelSize: 12
                color: skip ? "#8A877F" : "#17161A"
                elide: Text.ElideRight
            }
        }
    }
}
