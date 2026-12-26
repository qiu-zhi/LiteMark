import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import LiteMark
// 轻量下拉菜单。
// items: [{ text, icon, shortcut, action, danger, enabled }] 或 { separator: true }
//
// 菜单项自己带快捷键文字（右对齐），但**不负责注册快捷键**：
// Shortcut 统一放在 Main.qml，菜单只做展示，避免同一个动作被绑两次。
//
// 交互（悬停高亮 + 点击执行）由整块菜单共用的一个 MouseArea 按鼠标 y 坐标算下标，
// 不放在每个 delegate 的 MouseArea.containsMouse 上：Qt 5.15 的 Popup 在"用鼠标
// 点击按钮打开"的那一帧里，delegate 还没排好位置（全叠在 y=0），逐项 MouseArea
// 会一起收到 hover 进入并把 containsMouse 卡在 true —— 第一次打开菜单整列都高亮，
// 而且点条目不触发（delegate 的 required modelData 在 Qt5 下丢了函数成员）。
Popup {
    id: pop

    property var items: []
    property int itemWidth: 330
    // 菜单项的高度。右键菜单项很多时（源码编辑区）会按窗口高度压扁，
    // 免得菜单下半截被窗口裁掉。
    property int itemHeight: 32

    // 自检入口：按菜单项文字触发真实菜单项（不依赖鼠标）。
    function triggerItem(text) {
        for (let i = 0; i < items.length; ++i) {
            const it = items[i];
            if (!it || it.separator || it.text !== text)
                continue;
            if (it.enabled === false)
                return false;
            if (typeof it.action === "function") {
                pop.close();
                it.action();
                return true;
            }
            return false;
        }
        return false;
    }

    width: itemWidth
    padding: 6
    modal: false
    focus: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    // Qt 5.15 的 Popup 打开的第一帧里 contentItem 还没挪到弹出位置，此时收到的 hover
    // 坐标是按 (0,0) 算的（会误命中第一项）。打开完成后清一次悬停下标，只认之后的
    // 真实鼠标移动。
    onAboutToShow: content.hoverIndex = -1
    onOpened: Qt.callLater(function() { content.hoverIndex = -1 })
    background: Rectangle {
        color: Tokens.surface
        radius: Tokens.rL
        border.width: 1
        border.color: Tokens.line2
    }

    contentItem: Item {
        id: content
        implicitWidth: column.implicitWidth
        implicitHeight: column.implicitHeight

        // 当前悬停的条目下标（-1 = 没有）。只由下面这一个 MouseArea 维护。
        property int hoverIndex: -1

        function indexAtY(y) {
            let cy = 0;
            for (let i = 0; i < pop.items.length; ++i) {
                const it = pop.items[i];
                const h = (it && it.separator === true) ? 9 : pop.itemHeight;
                if (y >= cy && y < cy + h)
                    return (it && it.separator === true) ? -1 : i;
                cy += h + 2;   // 与 Column.spacing 一致
            }
            return -1;
        }

        function itemAt(index) {
            return (index >= 0 && index < pop.items.length) ? pop.items[index] : null;
        }

        function usableAt(index) {
            const it = itemAt(index);
            return !!it && it.separator !== true && it.enabled !== false;
        }

        function activate(index) {
            if (!usableAt(index))
                return;
            const it = itemAt(index);
            pop.close();
            // 从 pop.items 里取动作，不读 delegate 的 modelData：
            // Qt 5.15 把 JS 数组模型转成 modelData 时会丢掉函数成员。
            if (typeof it.action === "function")
                it.action();
        }

        Column {
            id: column
            spacing: 2

            Repeater {
                model: pop.items
                delegate: Item {
                    id: entry
                    required property var modelData
                    required property int index

                    readonly property bool isSep: modelData.separator === true
                    readonly property bool usable: !isSep && modelData.enabled !== false
                    readonly property bool hot: content.hoverIndex === index && usable

                    width: pop.availableWidth
                    height: isSep ? 9 : pop.itemHeight

                    // 分隔线
                    Rectangle {
                        visible: entry.isSep
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.leftMargin: 8
                        anchors.rightMargin: 8
                        height: 1
                        color: Tokens.line2
                        opacity: 0.7
                    }

                    Rectangle {
                        visible: !entry.isSep
                        anchors.fill: parent
                        radius: 7
                        opacity: entry.usable ? 1 : 0.4
                        color: entry.hot
                               ? (entry.modelData.danger ? Tokens.surface2 : Tokens.accentSoft)
                               : "transparent"

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 8

                            Icon {
                                visible: entry.modelData.icon !== undefined && entry.modelData.icon !== ""
                                name: entry.modelData.icon !== undefined ? entry.modelData.icon : ""
                                size: 16
                                color: entry.modelData.danger ? Tokens.danger : Tokens.ink2
                            }

                            Text {
                                // minimumWidth 必须显式给 0：Layout 默认拿 implicitWidth
                                // 当最小宽，长条目会把右侧快捷键顶出菜单边界（被裁掉半个字）。
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: entry.modelData.text !== undefined ? entry.modelData.text : ""
                                font.family: Tokens.uiFont
                                font.pixelSize: 13
                                color: entry.modelData.danger ? Tokens.danger : Tokens.ink
                                elide: Text.ElideRight
                            }

                            Text {
                                visible: entry.modelData.shortcut !== undefined
                                         && entry.modelData.shortcut !== ""
                                text: entry.modelData.shortcut !== undefined ? entry.modelData.shortcut : ""
                                // 快捷键文字不能被压窄："Ctrl+Shift+[" 少一个字就变成别的键了
                                Layout.minimumWidth: visible ? implicitWidth : 0
                                Layout.preferredWidth: visible ? implicitWidth : 0
                                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                                font.family: Tokens.uiFont
                                font.pixelSize: 11
                                color: Tokens.ink4
                                font.letterSpacing: 0.3
                            }

                            Icon {
                                visible: entry.modelData.checked === true
                                name: "check"
                                size: 14
                                color: Tokens.accent
                                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                            }
                        }
                    }
                }
            }
        }

        MouseArea {
            id: pointer
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton
            cursorShape: content.usableAt(content.hoverIndex) ? Qt.PointingHandCursor : Qt.ArrowCursor
            onEntered: {
                if (pop.opened)
                    content.hoverIndex = content.indexAtY(pointer.mouseY);
            }
            onPositionChanged: {
                if (pop.opened)
                    content.hoverIndex = content.indexAtY(pointer.mouseY);
            }
            onExited: content.hoverIndex = -1
            onCanceled: content.hoverIndex = -1
            onClicked: content.activate(content.indexAtY(pointer.mouseY))
        }
    }
}