import QtQuick 2.15
import QtQuick.Shapes 1.15
import LiteMark
import "IconData.js" as Data

// 线性图标：把设计稿的 SVG path 直接交给 Shape 渲染。
// 用 Shape 而非 Image+MultiEffect：矢量任意 DPI、颜色可绑、不开 FBO。
Item {
    id: root

    property string name: ""
    property color color: Tokens.ink2
    property real size: 20

    implicitWidth: size
    implicitHeight: size

    readonly property var _d: Data.shapes(name)

    function _path(i) { return i < _d.length ? _d[i][0] : "" }
    function _fill(i) { return i < _d.length ? _d[i][1] : false }
    function _sw(i) { return i < _d.length ? _d[i][2] : 1.6 }

    Shape {
        id: shape
        width: 24
        height: 24
        scale: root.size / 24
        transformOrigin: Item.TopLeft
        asynchronous: false
        // 默认走非抗锯齿的几何渲染器，小尺寸下线条发毛；
        // 曲线渲染器 + 抗锯齿让任意尺寸都保持干净（Qt6 显式指定，Qt5 无此属性）。
        antialiasing: true
        Component.onCompleted: {
            if (shape.preferredRendererType !== undefined)
                shape.preferredRendererType = Shape.CurveRenderer
        }

        // Shape 的子项只能是 ShapePath，不能放 Repeater/Item。
        // 现有图标最多 5 段路径，这里保持 5 条显式 ShapePath。
        ShapePath {
            strokeColor: root._fill(0) ? "transparent" : root.color
            fillColor: root._fill(0) ? root.color : "transparent"
            strokeWidth: root._sw(0)
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: root._path(0) }
        }
        ShapePath {
            strokeColor: root._fill(1) ? "transparent" : root.color
            fillColor: root._fill(1) ? root.color : "transparent"
            strokeWidth: root._sw(1)
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: root._path(1) }
        }
        ShapePath {
            strokeColor: root._fill(2) ? "transparent" : root.color
            fillColor: root._fill(2) ? root.color : "transparent"
            strokeWidth: root._sw(2)
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: root._path(2) }
        }
        ShapePath {
            strokeColor: root._fill(3) ? "transparent" : root.color
            fillColor: root._fill(3) ? root.color : "transparent"
            strokeWidth: root._sw(3)
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: root._path(3) }
        }
        ShapePath {
            strokeColor: root._fill(4) ? "transparent" : root.color
            fillColor: root._fill(4) ? root.color : "transparent"
            strokeWidth: root._sw(4)
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: root._path(4) }
        }
    }
}
