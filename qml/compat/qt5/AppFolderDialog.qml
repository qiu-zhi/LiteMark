// Qt 5.15 版文件夹对话框（Qt.labs.platform 提供 FolderDialog；QtQuick.Dialogs 1.3 没有）。
import QtQuick 2.15
import Qt.labs.platform 1.1

Item {
    id: root
    visible: false

    property string title: ""

    signal accepted(string selectedFolder)
    // 暴露内部对话框的打开状态（自检/脚本读 opened）。
    readonly property bool opened: dlg.visible

    FolderDialog {
        id: dlg
        title: root.title
        onAccepted: root.accepted(dlg.folder.toString())
    }

    function open() { dlg.open() }
    function close() { dlg.close() }
}
