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
            text: bar.doc ? (bar.doc.untitled ? Tr.t("未命名（未保存）") : bar.doc.displayPath()) : Tr.t("就绪")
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
            text: bar.editor ? Tr.f("行 %1，列 %2", bar.editor.cursorLine, bar.editor.cursorColumn) : ""
            font.family: Tokens.uiFont
            font.pixelSize: 11
            color: Tokens.ink4
        }

        Text {
            visible: bar.doc !== null
            text: bar.doc ? Tr.f("%1 词", bar.doc.wordCount) : ""
            font.family: Tokens.uiFont
            font.pixelSize: 11
            color: Tokens.ink4
        }

        Text {
            visible: bar.doc !== null
            text: bar.doc ? Tr.f("%1 字符", bar.doc.charCount) : ""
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
                text: Tr.t("未保存")
                font.family: Tokens.uiFont
                font.pixelSize: 11
                color: Tokens.ink4
            }
        }
    }
}
