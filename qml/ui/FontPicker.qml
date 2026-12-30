import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 字体选择器：系统已安装的字体 + 从文件导入的字体，一个搜索框加一张列表。
// 每项按自己的字体绘制，选之前就能看出长什么样。
Popup {
    id: picker

    property string current: ""
    signal picked(string family)

    // "" 代表系统默认（编辑栏用等宽、预览用界面字体）
    property var families: [""]
    property var filtered: [""]
    property string status: ""
    property bool statusIsError: false

    function refresh() {
        families = [""].concat(AppSettings.fontFamilies());
        applyFilter();
    }

    function applyFilter() {
        const q = search.text.trim().toLowerCase();
        if (q.length === 0) {
            filtered = families;
            return;
        }
        const out = [];
        for (let i = 0; i < families.length; ++i) {
            const name = families[i];
            const label = name === "" ? Tr.t("系统默认") : name;
            if (label.toLowerCase().indexOf(q) >= 0)
                out.push(name);
        }
        filtered = out;
    }

    function openFor(family) {
        current = family;
        status = "";
        statusIsError = false;
        search.text = "";
        refresh();
        open();
    }

    function importFile(url) {
        const family = AppSettings.importFont(url);
        if (family === "") {
            status = Tr.t("导入失败：不是有效的字体文件");
            statusIsError = true;
            return "";
        }
        status = Tr.f("已导入 %1", family);
        statusIsError = false;
        current = family;
        refresh();
        picked(family);
        return family;
    }

    width: 380
    height: Math.min(520, parent ? parent.height - 80 : 520)
    padding: 0
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    anchors.centerIn: Overlay.overlay

    background: Rectangle {
        color: Tokens.surface
        radius: Tokens.rL
        border.width: 1
        border.color: Tokens.line2
    }

    contentItem: ColumnLayout {
        spacing: 0

        // ---- 头部 ----
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 54

            Text {
                anchors.left: parent.left
                anchors.leftMargin: 18
                anchors.verticalCenter: parent.verticalCenter
                text: Tr.t("正文字体")
                font.family: Tokens.uiFont
                font.pixelSize: 15
                font.weight: Font.DemiBold
                color: Tokens.ink
            }

            IconBtn {
                anchors.right: parent.right
                anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                icon: "x"
                onClicked: picker.close()
            }

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width
                height: 1
                color: Tokens.line
            }
        }

        // ---- 搜索 ----
        Field {
            id: search
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.topMargin: 12
            Layout.preferredHeight: 36
            placeholder: Tr.t("搜索字体")
            icon: "search"
            onEdited: picker.applyFilter()
            Keys.onEscapePressed: picker.close()
        }

        // ---- 列表 ----
        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.topMargin: 8
            Layout.bottomMargin: 4
            clip: true
            model: picker.filtered
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

            delegate: Rectangle {
                id: item
                required property string modelData

                readonly property bool isDefault: modelData === ""
                readonly property bool isCurrent: modelData === picker.current
                readonly property string label: isDefault ? Tr.t("系统默认") : modelData

                width: list.width
                height: 40
                color: isCurrent ? Tokens.accentSoft
                     : hover.containsMouse ? Tokens.surface2 : "transparent"

                Text {
                    anchors.left: parent.left
                    anchors.leftMargin: 18
                    anchors.right: mark.visible ? mark.left : parent.right
                    anchors.rightMargin: mark.visible ? 10 : 18
                    anchors.verticalCenter: parent.verticalCenter
                    text: item.label
                    // 按字体本身绘制；系统默认项用界面字体，避免看起来像坏掉
                    font.family: item.isDefault ? Tokens.uiFont : item.modelData
                    font.pixelSize: 15
                    color: item.isCurrent ? Tokens.accent : Tokens.ink
                    elide: Text.ElideRight
                }

                Icon {
                    id: mark
                    visible: item.isCurrent
                    anchors.right: parent.right
                    anchors.rightMargin: 16
                    anchors.verticalCenter: parent.verticalCenter
                    name: "check"
                    size: 16
                    color: Tokens.accent
                }

                MouseArea {
                    id: hover
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        picker.current = item.modelData;
                        picker.picked(item.modelData);
                        picker.close();
                    }
                }
            }
        }

        // ---- 底部：导入 ----
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Tokens.line
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.topMargin: 10
            Layout.bottomMargin: 12
            spacing: 10

            Btn {
                text: Tr.t("导入字体…")
                size: "sm"
                variant: "sec"
                onClicked: fontDialog.open()
            }

            Text {
                Layout.fillWidth: true
                text: picker.status
                font.family: Tokens.uiFont
                font.pixelSize: 11
                color: picker.statusIsError ? Tokens.danger : Tokens.ink3
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignRight
            }
        }
    }

    AppFileDialog {
        id: fontDialog
        title: Tr.t("导入字体文件")
        fileMode: AppFileDialog.OpenFile
        nameFilters: [Tr.t("字体文件 (*.ttf *.otf *.ttc)"), Tr.t("所有文件 (*)")]
        onAccepted: picker.importFile(selectedFile)
    }
}
