import QtQuick 2.15
import QtQuick.Layouts 1.15
import LiteMark
Rectangle {
    id: bar

    property var doc: null
    property var editor: null

    color: Tokens.surface
    implicitHeight: 26

    Rectangle {
        anchors.top: parent.top
        width: parent.width
        height: 1
        color: Tokens.line
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        spacing: 12

        Text {
            Layout.fillWidth: true
            text: bar.doc ? (bar.doc.untitled ? "未命名（未保存）" : bar.doc.displayPath()) : "就绪"
            font.family: Tokens.uiFont
            font.pixelSize: 11
            color: Tokens.ink4
            elide: Text.ElideMiddle
        }

        Text {
            visible: bar.doc !== null
            text: bar.doc ? bar.doc.encoding : ""
            font.family: Tokens.uiFont
            font.pixelSize: 11
            color: Tokens.ink4
        }

        Text {
            visible: bar.editor !== null && bar.doc !== null
            text: bar.editor ? ("行 " + bar.editor.cursorLine + "，列 " + bar.editor.cursorColumn) : ""
            font.family: Tokens.uiFont
            font.pixelSize: 11
            color: Tokens.ink4
        }

        Text {
            visible: bar.doc !== null
            text: bar.doc ? (bar.doc.wordCount + " 词") : ""
            font.family: Tokens.uiFont
            font.pixelSize: 11
            color: Tokens.ink4
        }

        Text {
            visible: bar.doc !== null
            text: bar.doc ? (bar.doc.charCount + " 字符") : ""
            font.family: Tokens.uiFont
            font.pixelSize: 11
            color: Tokens.ink4
        }

        Row {
            spacing: 4
            visible: bar.doc !== null && bar.doc.modified

            Rectangle {
                width: 6
                height: 6
                radius: 3
                anchors.verticalCenter: parent.verticalCenter
                color: Tokens.warn
            }
            Text {
                text: "未保存"
                font.family: Tokens.uiFont
                font.pixelSize: 11
                color: Tokens.ink4
            }
        }
    }
}
