import QtQuick 2.15
import LiteMark
// 品牌标识：深墨蓝圆角底 + 青绿渐变字母 M + 折角文档页（页面内带 > 符号）。
// 直接用处理好的应用图标（qml/icons/app_icon.png），和 exe、任务栏、
// 桌面快捷方式、安卓桌面图标保持同一张图，不再另画矢量版本。
Item {
    id: logo

    property real size: 48

    implicitWidth: size
    implicitHeight: size

    Image {
        anchors.fill: parent
        source: "../icons/app_icon.png"
        fillMode: Image.PreserveAspectFit
        smooth: true
        mipmap: true
        // 图标是设计稿缩出来的位图，小尺寸（工具栏 18px）也要清晰
        sourceSize.width: Math.max(64, Math.ceil(logo.size * 2))
        sourceSize.height: Math.max(64, Math.ceil(logo.size * 2))
    }
}