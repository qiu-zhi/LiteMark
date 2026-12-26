// Qt 5.15 版文件对话框：QtQuick.Dialogs 1.3 的 FileDialog 接口和 Qt 6 完全不同
// （没有 fileMode / selectedFile），用 Qt.labs.platform 包一层，对外和 Qt 6 版同接口。
import QtQuick 2.15
import Qt.labs.platform 1.1

Item {
    id: root
    visible: false

    enum FileMode { OpenFile, SaveFile }

    property string title: ""
    property int fileMode: AppFileDialog.OpenFile
    property var nameFilters: []
    property string defaultSuffix: ""

    signal accepted(string selectedFile)
    // 暴露内部对话框的打开状态（自检/脚本读 opened）。
    readonly property bool opened: dlg.visible

    FileDialog {
        id: dlg
        title: root.title
        fileMode: root.fileMode === AppFileDialog.SaveFile ? FileDialog.SaveFile : FileDialog.OpenFile
        nameFilters: root.nameFilters
        defaultSuffix: root.defaultSuffix
        onAccepted: root.accepted(dlg.file.toString())
    }

    function open() { dlg.open() }
    function close() { dlg.close() }
}
