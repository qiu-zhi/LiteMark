#pragma once

#include <QColor>
#include <QLineF>
#include <QPainterPath>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

class QPainter;

namespace LiteMark {

// Mermaid 图表的配色（由预览侧主题注入，跟随深浅色 / 墨水屏）。
struct MermaidTheme {
    QColor text;
    QColor muted;
    QColor edge;
    QColor nodeFill;
    QColor nodeBorder;
    QColor background;
    QColor accent;
};

// 原生 Mermaid 子集：解析 + 布局 + QPainter 绘制，不依赖任何第三方库。
//
// 当前支持：
//   - flowchart / graph：TD/TB/BT/LR/RL、常见节点形状、链式边/多节点 &、边标签、subgraph 分组
//   - sequenceDiagram：参与者、消息、自消息、Note、loop/alt/opt 等块框
//   - classDiagram：类框（属性/方法）、继承/组合/聚合/关联/依赖关系
//   - stateDiagram(-v2)：状态、开始/结束点、迁移与事件标签
//   - erDiagram：实体（属性）与关系基数连线
//   - pie：饼图 + 图例
//   - gantt：任务条、分组、里程碑
//   - mindmap / timeline / journey / gitGraph / quadrantChart / requirementDiagram
//   - sankey-beta / xychart-beta
// 不支持的语法返回 nullptr，*error 给出原因，调用方应降级为普通代码块显示。
class MermaidDiagram
{
public:
    enum Shape {
        ShapeRect = 0,
        ShapeRound,
        ShapeStadium,
        ShapeDiamond,
        ShapeCircle,
        ShapeHexagon,
        ShapeSubroutine,
        ShapeDatabase,
        ShapeParallelogram,
        ShapeClass,
        ShapeEntity,
        ShapeDot,       // 状态图起点（实心圆）
        ShapeDotRing    // 状态图终点（圆环）
    };
    enum EdgeStyle { EdgeSolid = 0, EdgeDotted, EdgeThick };
    enum EdgeHead {
        HeadNone = 0,
        HeadArrow = 1,          // 实心箭头
        HeadTriangle = 2,       // 空心三角（继承/实现）
        HeadDiamond = 3,        // 实心菱形（组合）
        HeadDiamondHollow = 4,  // 空心菱形（聚合）
        HeadCrow = 5,           // 保留枚举值（ER 基数现由 erHeadCode / erTailCode 绘制）
        HeadBar = 6
    };

    struct NodeDraw {
        QRectF rect;
        Shape shape = ShapeRect;
        QString label;
        QStringList detail;     // 类成员 / ER 属性
        qreal titleH = 0;       // 类框 / 实体框标题区高度
    };
    struct EdgeDraw {
        QPainterPath path;
        QPointF tip;            // 主箭头尖端（path 终点）
        QPointF dir;            // 主箭头方向（单位向量，指向箭头尖端）
        EdgeStyle style = EdgeSolid;
        int head = HeadArrow;
        QString label;
        QRectF labelRect;
        // 尾端符号（ER 图左端基数 / 类图 headAtSource 箭头等）。tailHead 为 HeadNone 时不绘制。
        QPointF tailTip;
        QPointF tailDir;        // 指向尾端箭头尖端的单位向量
        int tailHead = HeadNone;
        int erTailCode = 0;     // ER 尾端（源框）基数编码：1=恰好一 2=零或一 3=一或多 4=零或多
        int erHeadCode = 0;     // ER 主端（目标框）基数编码，取值同上
    };
    struct BoxDraw {
        QRectF rect;
        QString text;
        int style = 0;          // 0=participant 1=note 2=块框（loop/alt…）
    };
    struct GroupDraw {
        QRectF rect;
        QString title;
    };
    struct TextDraw {
        QRectF rect;
        QString text;
        int role = 0;           // 0=正文 1=次要 2=加粗标题 3=强调
        int align = 0;          // Qt::Alignment 位
        qreal sizeScale = 1.0;
    };
    struct BarDraw {
        QRectF rect;
        int slot = 0;           // 调色板槽位
        bool milestone = false;
    };
    struct SliceDraw {
        QPainterPath path;
        int slot = 0;
    };
    struct BandDraw {
        QPainterPath path;
        int slot = 0;
    };

    // 解析并排版。失败返回 nullptr，*error 给出原因。
    static std::shared_ptr<const MermaidDiagram> build(const QString &source,
                                                      const QString &fontFamily,
                                                      int pixelSize,
                                                      qreal maxWidth,
                                                      QString *error = nullptr);

    // 排版后的显示尺寸（已按 maxWidth 等比缩小）。
    QSizeF size() const
    {
        return QSizeF(m_naturalSize.width() * m_scale, m_naturalSize.height() * m_scale);
    }
    bool ok() const { return m_error.isEmpty(); }
    QString error() const { return m_error; }
    QString kindName() const { return m_kind; }

    // topLeft 为左上角（组件坐标），内部按 m_scale 缩放。
    void paint(QPainter *p, const QPointF &topLeft, const MermaidTheme &theme) const;

    // 以下为排版结果数据（由本文件内的构建函数填写）
    QSizeF m_naturalSize;
    qreal m_scale = 1.0;
    int m_fontPx = 13;
    QString m_fontFamily;
    QString m_kind;
    QString m_error;

    QVector<NodeDraw> m_nodes;
    QVector<EdgeDraw> m_edges;
    QVector<BoxDraw> m_boxes;
    QVector<GroupDraw> m_groups;
    QVector<TextDraw> m_texts;
    QVector<BarDraw> m_bars;
    QVector<SliceDraw> m_slices;
    QVector<BandDraw> m_bands;
    // 第二项 = 是否虚线（时序图生命线 / 甘特网格）
    QVector<QPair<QLineF, bool>> m_lines;
};

} // namespace LiteMark