// Qt 6 版文件对话框：包一层 QtQuick.Dialogs 的 FileDialog，对外统一成项目自己的接口
// （AppFileDialog.OpenFile / SaveFile、selectedFile 字符串、accepted 信号）。
// Qt 5.15 走 qml/compat/qt5/AppFileDialog.qml（Qt.labs.platform），两版调用点完全一致。
import QtQuick
import QtQuick.Dialogs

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
        onAccepted: root.accepted(dlg.selectedFile.toString())
    }

    function open() { dlg.open() }
    function close() { dlg.close() }
}
