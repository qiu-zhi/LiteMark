// Qt 6 版文件夹对话框（Qt 5.15 版见 qml/compat/qt5/AppFolderDialog.qml）。
import QtQuick
import QtQuick.Dialogs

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
        onAccepted: root.accepted(dlg.selectedFolder.toString())
    }

    function open() { dlg.open() }
    function close() { dlg.close() }
}
