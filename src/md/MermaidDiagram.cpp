#include "MermaidDiagram.h"

#include "app/I18n.h"

#include <QDate>
#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QPainter>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <functional>

namespace LiteMark {
namespace {

// ---------------------------------------------------------------------------
// 文本 / 几何工具
// ---------------------------------------------------------------------------

QString normalizeLabel(const QString &s)
{
    QString t = s.trimmed();
    if (t.size() >= 2 && t.startsWith(QLatin1Char('"')) && t.endsWith(QLatin1Char('"')))
        t = t.mid(1, t.size() - 2).trimmed();
    t.replace(QLatin1String("<br/>"), QLatin1String("\n"), Qt::CaseInsensitive);
    t.replace(QLatin1String("<br>"), QLatin1String("\n"), Qt::CaseInsensitive);
    return t.trimmed();
}

QString stripQuotes(const QString &s)
{
    QString t = s.trimmed();
    if (t.size() >= 2 && t.startsWith(QLatin1Char('"')) && t.endsWith(QLatin1Char('"')))
        t = t.mid(1, t.size() - 2).trimmed();
    return t;
}

QSizeF measureLabel(const QString &text, const QFontMetricsF &fm, qreal maxWidth = 220)
{
    const QStringList lines = text.split(QLatin1Char('\n'));
    qreal w = 0;
    qreal h = 0;
    for (const QString &ln : lines) {
        w = qMax(w, fm.horizontalAdvance(ln));
        h += fm.lineSpacing();
    }
    if (lines.size() == 1 && maxWidth > 0 && w > maxWidth) {
        const QRectF br = fm.boundingRect(QRectF(0, 0, maxWidth, 1e6),
                                          Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, text);
        w = qMin(maxWidth, br.width());
        h = br.height();
    }
    if (h <= 0)
        h = fm.height();
    return QSizeF(qMax<qreal>(1, w), qMax<qreal>(1, h));
}

QPointF normalized(const QPointF &v)
{
    const qreal len = std::hypot(v.x(), v.y());
    if (len < 1e-6)
        return QPointF(0, 1);
    return QPointF(v.x() / len, v.y() / len);
}

// 根据节点形状 + 文本量出节点尺寸。detail 仅类图 / ER 使用。
QSizeF measureNodeSize(const QString &label, int shape, const QStringList &detail,
                       const QFont &font, const QFontMetricsF &fm, qreal *titleH = nullptr)
{
    const QSizeF ts = measureLabel(label, fm, 200);
    const qreal lh = fm.lineSpacing();
    if (shape == 9 || shape == 10) { // ShapeClass / ShapeEntity
        QFont bold = font;
        bold.setBold(true);
        const QFontMetricsF bfm(bold);
        // 类图 / ER 的标题与属性行都是单行绘制，测量时不能折行，否则大字号下会被截断
        qreal w = measureLabel(label, bfm, 0).width();
        qreal detailH = 0;
        QFont df = font;
        df.setPixelSize(qMax(9, font.pixelSize() - 1));
        const QFontMetricsF dfm(df);
        for (const QString &d : detail)
            w = qMax(w, measureLabel(d, dfm, 0).width());
        const qreal th = lh + 10;
        if (!detail.isEmpty())
            detailH = detail.size() * dfm.lineSpacing() + 12;
        if (titleH)
            *titleH = th;
        // 左右各留 22px：应用内字体与测量字体偶有细微差异，避免属性行被裁切
        return QSizeF(qMax<qreal>(w + 44, 96), th + detailH);
    }
    qreal w = 0;
    qreal h = 0;
    switch (shape) {
    case 3: // diamond
        w = qMax<qreal>(ts.width() * 1.8 + 24, 72);
        h = qMax<qreal>(ts.height() * 1.9 + 14, 44);
        break;
    case 4: { // circle
        const qreal d = qMax(ts.width(), ts.height()) + 28;
        w = h = qMax<qreal>(d, 48);
        break;
    }
    case 5: // hexagon
        w = ts.width() + 46;
        h = ts.height() + 16;
        break;
    case 2: // stadium
        w = ts.width() + 36;
        h = ts.height() + 16;
        break;
    case 7: // database
        w = ts.width() + 28;
        h = ts.height() + 26;
        break;
    case 6: // subroutine
        w = ts.width() + 38;
        h = ts.height() + 16;
        break;
    case 1: // round
        w = ts.width() + 30;
        h = ts.height() + 16;
        break;
    case 8: // parallelogram
        w = ts.width() + 46;
        h = ts.height() + 16;
        break;
    case 11: // dot
    case 12: // dot ring
        return QSizeF(18, 18);
    default:
        w = ts.width() + 28;
        h = ts.height() + 16;
        break;
    }
    return QSizeF(qMax<qreal>(w, 44), qMax<qreal>(h, 32));
}

// ---------------------------------------------------------------------------
// 通用分层布局（flowchart / class / state / er 共用）
// ---------------------------------------------------------------------------

struct GNode {
    QString id;
    QString label;
    int shape = 0;
    QStringList detail;
    qreal titleH = 0;
    QSizeF size;
    QPointF pos;
    int rank = 0;
    int order = 0;
};

struct GEdge {
    int from = 0;
    int to = 0;
    QString label;
    int style = 0;
    int head = 1;
    bool headAtSource = false;
    bool back = false;
    int tailHead = 0;       // 源端符号（MermaidDiagram::HeadNone=0 时不画）
    int erHeadCode = 0;     // ER 主端基数编码（非 0 优先于 head 绘制）
    int erTailCode = 0;     // ER 尾端基数编码
    bool mergeJoin = false; // 类图多路汇流合并的子边（隐藏各自的末端小箭头）
};

struct GGroup {
    QString id;
    QString title;
    QVector<int> nodes;
};

QPointF anchorOnRect(const QRectF &r, const QPointF &dir);

// 射线（起点 c，方向 dir）与多边形轮廓的交点
QPointF rayPolygonIntersect(const QPointF &c, const QPointF &dir, const QPolygonF &poly)
{
    qreal bestT = -1;
    for (int i = 0; i < poly.size(); ++i) {
        const QPointF a = poly.at(i);
        const QPointF b = poly.at((i + 1) % poly.size());
        const QPointF e = b - a;
        const qreal denom = dir.x() * e.y() - dir.y() * e.x();
        if (qAbs(denom) < 1e-9)
            continue;
        const QPointF ac = a - c;
        const qreal t = (ac.x() * e.y() - ac.y() * e.x()) / denom;
        const qreal u = (ac.x() * dir.y() - ac.y() * dir.x()) / denom;
        if (t >= 0 && u >= -1e-6 && u <= 1.0 + 1e-6)
            bestT = (bestT < 0) ? t : qMax(bestT, t);
    }
    if (bestT < 0)
        return c;
    return c + dir * bestT;
}

QPolygonF diamondOutline(const QRectF &r)
{
    const QPointF c = r.center();
    QPolygonF poly;
    poly << QPointF(c.x(), r.top()) << QPointF(r.right(), c.y())
         << QPointF(c.x(), r.bottom()) << QPointF(r.left(), c.y());
    return poly;
}

QPointF anchorOnShape(const MermaidDiagram::NodeDraw &nd, const QPointF &dir)
{
    if (nd.shape == MermaidDiagram::ShapeDiamond) {
        QPointF d = dir;
        if (qFuzzyIsNull(d.x()) && qFuzzyIsNull(d.y()))
            d = QPointF(1, 0);
        return rayPolygonIntersect(nd.rect.center(), d, diamondOutline(nd.rect));
    }
    return anchorOnRect(nd.rect, dir);
}

QPointF anchorOnRect(const QRectF &r, const QPointF &dir)
{
    // 从中心沿 dir 射线求与矩形边界的真实交点（斜向方向也要落在边上，不能退回中心）
    const QPointF c = r.center();
    const qreal dx = dir.x();
    const qreal dy = dir.y();
    if (qFuzzyIsNull(dx) && qFuzzyIsNull(dy))
        return c;
    qreal t = 1e18;
    if (!qFuzzyIsNull(dx))
        t = qMin(t, (dx > 0 ? (r.right() - c.x()) : (r.left() - c.x())) / dx);
    if (!qFuzzyIsNull(dy))
        t = qMin(t, (dy > 0 ? (r.bottom() - c.y()) : (r.top() - c.y())) / dy);
    if (t > 1e17 || t < 0)
        t = 0;
    return c + QPointF(dx, dy) * t;
}

// 符号在线上的长度（用于标签避让净空区）
qreal symbolLength(int head, int erCode)
{
    switch (erCode) {
    case 1: return 16.0; // || 外竖线 d=15 + 余量
    case 2: return 29.5; // |o 圆圈圆心 23 + 半径 5.5 + 余量
    case 3: return 29.0; // |{ 外竖线 d=25 + 余量
    case 4: return 34.5; // o{ 圆圈圆心 28 + 半径 5.5 + 余量
    default: break;
    }
    switch (head) {
    case MermaidDiagram::HeadTriangle: return 14.0;
    case MermaidDiagram::HeadDiamond:
    case MermaidDiagram::HeadDiamondHollow: return 17.0;
    case MermaidDiagram::HeadArrow: return 12.0;
    default: return 0.0;
    }
}

void layoutGraph(std::shared_ptr<MermaidDiagram> &out, QVector<GNode> &nodes, QVector<GEdge> &edges,
                 QVector<GGroup> &groups, const QString &dir, const QFont &font, const QFontMetricsF &fm,
                 qreal maxWidth, bool allowMerge = false, bool isEr = false)
{
    const int n = int(nodes.size());
    QVector<QVector<int>> outEdges(n);
    for (int i = 0; i < int(edges.size()); ++i) {
        if (edges[i].from == edges[i].to)
            edges[i].back = true;
        else
            outEdges[edges[i].from].append(i);
    }

    // 1) DFS 找回边（成环的边不参与分层）
    QVector<int> color(n, 0);
    std::function<void(int)> dfs = [&](int u) {
        color[u] = 1;
        for (int ei : outEdges[u]) {
            const int v = edges[ei].to;
            if (color[v] == 1)
                edges[ei].back = true;
            else if (color[v] == 0)
                dfs(v);
        }
        color[u] = 2;
    };
    for (int i = 0; i < n; ++i)
        if (color[i] == 0)
            dfs(i);

    // 2) 最长路定层（Kahn 拓扑序）
    QVector<int> indeg(n, 0);
    for (const GEdge &e : edges)
        if (!e.back)
            indeg[e.to]++;
    QVector<int> queue;
    for (int i = 0; i < n; ++i)
        if (indeg[i] == 0)
            queue.append(i);
    int head = 0;
    while (head < queue.size()) {
        const int u = queue.at(head++);
        for (int ei : outEdges[u]) {
            const GEdge &e = edges.at(ei);
            if (e.back)
                continue;
            nodes[e.to].rank = qMax(nodes[e.to].rank, nodes[u].rank + 1);
            if (--indeg[e.to] == 0)
                queue.append(e.to);
        }
    }

    int maxRank = 0;
    for (const GNode &gn : nodes)
        maxRank = qMax(maxRank, gn.rank);
    QVector<QVector<int>> layers(maxRank + 1);
    for (int i = 0; i < n; ++i)
        layers[nodes[i].rank].append(i);

    // 3) 层内顺序：重心法扫几遍，减少交叉
    for (int k = 0; k < layers[0].size(); ++k)
        nodes[layers[0].at(k)].order = k;
    auto reorder = [&](QVector<int> &layer, const QHash<int, qreal> &key) {
        std::stable_sort(layer.begin(), layer.end(), [&](int a, int b) {
            const bool ha = key.contains(a);
            const bool hb = key.contains(b);
            if (ha != hb)
                return ha;
            if (!ha)
                return nodes[a].order < nodes[b].order;
            if (!qFuzzyCompare(key.value(a) + 1.0, key.value(b) + 1.0))
                return key.value(a) < key.value(b);
            return nodes[a].order < nodes[b].order;
        });
        for (int k = 0; k < layer.size(); ++k)
            nodes[layer.at(k)].order = k;
    };
    for (int sweep = 0; sweep < 4; ++sweep) {
        for (int r = 1; r <= maxRank; ++r) {
            QVector<int> &layer = layers[r];
            QHash<int, qreal> key;
            for (int idx : layer) {
                qreal sum = 0;
                int cnt = 0;
                for (const GEdge &e : edges) {
                    if (e.back || e.to != idx || nodes[e.from].rank != r - 1)
                        continue;
                    sum += nodes[e.from].order;
                    ++cnt;
                }
                if (cnt > 0)
                    key.insert(idx, sum / cnt);
            }
            reorder(layer, key);
        }
        for (int r = maxRank - 1; r >= 0; --r) {
            QVector<int> &layer = layers[r];
            QHash<int, qreal> key;
            for (int idx : layer) {
                qreal sum = 0;
                int cnt = 0;
                for (const GEdge &e : edges) {
                    if (e.back || e.from != idx || nodes[e.to].rank != r + 1)
                        continue;
                    sum += nodes[e.to].order;
                    ++cnt;
                }
                if (cnt > 0)
                    key.insert(idx, sum / cnt);
            }
            reorder(layer, key);
        }
    }

    const bool horizontal = (dir == QLatin1String("LR") || dir == QLatin1String("RL"));
    // 层间距随字号放大，给边标签与箭头留出呼吸空间；层内节点间距也略放宽
    // ER 图两端都要画基数符号（乌鸦脚+圆圈），层间距放宽给符号和标签留足空间
    const qreal rankGap = isEr ? qMax<qreal>(100, fm.lineSpacing() * 2.0 + 52)
                              : qMax<qreal>(64, fm.lineSpacing() * 2.0 + 20);
    const qreal nodeGap = qMax<qreal>(30, fm.lineSpacing() * 1.2);

    // 4) 定位（先按 TD/LR 正向坐标算，再镜像出 BT/RL）
    qreal maxCross = 0;
    QVector<qreal> crossTotal(maxRank + 1, 0);
    for (int r = 0; r <= maxRank; ++r) {
        qreal total = 0;
        for (int k = 0; k < layers[r].size(); ++k) {
            const GNode &gn = nodes[layers[r].at(k)];
            total += horizontal ? gn.size.height() : gn.size.width();
            if (k > 0)
                total += nodeGap;
        }
        crossTotal[r] = total;
        maxCross = qMax(maxCross, total);
    }
    qreal along = 0;
    for (int r = 0; r <= maxRank; ++r) {
        qreal thickness = 0;
        for (int idx : layers[r]) {
            const GNode &gn = nodes[idx];
            thickness = qMax(thickness, horizontal ? gn.size.width() : gn.size.height());
        }
        qreal cross = (maxCross - crossTotal[r]) / 2.0;
        for (int idx : layers[r]) {
            GNode &gn = nodes[idx];
            if (horizontal) {
                gn.pos = QPointF(along + (thickness - gn.size.width()) / 2.0, cross);
                cross += gn.size.height() + nodeGap;
            } else {
                gn.pos = QPointF(cross, along + (thickness - gn.size.height()) / 2.0);
                cross += gn.size.width() + nodeGap;
            }
        }
        along += thickness + rankGap;
    }
    qreal naturalW = horizontal ? (along - rankGap) : maxCross;
    qreal naturalH = horizontal ? maxCross : (along - rankGap);

    if (dir == QLatin1String("BT")) {
        for (GNode &gn : nodes)
            gn.pos.setY(naturalH - gn.pos.y() - gn.size.height());
    } else if (dir == QLatin1String("RL")) {
        for (GNode &gn : nodes)
            gn.pos.setX(naturalW - gn.pos.x() - gn.size.width());
    }

    // 5) subgraph 分组框（取成员节点包围盒，嵌套向外扩）
    QVector<QRectF> grects(groups.size());
    QVector<bool> gvalid(groups.size(), false);
    for (int gi = 0; gi < groups.size(); ++gi) {
        QRectF r;
        bool first = true;
        for (int idx : groups[gi].nodes) {
            if (idx < 0 || idx >= n)
                continue;
            const QRectF nr(nodes[idx].pos, nodes[idx].size);
            r = first ? nr : r.united(nr);
            first = false;
        }
        if (!first) {
            grects[gi] = r;
            gvalid[gi] = true;
        }
    }
    // 子分组并入父分组
    for (int pass = 0; pass < 3; ++pass) {
        for (int gi = 0; gi < groups.size(); ++gi) {
            if (!gvalid[gi])
                continue;
            for (int hi = 0; hi < groups.size(); ++hi) {
                if (hi == gi || !gvalid[hi] || groups[hi].nodes.size() >= groups[gi].nodes.size())
                    continue;
                bool subset = true;
                for (int idx : groups[hi].nodes) {
                    if (!groups[gi].nodes.contains(idx)) {
                        subset = false;
                        break;
                    }
                }
                if (subset) {
                    QRectF hr = grects[hi];
                    hr.adjust(-10, -(groups[hi].title.isEmpty() ? 10 : 26), 10, 10);
                    grects[gi] = grects[gi].united(hr);
                }
            }
        }
    }
    QVector<MermaidDiagram::GroupDraw> groupDraws;
    for (int gi = 0; gi < groups.size(); ++gi) {
        if (!gvalid[gi])
            continue;
        QRectF r = grects[gi];
        const qreal topExtra = groups[gi].title.isEmpty() ? 0 : fm.lineSpacing() + 6;
        r.adjust(-14, -(14 + topExtra), 14, 14);
        MermaidDiagram::GroupDraw gd;
        gd.rect = r;
        gd.title = groups[gi].title;
        groupDraws.append(gd);
    }

    // 6) 平移使内容落在正坐标内，并给四周留白
    QRectF bounds;
    bool firstB = true;
    for (const GNode &gn : nodes) {
        const QRectF nr(gn.pos, gn.size);
        bounds = firstB ? nr : bounds.united(nr);
        firstB = false;
    }
    for (const auto &gd : groupDraws)
        bounds = firstB ? gd.rect : bounds.united(gd.rect);
    if (firstB) {
        bounds = QRectF(0, 0, 10, 10);
        firstB = false;
    }
    const qreal pad = 16;
    const QPointF shift(qMax<qreal>(0, pad - bounds.left()), qMax<qreal>(0, pad - bounds.top()));
    for (GNode &gn : nodes)
        gn.pos += shift;
    for (auto &gd : groupDraws)
        gd.rect.translate(shift);
    naturalW = bounds.width() + shift.x() + pad;
    naturalH = bounds.height() + shift.y() + pad;

    out->m_naturalSize = QSizeF(naturalW, naturalH);
    out->m_groups = groupDraws;

    for (const GNode &gn : nodes) {
        MermaidDiagram::NodeDraw nd;
        nd.rect = QRectF(gn.pos, gn.size);
        nd.shape = MermaidDiagram::Shape(gn.shape);
        nd.label = gn.label;
        nd.detail = gn.detail;
        nd.titleH = gn.titleH;
        out->m_nodes.append(nd);
    }

    // 7) 连边：正交折线（圆角过渡）路由，保证两端垂直/水平正贴节点轮廓，不穿中间方框。
    const QPointF fwdAxis = dir == QLatin1String("LR") ? QPointF(1, 0)
                          : dir == QLatin1String("RL") ? QPointF(-1, 0)
                          : dir == QLatin1String("BT") ? QPointF(0, -1)
                                                       : QPointF(0, 1);
    const bool isLR = (dir == QLatin1String("LR") || dir == QLatin1String("RL"));
    QVector<QRectF> nodeRects;
    for (const auto &nd : out->m_nodes)
        nodeRects.append(nd.rect);

    struct SegInfo { QPointF a, b; qreal len; };
    auto buildPolyPath = [](const QVector<QPointF> &pts, QPainterPath *path, QVector<SegInfo> *segs,
                            QVector<QPointF> *cornerVerts) {
        QVector<QPointF> p;
        for (const QPointF &pt : pts) {
            if (!p.isEmpty() && (pt - p.last()).manhattanLength() < 0.5)
                continue;
            if (p.size() >= 2) {
                const QPointF a = p.at(p.size() - 2), b = p.last();
                const bool colX = qAbs(a.x() - b.x()) < 0.5 && qAbs(b.x() - pt.x()) < 0.5;
                const bool colY = qAbs(a.y() - b.y()) < 0.5 && qAbs(b.y() - pt.y()) < 0.5;
                if (colX || colY) {
                    p.last() = pt;
                    continue;
                }
            }
            p.append(pt);
        }
        *segs = QVector<SegInfo>();
        *cornerVerts = p;
        path->clear();
        if (p.isEmpty())
            return;
        path->moveTo(p.first());
        if (p.size() == 1)
            return;
        const qreal rMax = 12.0;
        for (int i = 1; i < p.size() - 1; ++i) {
            const QPointF prev = p.at(i - 1), cur = p.at(i), next = p.at(i + 1);
            const QPointF d1 = cur - prev, d2 = next - cur;
            const qreal l1 = qSqrt(d1.x() * d1.x() + d1.y() * d1.y());
            const qreal l2 = qSqrt(d2.x() * d2.x() + d2.y() * d2.y());
            if (l1 < 1 || l2 < 1) {
                path->lineTo(cur);
                continue;
            }
            const qreal r = qMin<qreal>(rMax, qMin(l1, l2) * 0.4);
            path->lineTo(cur - d1 / l1 * r);
            path->quadTo(cur, cur + d2 / l2 * r);
        }
        path->lineTo(p.last());
        // 分段长度按实际直线部分扣除两端圆角，避免标签跨过圆角盖弯
        for (int i = 0; i < p.size() - 1; ++i) {
            const QPointF a = p.at(i), b = p.at(i + 1);
            SegInfo si;
            si.a = a; si.b = b;
            qreal trimA = 0, trimB = 0;
            if (i > 0) {
                const qreal lPrev = (a - p.at(i - 1)).manhattanLength();
                trimA = qMin<qreal>(12.0, qMin(lPrev, (b - a).manhattanLength()) * 0.4);
            }
            if (i + 2 < p.size()) {
                const qreal lNext = (p.at(i + 2) - b).manhattanLength();
                trimB = qMin<qreal>(12.0, qMin(lNext, (b - a).manhattanLength()) * 0.4);
            }
            const QPointF dirU = (b - a).manhattanLength() > 0.01 ? (b - a) / qSqrt((b - a).x() * (b - a).x() + (b - a).y() * (b - a).y()) : QPointF(0, 0);
            si.a = a + dirU * trimA;
            si.b = b - dirU * trimB;
            si.len = qSqrt((si.b - si.a).x() * (si.b - si.a).x() + (si.b - si.a).y() * (si.b - si.a).y());
            segs->append(si);
        }
    };

    auto segHitsNode = [&](const QPointF &a, const QPointF &b, int skipA, int skipB) -> bool {
        const QRectF segR = QRectF(a, b).normalized();
        for (int ni = 0; ni < nodeRects.size(); ++ni) {
            if (ni == skipA || ni == skipB)
                continue;
            if (segR.intersects(nodeRects.at(ni).adjusted(-6, -6, 6, 6)))
                return true;
        }
        return false;
    };

    struct RouteInfo {
        QVector<QPointF> pts;
        QPointF s, t, outDir, inDir, cp1, cp2;
        bool cubic = false;
        bool sameRankDirect = false; // 同层直连：s->t 方向已定，符号位置按方向修正
        bool isErRoute = false;      // ER 连线：符号必须正对框边，不参与菱形扇形发散
        // 曲线两端沿轴向的直线引出段长度：ER 基数符号（||、|o、|{、o{）都按「tip 沿轴向后退 d 像素」定位，
        // 曲线若在端点附近就拐弯，符号就会离开连线（竖线悬空、乌鸦脚缺中线）。引出段保证符号区始终共轴。
        qreal leadS = 0;
        qreal leadT = 0;
        int fromNode = 0, toNode = 0;
        bool isSelf = false;
    };
    QVector<RouteInfo> routes(edges.size());
    int backLane = 0;

    for (int ei = 0; ei < edges.size(); ++ei) {
        const GEdge &e = edges[ei];
        // 路径方向统一按布局方向 e.from -> e.to 绘制（rank 单调递增），headAtSource 只改变符号画在哪一端。
        // 路径终点始终是「主符号所在的节点」：普通边为 e.to，headAtSource（<|--、*-- 等）为 e.from。
        // 这样所有普通箭头/菱形都画在路径终点 head/ed.dir，箭头方向与曲线末端切线严格一致。
        const int geoFrom = e.headAtSource ? e.to : e.from;
        const int geoTo = e.headAtSource ? e.from : e.to;
        const MermaidDiagram::NodeDraw &nFrom = out->m_nodes.at(geoFrom);
        const MermaidDiagram::NodeDraw &nTo = out->m_nodes.at(geoTo);
        const QRectF rs = nFrom.rect, rt = nTo.rect;
        RouteInfo ri;
        ri.fromNode = geoFrom;
        ri.toNode = geoTo;
        ri.isSelf = (e.from == e.to);

        // travelAx：沿路径行进的主轴方向（离开 geoFrom 框、进入 geoTo 符号框的方向一致）
        const QPointF travelAx = (nodes[geoTo].rank >= nodes[geoFrom].rank) ? fwdAxis : -fwdAxis;
        if (ri.isSelf) {
            // 自环：框上方外侧拱环
            const qreal span = qMin<qreal>(22.0, rs.width() * 0.2);
            const QPointF s(rs.center().x() - span, rs.top());
            const QPointF t(rt.center().x() + span, rt.top());
            const qreal topY = rs.top() - 32.0 - backLane * 6.0;
            ri.s = s; ri.t = t; ri.outDir = QPointF(0, -1); ri.inDir = QPointF(0, 1);
            ri.pts = {s, QPointF(s.x(), topY), QPointF(t.x(), topY), t};
        } else if (e.back || nodes[e.to].rank < nodes[e.from].rank) {
            // 回边：走「源与目标之间左侧干净走廊」的短 U 形，绝不一路拉到全图顶端穿过中间所有方框。
            if (isLR) {
                qreal maxBotAll = -1e9;
                for (int ni = 0; ni < out->m_nodes.size(); ++ni)
                    maxBotAll = qMax(maxBotAll, out->m_nodes.at(ni).rect.bottom());
                const qreal chY = maxBotAll + 28.0 + backLane * 18.0;
                ++backLane;
                QPointF s = anchorOnShape(nFrom, QPointF(0, 1));
                QPointF t = anchorOnShape(nTo, QPointF(0, 1));
                ri.s = s; ri.t = t; ri.outDir = QPointF(0, 1); ri.inDir = QPointF(0, -1);
                ri.pts = {s, QPointF(s.x(), chY), QPointF(t.x(), chY), t};
            } else {
                qreal minLeftAll = 1e9;
                for (int ni = 0; ni < out->m_nodes.size(); ++ni)
                    minLeftAll = qMin(minLeftAll, out->m_nodes.at(ni).rect.left());
                const qreal corrX = minLeftAll - 32.0 - backLane * 20.0;
                ++backLane;
                const QPointF s(rs.left(), rs.center().y() + rs.height() * 0.2);
                const QPointF t(rt.left(), rt.center().y() - rt.height() * 0.1);
                ri.s = s; ri.t = t; ri.outDir = QPointF(-1, 0); ri.inDir = QPointF(1, 0);
                ri.pts = {s, QPointF(corrX, s.y()), QPointF(corrX, t.y()), t};
            }
        } else if (nodes[e.from].rank == nodes[e.to].rank) {
            // 同层并列边：左框右侧出 -> 右框左侧入（正向短连接）
            const bool leftToRight = rt.center().x() >= rs.center().x();
            const QPointF dirH(leftToRight ? 1.0 : -1.0, 0);
            QPointF a = anchorOnShape(nFrom, dirH);
            QPointF b = anchorOnShape(nTo, -dirH);
            ri.cubic = true;
            const qreal dx = qAbs(b.x() - a.x());
            const qreal off = qMax<qreal>(18.0, dx * 0.45);
            ri.s = leftToRight ? a : b;
            ri.t = leftToRight ? b : a;
            ri.cp1 = QPointF(ri.s.x() + off, ri.s.y());
            ri.cp2 = QPointF(ri.t.x() - off, ri.t.y());
            ri.outDir = QPointF(1, 0); ri.inDir = QPointF(1, 0);
            ri.sameRankDirect = true;
            ri.pts = {ri.s, ri.t};
        } else if (qAbs(nodes[e.to].rank - nodes[e.from].rank) == 1 && isEr) {
            // ER 相邻层：两端沿主轴法线出/入框（保证 ER 基数符号端正地贴在框边上，不斜挂）。
            // 若两端连线接近共线则画直线；存在横向偏差则画平滑 S 曲线。
            QPointF s = anchorOnShape(nFrom, travelAx);
            QPointF t = anchorOnShape(nTo, -travelAx);
            if (isLR) {
                s.setY(qBound(rs.top() + rs.height() * 0.3, rt.center().y(), rs.bottom() - rs.height() * 0.3));
                t.setY(qBound(rt.top() + rt.height() * 0.3, s.y(), rt.bottom() - rt.height() * 0.3));
            } else {
                s.setX(qBound(rs.left() + rs.width() * 0.3, rt.center().x(), rs.right() - rs.width() * 0.3));
                t.setX(qBound(rt.left() + rt.width() * 0.3, s.x(), rt.right() - rt.width() * 0.3));
            }
            ri.isErRoute = true;
            ri.s = s; ri.t = t; ri.outDir = travelAx; ri.inDir = travelAx;
            // 共线时（差 < 3px）用直线让 ER 符号完全水平/竖直对齐，否则用「直线引导段 + 平滑 S 曲线」
            const bool aligned = (isLR ? qAbs(s.y() - t.y()) < 3.0 : qAbs(s.x() - t.x()) < 3.0);
            ri.pts = {s, t};
            if (aligned) {
                ri.cubic = false;
                if (isLR) { ri.s.setY(s.y()); ri.t.setY(s.y()); ri.cp1 = QPointF(s.x() + travelAx.x() * 18.0, s.y()); ri.cp2 = QPointF(t.x() - travelAx.x() * 18.0, t.y()); }
            } else {
                ri.cubic = true;
                // 两端各留出一段轴向直线（覆盖该端基数符号的全部长度），曲线只在符号区之外弯折
                const qreal leadS = symbolLength(e.tailHead, e.erTailCode);
                const qreal leadT = symbolLength(e.head, e.erHeadCode);
                ri.leadS = leadS;
                ri.leadT = leadT;
                const QPointF p1 = s + travelAx * leadS;
                const QPointF p2 = t - travelAx * leadT;
                const qreal span = isLR ? qAbs(p2.x() - p1.x()) : qAbs(p2.y() - p1.y());
                const qreal d = qMax<qreal>(8.0, span * 0.45);
                if (isLR) {
                    ri.cp1 = QPointF(p1.x() + travelAx.x() * d, p1.y());
                    ri.cp2 = QPointF(p2.x() - travelAx.x() * d, p2.y());
                } else {
                    ri.cp1 = QPointF(p1.x(), p1.y() + travelAx.y() * d);
                    ri.cp2 = QPointF(p2.x(), p2.y() - travelAx.y() * d);
                }
            }
        } else if (qAbs(nodes[e.to].rank - nodes[e.from].rank) == 1 && !isEr) {
            // 相邻层正向边：平滑 S 曲线，两端沿主轴法线进出方框；终点在符号所在框（geoTo）
            const QPointF outAx = travelAx;
            const QPointF inDir = travelAx;
            const bool aDia = (nFrom.shape == MermaidDiagram::ShapeDiamond);
            const bool bDia = (nTo.shape == MermaidDiagram::ShapeDiamond);
            QPointF a = anchorOnShape(nFrom, outAx);
            QPointF b = anchorOnShape(nTo, -inDir);
            if (isLR) {
                if (!aDia) a.setY(qBound(rs.top() + rs.height() * 0.26, rt.center().y(), rs.bottom() - rs.height() * 0.26));
                if (!bDia) b.setY(qBound(rt.top() + rt.height() * 0.26, a.y(), rt.bottom() - rt.height() * 0.26));
                ri.cubic = true;
                const qreal d = qMax<qreal>(18.0, qAbs(b.x() - a.x()) * 0.45);
                ri.s = a; ri.t = b; ri.cp1 = QPointF(a.x() + outAx.x() * d, a.y()); ri.cp2 = QPointF(b.x() - inDir.x() * d, b.y());
            } else {
                if (!aDia) a.setX(qBound(rs.left() + rs.width() * 0.26, rt.center().x(), rs.right() - rs.width() * 0.26));
                if (!bDia) b.setX(qBound(rt.left() + rt.width() * 0.26, a.x(), rt.right() - rt.width() * 0.26));
                ri.cubic = true;
                const qreal d = qMax<qreal>(18.0, qAbs(b.y() - a.y()) * 0.45);
                ri.s = a; ri.t = b; ri.cp1 = QPointF(a.x(), a.y() + outAx.y() * d); ri.cp2 = QPointF(b.x(), b.y() - inDir.y() * d);
            }
            ri.outDir = outAx; ri.inDir = inDir; ri.pts = {a, b};
        } else {
            // 跨多层跳线（跨 >= 2 层）：垂直出源框底 -> 源下方层间空隙水平移到外侧走廊 -> 走廊垂直下到目标上方层间空隙
            // -> 水平移到目标顶边正上方 -> 垂直向下入目标框顶。任何水平段都严格位于两层方框之间的空隙里，不碰任何方框。
            const bool downFlow = (nodes[e.to].rank > nodes[e.from].rank);
            const QPointF ax = downFlow ? fwdAxis : -fwdAxis;
            QPointF s = anchorOnShape(nFrom, ax);
            QPointF t = anchorOnShape(nTo, -ax); // 取目标框朝向源框一侧的边框点（-ax 指向源框方向）
            const int rLo = qMin(nodes[e.from].rank, nodes[e.to].rank);
            const int rHi = qMax(nodes[e.from].rank, nodes[e.to].rank);
            // 找两端 rank 之外最近的层间空隙：源外侧空隙 yGapS（源所在层紧邻主轴方向的层间间隙）、目标外侧空隙 yGapT
            auto rankTopMin = [&](int rk) {
                qreal m = 1e9;
                for (int ni = 0; ni < out->m_nodes.size(); ++ni)
                    if (nodes[ni].rank == rk) m = qMin(m, out->m_nodes.at(ni).rect.top());
                return m;
            };
            auto rankBotMax = [&](int rk) {
                qreal m = -1e9;
                for (int ni = 0; ni < out->m_nodes.size(); ++ni)
                    if (nodes[ni].rank == rk) m = qMax(m, out->m_nodes.at(ni).rect.bottom());
                return m;
            };
            qreal yGapS, yGapT;
            if (downFlow) {
                // 源从底出：走源所在层下方的层间空隙（源与下一层中间 rank 之间）
                yGapS = (rankBotMax(nodes[e.from].rank) + rankTopMin(qMin(maxRank, nodes[e.from].rank + 1))) * 0.5;
                yGapT = (rankBotMax(qMax(0, nodes[e.to].rank - 1)) + rankTopMin(nodes[e.to].rank)) * 0.5;
            } else {
                yGapS = (rankTopMin(nodes[e.from].rank) + rankBotMax(qMax(0, nodes[e.from].rank - 1))) * 0.5;
                yGapT = (rankTopMin(qMin(maxRank, nodes[e.to].rank + 1)) + rankBotMax(nodes[e.to].rank)) * 0.5;
            }
            // 外侧竖直走廊：走左侧所有方框之外（多条跨层线依次外移 22px 车道），保证走廊竖直段绝无方框
            qreal minLeftAll = 1e9;
            for (int ni = 0; ni < out->m_nodes.size(); ++ni)
                minLeftAll = qMin(minLeftAll, out->m_nodes.at(ni).rect.left());
            const qreal corrX = minLeftAll - 30.0 - (backLane++) * 20.0;

            ri.s = s; ri.t = t; ri.outDir = ax; ri.inDir = ax;
            if (isLR) {
                // LR：源顶出到上侧水平走廊，水平到目标上方，垂直入目标顶
                qreal minTopAll = 1e9;
                for (int ni = 0; ni < out->m_nodes.size(); ++ni)
                    minTopAll = qMin(minTopAll, out->m_nodes.at(ni).rect.top());
                const qreal chY = minTopAll - 26.0 - backLane * 18.0;
                QPointF ss = anchorOnShape(nFrom, QPointF(0, -1));
                QPointF tt = anchorOnShape(nTo, QPointF(0, -1));
                ri.s = ss; ri.t = tt; ri.outDir = QPointF(0, -1); ri.inDir = QPointF(0, -1);
                ri.pts = {ss, QPointF(ss.x(), chY), QPointF(tt.x(), chY), tt};
            } else {
                ri.pts = {s, QPointF(s.x(), yGapS), QPointF(corrX, yGapS),
                          QPointF(corrX, yGapT), QPointF(t.x(), yGapT), t};
            }
        }
        routes[ei] = ri;
    }

    // ER 同源/同目标相邻层连线：在框边均匀错开起点与终点锚点（间距 >= 24px，按目标左右/上下顺序排序避免交叉），
    // 且出框/入框段先沿主轴法线直行一段，保证每个 ER 基数符号都独立贴在各自线段上互不挤压。
    if (isEr) {
        QHash<int, QVector<int>> erOut, erIn;
        for (int ei = 0; ei < edges.size(); ++ei) {
            if (!routes[ei].isErRoute)
                continue;
            erOut[routes[ei].fromNode].append(ei);
            erIn[routes[ei].toNode].append(ei);
        }
        auto spreadAnchors = [&](const QVector<int> &list, bool isStart) {
            if (list.size() < 2)
                return;
            const int nodeIdx = isStart ? routes[list.first()].fromNode : routes[list.first()].toNode;
            const QRectF r = out->m_nodes.at(nodeIdx).rect;
            QVector<int> sorted = list;
            std::sort(sorted.begin(), sorted.end(), [&](int a, int b) {
                const QPointF pa = isStart ? routes[a].t : routes[a].s;
                const QPointF pb = isStart ? routes[b].t : routes[b].s;
                return isLR ? (pa.y() < pb.y()) : (pa.x() < pb.x());
            });
            const int n = sorted.size();
            const qreal span = isLR ? r.height() : r.width();
            const qreal lo = isLR ? r.top() : r.left();
            // 相邻锚点最小间距 38px（容纳 16px 半宽符号互不重叠），不足时优先在框边内均匀撑开
            const qreal step = qMin<qreal>(38.0, span / qMax(1, n - 1));
            const qreal groupSpan = step * (n - 1);
            const qreal firstPos = (isLR ? r.center().y() : r.center().x()) - groupSpan * 0.5;
            for (int k = 0; k < n; ++k) {
                RouteInfo &ri = routes[sorted.at(k)];
                const GEdge &ge = edges.at(sorted.at(k));
                const qreal pos = qBound(lo + 2.0, firstPos + k * step, lo + span - 2.0);
                QPointF ax;
                if (isLR) {
                    if (isStart)
                        ri.s.setY(pos);
                    else
                        ri.t.setY(pos);
                    const qreal dirS = (ri.t.x() >= ri.s.x()) ? 1.0 : -1.0;
                    ax = QPointF(dirS, 0);
                } else {
                    if (isStart)
                        ri.s.setX(pos);
                    else
                        ri.t.setX(pos);
                    const qreal dirS = (ri.t.y() >= ri.s.y()) ? 1.0 : -1.0;
                    ax = QPointF(0, dirS);
                }
                ri.outDir = ax;
                ri.inDir = ax;
                // 与单边一致：两端各留轴向直线引导段，三次贝塞尔只连引导段之间的部分
                ri.leadS = symbolLength(ge.tailHead, ge.erTailCode);
                ri.leadT = symbolLength(ge.head, ge.erHeadCode);
                const QPointF p1 = ri.s + ax * ri.leadS;
                const QPointF p2 = ri.t - ax * ri.leadT;
                const qreal span2 = isLR ? qAbs(p2.x() - p1.x()) : qAbs(p2.y() - p1.y());
                const qreal d = qMax<qreal>(8.0, span2 * 0.45);
                ri.cp1 = p1 + ax * d;
                ri.cp2 = p2 - ax * d;
                // 错开锚点后统一走三次贝塞尔（两端切线严格沿主轴法线），并同步折点数组
                ri.cubic = true;
                ri.pts = {ri.s, ri.t};
            }
        };
        for (auto it = erOut.begin(); it != erOut.end(); ++it)
            spreadAnchors(it.value(), true);
        for (auto it = erIn.begin(); it != erIn.end(); ++it)
            spreadAnchors(it.value(), false);
    }

    // 同源扇形发散：同一节点分出多条相邻层曲线时，起始控制点按各自目标方位散开，
    // 避免多条线平行挤在一起。每条边必须用各自的起点 ri.s 计算：矩形/圆角框的多条出边
    // 锚点本就沿框边错开，若统一拿组内第一条边的起点算，后面的边会先朝反方向拐再折回，
    // 连出多余的 S 形扭动（菱形顶点的多条出边锚点相同，仍会自然呈扇形散开）。
    {
        QHash<int, QVector<int>> outGroups;
        for (int ei = 0; ei < edges.size(); ++ei) {
            if (edges[ei].back || edges[ei].from == edges[ei].to || !routes[ei].cubic
                || routes[ei].sameRankDirect || routes[ei].isErRoute)
                continue;
            outGroups[routes[ei].fromNode].append(ei);
        }
        for (auto it = outGroups.begin(); it != outGroups.end(); ++it) {
            const QVector<int> &list = it.value();
            if (list.size() < 2)
                continue;
            const QPointF outAx = normalized(routes[list.first()].outDir);
            // 按目标在主轴法向上的投影排序：保证扇形展开顺序与目标左右顺序严格一致，不交叉
            const QPointF perpDir = isLR ? QPointF(0, 1) : QPointF(1, 0);
            QVector<int> sorted = list;
            std::sort(sorted.begin(), sorted.end(), [&](int a, int b) {
                const QPointF da = routes[a].t - routes[a].s, db = routes[b].t - routes[b].s;
                return (da.x() * perpDir.x() + da.y() * perpDir.y()) < (db.x() * perpDir.x() + db.y() * perpDir.y());
            });
            for (int k = 0; k < sorted.size(); ++k) {
                RouteInfo &ri = routes[sorted.at(k)];
                const QPointF delta = ri.t - ri.s;
                const qreal dS = qSqrt(delta.x() * delta.x() + delta.y() * delta.y());
                const QPointF toT = dS > 0.01 ? delta / dS : outAx;
                // 起始方向 = 朝向各自目标为主（70%）+ 主轴方向为辅（30%），一出口就朝各自目标散开
                QPointF dir1 = normalized(outAx * 0.3 + toT * 1.0);
                if (dir1.manhattanLength() < 0.1)
                    dir1 = outAx;
                qreal lead = qMax<qreal>(22.0, dS * 0.42);
                // 控制点沿主轴最多推进到目标框的一半，避免横向跨度大时冲过目标再折回
                const qreal along = delta.x() * outAx.x() + delta.y() * outAx.y();
                const qreal dirAlong = dir1.x() * outAx.x() + dir1.y() * outAx.y();
                if (along > 1.0 && dirAlong > 0.01)
                    lead = qMin<qreal>(lead, along * 0.45 / dirAlong);
                ri.cp1 = ri.s + dir1 * lead;
                // 末端严格沿主轴法线进框（箭头垂直入框，不斜擦）；控制点不超过目标框，避免末端回折
                qreal dApproach = qMax<qreal>(16.0, (ri.t - ri.cp1).manhattanLength() * 0.4);
                if (along > 1.0)
                    dApproach = qMin<qreal>(dApproach, qMax<qreal>(0.0, along - lead * dirAlong));
                ri.cp2 = ri.t - outAx * dApproach;
                ri.inDir = outAx;
            }
        }
    }

    // 同目标同类型多入边：类图合并为一条主干 + 一个箭头；其他合并子边不带箭头汇入汇流点
    QVector<int> mergeGroupOf(edges.size(), -1);
    struct MergeGroup {
        int targetNode = -1;
        int head = MermaidDiagram::HeadArrow;
        int style = 0;
        QPointF join, trunkT, dir;
        QVector<int> members;
    };
    QVector<MergeGroup> mergeGroups;
    if (allowMerge) {
        QHash<QString, int> keyToGroup;
        for (int ei = 0; ei < edges.size(); ++ei) {
            const GEdge &e = edges[ei];
            if (e.back || e.from == e.to || e.tailHead != MermaidDiagram::HeadNone || e.head == MermaidDiagram::HeadNone)
                continue;
            const int gFrom = e.headAtSource ? e.to : e.from;
            const int gTo = e.headAtSource ? e.from : e.to;
            if (nodes[gFrom].rank == nodes[gTo].rank)
                continue;
            const QString k = QStringLiteral("%1|%2|%3|%4")
                                  .arg(gTo).arg(e.head).arg(e.style).arg(e.headAtSource ? 1 : 0);
            if (!keyToGroup.contains(k)) {
                keyToGroup.insert(k, int(mergeGroups.size()));
                MergeGroup mg;
                mg.targetNode = gTo;
                mg.head = e.head;
                mg.style = e.style;
                mergeGroups.append(mg);
            }
            const int gi = keyToGroup.value(k);
            mergeGroups[gi].members.append(ei);
            mergeGroupOf[ei] = gi;
        }
        for (int gi = mergeGroups.size() - 1; gi >= 0; --gi) {
            if (mergeGroups[gi].members.size() < 2) {
                for (int ei : mergeGroups[gi].members)
                    mergeGroupOf[ei] = -1;
                mergeGroups.removeAt(gi);
            }
        }
        QVector<int> remap(edges.size(), -1);
        for (int gi = 0; gi < mergeGroups.size(); ++gi) {
            for (int ei : mergeGroups[gi].members)
                remap[ei] = gi;
        }
        mergeGroupOf = remap;

        // 每组从目标框按平均源位置方向引出主干，汇流点距框 36px
        for (MergeGroup &mg : mergeGroups) {
            QRectF targetR = out->m_nodes.at(mg.targetNode).rect;
            QPointF avgS(0, 0);
            for (int ei : mg.members)
                avgS += routes[ei].s;
            avgS /= mg.members.size();
            // axisFromBox：从目标框指向汇流点（外侧）的方向；mg.dir 指向目标框内 = -axisFromBox
            QPointF axisOut = isLR ? QPointF(1, 0) : QPointF(0, 1);
            if (isLR)
                axisOut = (avgS.x() < targetR.center().x()) ? QPointF(-1, 0) : QPointF(1, 0);
            else
                axisOut = (avgS.y() < targetR.center().y()) ? QPointF(0, -1) : QPointF(0, 1);
            mg.trunkT = anchorOnShape(out->m_nodes.at(mg.targetNode), axisOut);
            mg.join = mg.trunkT + axisOut * 32.0;
            mg.dir = -axisOut; // 指向目标框内（箭头朝向目标）
        }
    }

    QVector<QPainterPath> edgePaths;
    QVector<bool> edgeLabelEnabled;

    auto buildOneEdge = [&](const GEdge &e, const QVector<QPointF> &rawPts, int head, int erH, int erT,
                            int tailHead, bool allowLabel, bool isSelfFlag, const RouteInfo *curveRi = nullptr) {
        MermaidDiagram::EdgeDraw ed;
        ed.style = MermaidDiagram::EdgeStyle(e.style);
        ed.head = head;
        ed.erHeadCode = erH;
        ed.erTailCode = erT;
        ed.tailHead = tailHead;
        QVector<SegInfo> segs;
        QVector<QPointF> verts;
        QPointF startOutDir(0, 1), endDir(0, 1);
        if (curveRi && curveRi->cubic) {
            // ER 曲线两端可带轴向直线引导段（leadS / leadT）：路径 = 直段 + 三次贝塞尔 + 直段，
            // 保证基数符号的整段占位（最长约 34px）都落在连线的直线上而不是弯走后的曲线上。
            const QPointF outAx = normalized(curveRi->outDir);
            const QPointF inAx = normalized(curveRi->inDir);
            const QPointF p1 = curveRi->s + outAx * curveRi->leadS;
            const QPointF p2 = curveRi->t - inAx * curveRi->leadT;
            ed.path.moveTo(curveRi->s);
            if (curveRi->leadS > 0.01)
                ed.path.lineTo(p1);
            ed.path.cubicTo(curveRi->cp1, curveRi->cp2, p2);
            if (curveRi->leadT > 0.01)
                ed.path.lineTo(curveRi->t);
            ed.tip = curveRi->t;
            ed.tailTip = curveRi->s;
            endDir = normalized(p2 - curveRi->cp2);
            const QPointF outD = normalized(curveRi->cp1 - p1);
            startOutDir = outD;
            ed.dir = endDir;
            ed.tailDir = -startOutDir;
            // 曲线没有直线段用于压线，标签统一走悬置候选（不与曲线相交）
            segs.clear();
            verts = {curveRi->s, curveRi->t};
        } else {
            buildPolyPath(rawPts, &ed.path, &segs, &verts);
            ed.tip = verts.last();
            ed.tailTip = verts.first();
            for (int i = verts.size() - 2; i >= 0; --i) {
                const QPointF d = verts.at(i + 1) - verts.at(i);
                const qreal L = qSqrt(d.x() * d.x() + d.y() * d.y());
                if (L > 0.5) { endDir = QPointF(d.x() / L, d.y() / L); break; }
            }
            for (int i = 0; i + 1 < verts.size(); ++i) {
                const QPointF d = verts.at(i + 1) - verts.at(i);
                const qreal L = qSqrt(d.x() * d.x() + d.y() * d.y());
                if (L > 0.5) { startOutDir = QPointF(d.x() / L, d.y() / L); break; }
            }
            ed.dir = endDir;
            ed.tailDir = -startOutDir; // 指向源框内部
        }

        // 主符号统一画在路径终点 head/tip/dir（路径已按符号所在端定向）。
        // ER 连线保持贯通画到实体框边：乌鸦脚的中间那条腿就是连线本身，圆圈用背景色填充盖住穿线。

        if (allowLabel)
            ed.label = e.label;
        out->m_edges.append(ed);
        edgeLabelEnabled.append(allowLabel);
        edgePaths.append(ed.path);
        Q_UNUSED(segs); Q_UNUSED(verts);    };

    // 汇流子边
    for (int ei = 0; ei < edges.size(); ++ei) {
        const GEdge &e = edges[ei];
        if (mergeGroupOf[ei] < 0)
            continue;
        const MergeGroup &mg = mergeGroups[mergeGroupOf[ei]];
        const int otherNode = e.headAtSource ? e.to : e.from;
        const QPointF s = anchorOnShape(out->m_nodes.at(otherNode), normalized(mg.join - out->m_nodes.at(otherNode).rect.center()));
        const QPointF j = mg.join;
        QVector<QPointF> pts;
        if (isLR) {
            const qreal mx = s.x() + (j.x() - s.x()) * 0.5;
            pts = (qAbs(s.y() - j.y()) < 2.0) ? QVector<QPointF>{s, j}
                                              : QVector<QPointF>{s, QPointF(mx, s.y()), QPointF(mx, j.y()), j};
        } else {
            const qreal my = s.y() + (j.y() - s.y()) * 0.5;
            pts = (qAbs(s.x() - j.x()) < 2.0) ? QVector<QPointF>{s, j}
                                              : QVector<QPointF>{s, QPointF(s.x(), my), QPointF(j.x(), my), j};
        }
        GEdge ce = e; ce.headAtSource = false;
        buildOneEdge(ce, pts, MermaidDiagram::HeadNone, 0, 0, MermaidDiagram::HeadNone, true, false);
    }

    // 汇流主干（箭头统一画在目标框一端 mg.trunkT，即路径终点）
    for (const MergeGroup &mg : mergeGroups) {
        const GEdge &e0 = edges[mg.members.first()];
        GEdge ce = e0; ce.headAtSource = false;
        buildOneEdge(ce, QVector<QPointF>{mg.join, mg.trunkT}, mg.head, 0, 0, MermaidDiagram::HeadNone, false, false);
    }

    // 普通边
    for (int ei = 0; ei < edges.size(); ++ei) {
        if (mergeGroupOf[ei] >= 0)
            continue;
        const GEdge &e = edges[ei];
        if (routes[ei].sameRankDirect && e.headAtSource) {
            // 同层边源框在右侧：翻转路径为 右 -> 左，使主符号自然落在终点（源框 e.from）
            RouteInfo flipped = routes[ei];
            flipped.s = flipped.t;
            flipped.t = routes[ei].s;
            flipped.cp1 = routes[ei].cp2;
            flipped.cp2 = routes[ei].cp1;
            const qreal spanX = qMax<qreal>(18.0, qAbs(flipped.t.x() - flipped.s.x()) * 0.45);
            flipped.cp1 = QPointF(flipped.s.x() - spanX, flipped.s.y());
            flipped.cp2 = QPointF(flipped.t.x() + spanX, flipped.t.y());
            buildOneEdge(e, flipped.pts, e.head, e.erHeadCode, e.erTailCode, e.tailHead, true, false, &flipped);
        } else {
            buildOneEdge(e, routes[ei].pts, e.head, e.erHeadCode, e.erTailCode, e.tailHead, true,
                         e.from == e.to, routes[ei].cubic ? &routes[ei] : nullptr);
        }
    }

    // 边标签放置（净空居中原则）：
    //   把标签放在「自己连线扣除两端符号占位后的净线段」正中，标签底片（不透明背景色）盖在线上、线段从两侧整齐进出。
    //   只有当净空段不足以容下标签时，才允许沿本线在很小范围（不超过净空段长度）内移动中心避开方框/其它标签；
    //   绝不为「躲避邻线」把标签推到圆圈头顶或压到别的方框边。
    QVector<QRectF> placedLabels;
    QVector<QRectF> labelObstacles;
    for (const auto &nd : out->m_nodes)
        labelObstacles.append(nd.rect.adjusted(-2, -2, 2, 2));
    auto symZoneF = [](const QPointF &p0, const QPointF &d, qreal len) {
        const QPointF in = normalized(d);
        const QPointF a = p0, b = p0 - in * len;
        return QRectF(QPointF(qMin(a.x(), b.x()), qMin(a.y(), b.y())),
                      QPointF(qMax(a.x(), b.x()) + 1, qMax(a.y(), b.y()) + 1)).adjusted(-2, -2, 2, 2);
    };
    QVector<QRectF> allSymObs;
    for (const auto &e : out->m_edges) {
        const qreal hs = symbolLength(e.head, e.erHeadCode);
        const qreal ts = symbolLength(e.tailHead, e.erTailCode);
        if (hs > 0) allSymObs.append(symZoneF(e.tip, e.dir, hs));
        if (ts > 0) allSymObs.append(symZoneF(e.tailTip, e.tailDir, ts));
    }

    QVector<int> labelOrder;
    for (int edi = 0; edi < out->m_edges.size(); ++edi)
        if (edgeLabelEnabled.at(edi) && !out->m_edges.at(edi).label.isEmpty())
            labelOrder.append(edi);
    // 宽标签先占位（它更难挪动），窄标签沿各自连线中段微调避让宽标签，保证每个标签都待在自己的连线上
    std::sort(labelOrder.begin(), labelOrder.end(), [&](int a, int b) {
        return fm.horizontalAdvance(out->m_edges.at(a).label) > fm.horizontalAdvance(out->m_edges.at(b).label);
    });
    for (int edi : labelOrder) {
        MermaidDiagram::EdgeDraw &ed = out->m_edges[edi];
        const QString txt = ed.label;
        if (txt.isEmpty())
            continue;
        const QPainterPath &path = edgePaths.at(edi);
        const qreal L = qMax<qreal>(1.0, path.length());
        QSizeF ls = measureLabel(txt, fm, 160);
        ls += QSizeF(8, 2);

        // 两端符号占用弧长：普通三角 14、菱形 17、箭头 11、ER 符号（圆圈外沿 33）；
        // 端点框缘还有圆角余量，另加 2px 安全边距
        const qreal hOcc = symbolLength(ed.head, ed.erHeadCode) + 3.0;
        const qreal tOcc = symbolLength(ed.tailHead, ed.erTailCode) + 3.0;
        qreal uMin = qBound<qreal>(0.04, tOcc / L, 0.4);
        qreal uMax = qBound<qreal>(0.6, 1.0 - hOcc / L, 0.96);
        if (uMin > uMax) {
            // 线太短两端符号占位重叠：退回 0.35..0.65 中点区
            uMin = 0.35;
            uMax = 0.65;
        }

        auto symZone = [](const QPointF &p0, const QPointF &d, qreal len) {
            const QPointF in = normalized(d);
            const QPointF a = p0, b = p0 - in * len;
            return QRectF(QPointF(qMin(a.x(), b.x()), qMin(a.y(), b.y())),
                          QPointF(qMax(a.x(), b.x()) + 1, qMax(a.y(), b.y()) + 1)).adjusted(-1, -1, 1, 1);
        };
        QVector<QRectF> symObs;
        const qreal hs = symbolLength(ed.head, ed.erHeadCode);
        const qreal ts = symbolLength(ed.tailHead, ed.erTailCode);
        if (hs > 0) symObs.append(symZone(ed.tip, ed.dir, hs));
        if (ts > 0) symObs.append(symZone(ed.tailTip, ed.tailDir, ts));

        auto hitsSymOrBox = [&](const QRectF &r) {
            for (const QRectF &z : symObs) if (r.intersects(z)) return true;
            for (const QRectF &z : allSymObs) if (r.intersects(z)) return true;
            for (const QRectF &ob : labelObstacles) if (r.intersects(ob)) return true;
            return false;
        };
        auto hitsLabel = [&](const QRectF &r) {
            for (const QRectF &ob : placedLabels)
                if (ob.intersects(r.adjusted(-6, -3, 6, 3)))
                    return true;
            return false;
        };
        auto otherWireHits = [&](const QRectF &r) -> int {
            Q_UNUSED(r);
            return 0;
        };

        const qreal uMid = (uMin + uMax) * 0.5;
        // ER 关系名按官方惯例放在连线正上方净空处（不骑线遮断连线、不压两端基数符号），放不下再放下方
        if (isEr) {
            auto touchesOtherWire = [&](const QRectF &r) {
                const QRectF pad = r.adjusted(-4, -4, 4, 4);
                for (int wj = 0; wj < edgePaths.size(); ++wj) {
                    if (wj == edi)
                        continue;
                    for (int k = 0; k <= 60; ++k)
                        if (pad.contains(edgePaths.at(wj).pointAtPercent(k / 60.0)))
                            return true;
                }
                return false;
            };
            bool placedAbove = false;
            for (qreal sgn : {1.0, -1.0}) { // sgn=+1 先试上方，放不下再试下方
                for (int k = 0; k <= 24 && !placedAbove; ++k) {
                    const qreal u = uMid + (k % 2 == 0 ? 1.0 : -1.0) * ((k + 1) / 2) / 24.0 * (uMax - uMin) * 0.5;
                    const qreal uu = qBound(uMin, u, uMax);
                    const QPointF bp = path.pointAtPercent(uu);
                    const QPointF tang = normalized(path.pointAtPercent(qMin(1.0, uu + 0.03))
                                                    - path.pointAtPercent(qMax(0.0, uu - 0.03)));
                    QPointF nrm(-tang.y(), tang.x());
                    if (nrm.y() > 0 || (qFuzzyIsNull(nrm.y()) && nrm.x() > 0))
                        nrm = -nrm; // nrm 指向上方
                    const QPointF c = bp + nrm * (sgn * (ls.height() * 0.5 + 8.0));
                    const QRectF r(QPointF(c.x() - ls.width() / 2.0, c.y() - ls.height() / 2.0), ls);
                    if (!hitsSymOrBox(r) && !hitsLabel(r) && !touchesOtherWire(r)) {
                        ed.labelRect = r;
                        placedLabels.append(r);
                        placedAbove = true;
                    }
                }
                if (placedAbove)
                    break;
            }
            if (placedAbove)
                continue;
        }
        struct Cand { qreal u; double score; };
        double bestScore = 1e18;
        QPointF bestCenter;
        bool foundBest = false;
        for (int k = 0; k <= 60; ++k) {
            // 按离净空段中点由近到远遍历
            const int stepIdx = (k + 1) / 2;
            const qreal frac = (k % 2 == 1 ? -1.0 : 1.0) * (qreal(stepIdx) / 30.0);
            const qreal u = qBound(uMin, uMid + frac * (uMax - uMin) * 0.5, uMax);
            const QPointF c = path.pointAtPercent(u);
            const QRectF r(QPointF(c.x() - ls.width() / 2.0, c.y() - ls.height() / 2.0), ls);
            if (hitsSymOrBox(r) || hitsLabel(r))
                continue;
            // 只按离净空段中点的距离排序，绝不为了躲别的连线把标签推离自己的连线中点
            const double score = qAbs(u - uMid) / qMax<qreal>(0.01, uMax - uMin) * 100.0;
            if (score < bestScore) {
                bestScore = score;
                bestCenter = c;
                foundBest = true;
            }
        }

        if (foundBest) {
            ed.labelRect = QRectF(QPointF(bestCenter.x() - ls.width() / 2.0,
                                          bestCenter.y() - ls.height() / 2.0), ls);
            placedLabels.append(ed.labelRect);
            continue;
        }

        // 本线净空段放不下（比如多条入边共用短段、全部压到同一标签）：才允许在本线中点旁做最小悬置偏移，
        // 偏移距离从小到大搜索，保证紧贴本线中点且不压其它标签、不碰方框与符号
        // 悬置候选：在曲线中点附近的法线方向小幅外移（左右两侧交替尝试），要求不碰符号/方框/其它标签且不压别的线
        const QPointF mid = path.pointAtPercent(0.5);
        QRectF hoverRect;
        bool foundHover = false;
        auto wireNearRect = [&](const QRectF &r) {
            for (int wj = 0; wj < edgePaths.size(); ++wj) {
                if (wj == edi)
                    continue;
                for (int k = 0; k <= 50; ++k)
                    if (r.contains(edgePaths.at(wj).pointAtPercent(k / 50.0)))
                        return true;
            }
            return false;
        };
        for (qreal dist : {ls.height() * 0.5 + 5.0, 22.0, 30.0, 40.0, 52.0}) {
            for (qreal sgn : {1.0, -1.0}) {
                for (qreal u : {0.5, 0.62, 0.38}) {
                    const QPointF bp = path.pointAtPercent(u);
                    const QPointF tang = normalized(path.pointAtPercent(qMin(1.0, u + 0.03))
                                                    - path.pointAtPercent(qMax(0.0, u - 0.03)));
                    QPointF nrm(-tang.y(), tang.x());
                    if (nrm.y() > 0 || (qFuzzyIsNull(nrm.y()) && nrm.x() > 0))
                        nrm = -nrm;
                    const QPointF c = bp + nrm * (sgn * dist);
                    const QRectF r(QPointF(c.x() - ls.width() / 2.0, c.y() - ls.height() / 2.0), ls);
                    if (!hitsSymOrBox(r) && !hitsLabel(r) && !wireNearRect(r)) {
                        hoverRect = r;
                        foundHover = true;
                        break;
                    }
                }
                if (foundHover) break;
            }
            if (foundHover) break;
        }
        if (!foundHover) {
            // 扫 2D 网格找不重叠空位（限制在半径 110px 内）
            for (int rad = 40; rad <= 120 && !foundHover; rad += 20) {
                for (int ang = 0; ang < 24 && !foundHover; ++ang) {
                    const qreal a = ang * 6.2831853 / 24.0;
                    const QPointF c(mid.x() + qCos(a) * rad, mid.y() + qSin(a) * rad);
                    const QRectF r(QPointF(c.x() - ls.width() / 2.0, c.y() - ls.height() / 2.0), ls);
                    if (!hitsSymOrBox(r) && !hitsLabel(r) && !wireNearRect(r)) {
                        hoverRect = r;
                        foundHover = true;
                    }
                }
            }
        }
        if (!foundHover)
            hoverRect = QRectF(QPointF(mid.x() - ls.width() / 2.0, mid.y() - ls.height() - 6.0), ls);
        ed.labelRect = hoverRect;
        placedLabels.append(ed.labelRect);
    }

    // 标签可能超出边界：整体平移并扩大自然尺寸
    QRectF all;
    bool firstAll = true;
    for (const auto &nd : out->m_nodes) {
        all = firstAll ? nd.rect : all.united(nd.rect);
        firstAll = false;
    }
    for (const auto &gd : out->m_groups)
        all = firstAll ? gd.rect : all.united(gd.rect);
    for (const auto &ed : out->m_edges) {
        if (!ed.label.isEmpty())
            all = firstAll ? ed.labelRect : all.united(ed.labelRect);
    }
    const qreal small = 8;
    const QPointF fix(qMax<qreal>(0, small - all.left()), qMax<qreal>(0, small - all.top()));
    if (!qFuzzyIsNull(fix.x()) || !qFuzzyIsNull(fix.y())) {
        for (auto &nd : out->m_nodes)
            nd.rect.translate(fix);
        for (auto &gd : out->m_groups)
            gd.rect.translate(fix);
        for (auto &ed : out->m_edges) {
            ed.path.translate(fix);
            ed.tip += fix;
            ed.tailTip += fix;
            if (!ed.label.isEmpty())
                ed.labelRect.translate(fix);
        }
        all.translate(fix);
        out->m_naturalSize = QSizeF(all.right() + small, all.bottom() + small);
    } else {
        out->m_naturalSize = QSizeF(qMax(out->m_naturalSize.width(), all.right() + small),
                                    qMax(out->m_naturalSize.height(), all.bottom() + small));
    }

    const qreal naturalWFinal = out->m_naturalSize.width();
    out->m_scale = (maxWidth > 0 && naturalWFinal > maxWidth) ? (maxWidth / naturalWFinal) : 1.0;
}

// ---------------------------------------------------------------------------
// 流程图解析
// ---------------------------------------------------------------------------

struct FNode {
    QString id;
    QString label;
    int shape = 0;
};

struct FEdge {
    QString from;
    QString to;
    QString label;
    int style = 0;
    bool arrow = true;
};

struct FlowParser {
    QVector<FNode> nodes;
    QHash<QString, int> index;
    QVector<FEdge> edges;
    QVector<GGroup> groups;
    QVector<int> groupStack;

    int ensureNode(const QString &id)
    {
        int idx = -1;
        auto it = index.constFind(id);
        if (it != index.constEnd()) {
            idx = it.value();
        } else {
            FNode n;
            n.id = id;
            n.label = id;
            nodes.append(n);
            idx = int(nodes.size()) - 1;
            index.insert(id, idx);
        }
        // 节点在子图内被引用即归入该子图，即使它已在子图外声明过。
        for (int gi : groupStack) {
            if (!groups[gi].nodes.contains(idx))
                groups[gi].nodes.append(idx);
        }
        return idx;
    }

    bool parseNodeRef(const QString &s, int &pos, int &nodeIdx)
    {
        while (pos < s.size() && s.at(pos).isSpace())
            ++pos;
        if (pos >= s.size())
            return false;
        const int start = pos;
        while (pos < s.size()) {
            const QChar c = s.at(pos);
            if (c.isSpace() || c == QLatin1Char('[') || c == QLatin1Char(']')
                || c == QLatin1Char('(') || c == QLatin1Char(')')
                || c == QLatin1Char('{') || c == QLatin1Char('}')
                || c == QLatin1Char('|') || c == QLatin1Char(';') || c == QLatin1Char('&')
                || c == QLatin1Char(':') || c == QLatin1Char('>') || c == QLatin1Char('<')
                || c == QLatin1Char('=') || c == QLatin1Char('-') || c == QLatin1Char('.'))
                break;
            ++pos;
        }
        if (pos == start)
            return false;
        const QString id = s.mid(start, pos - start);
        nodeIdx = ensureNode(id);

        if (pos >= s.size())
            return true;
        const QChar open = s.at(pos);
        if (open != QLatin1Char('[') && open != QLatin1Char('(') && open != QLatin1Char('{')
            && open != QLatin1Char('>'))
            return true;

        struct ShapeToken {
            const char *open;
            const char *close;
            int shape;
        };
        static const ShapeToken kShapes[] = {
            {"((", "))", 4},   // circle
            {"([", "])", 2},   // stadium
            {"[[", "]]", 6},   // subroutine
            {"[(", ")]", 7},   // database
            {"{{", "}}", 5},   // hexagon
            {"[", "]", 0},     // rect
            {"(", ")", 1},     // round
            {"{", "}", 3},     // diamond
            {">", "]", 0},     // asymmetric -> rect
        };
        for (const ShapeToken &tok : kShapes) {
            const QLatin1String openStr(tok.open);
            if (!s.mid(pos).startsWith(openStr))
                continue;
            const int bodyStart = pos + int(openStr.size());
            const int closePos = s.indexOf(QLatin1String(tok.close), bodyStart);
            if (closePos < 0)
                continue;
            QString raw = s.mid(bodyStart, closePos - bodyStart);
            int shape = tok.shape;
            if (tok.shape == 0 && raw.size() >= 2
                && ((raw.startsWith(QLatin1Char('/')) && raw.endsWith(QLatin1Char('/')))
                    || (raw.startsWith(QLatin1Char('\\')) && raw.endsWith(QLatin1Char('\\'))))) {
                raw = raw.mid(1, raw.size() - 2);
                shape = 8; // parallelogram
            }
            const QString label = normalizeLabel(raw);
            FNode &n = nodes[nodeIdx];
            n.shape = shape;
            if (!label.isEmpty())
                n.label = label;
            pos = closePos + int(QLatin1String(tok.close).size());
            return true;
        }
        return true;
    }

    // 解析边操作符：--> --- -.-> ==> -- text --> -->|text| --x --o 等
    bool parseEdgeOp(const QString &s, int &pos, FEdge &out)
    {
        while (pos < s.size() && s.at(pos).isSpace())
            ++pos;
        if (pos >= s.size())
            return false;
        const QString rest = s.mid(pos);
        int style = 0;
        bool arrow = true;
        QString label;
        int p = 0;

        if (rest.startsWith(QLatin1String("=="))) {
            style = 2;
            p = 2;
            if (p < rest.size() && rest.at(p) == QLatin1Char('>')) {
                ++p;
            } else if (p < rest.size() && rest.at(p) == QLatin1Char('=')) {
                ++p;
                if (p < rest.size() && rest.at(p) == QLatin1Char('>'))
                    ++p;
                else
                    arrow = false;
            } else {
                const int close = rest.indexOf(QLatin1String("=="), p);
                if (close < 0)
                    return false;
                label = rest.mid(p, close - p).trimmed();
                p = close + 2;
                if (p < rest.size() && rest.at(p) == QLatin1Char('>'))
                    ++p;
                else
                    arrow = false;
            }
        } else if (rest.startsWith(QLatin1String("-."))) {
            style = 1;
            p = 2;
            if (p < rest.size() && rest.at(p) == QLatin1Char('-')) {
                ++p;
                if (p < rest.size() && (rest.at(p) == QLatin1Char('>') || rest.at(p) == QLatin1Char('x')
                                        || rest.at(p) == QLatin1Char('o')))
                    ++p;
                else
                    arrow = false;
            } else if (p < rest.size() && rest.at(p) == QLatin1Char('>')) {
                ++p;
            } else {
                const int close = rest.indexOf(QLatin1String(".-"), p);
                if (close < 0)
                    return false;
                label = rest.mid(p, close - p).trimmed();
                p = close + 2;
                if (p < rest.size() && rest.at(p) == QLatin1Char('>'))
                    ++p;
                else
                    arrow = false;
            }
        } else if (rest.startsWith(QLatin1String("--"))) {
            style = 0;
            p = 2;
            if (p < rest.size() && (rest.at(p) == QLatin1Char('>') || rest.at(p) == QLatin1Char('x')
                                    || rest.at(p) == QLatin1Char('o'))) {
                ++p;
            } else if (p < rest.size() && rest.at(p) == QLatin1Char('-')) {
                ++p;
                if (p < rest.size() && (rest.at(p) == QLatin1Char('>') || rest.at(p) == QLatin1Char('x')
                                        || rest.at(p) == QLatin1Char('o')))
                    ++p;
                else
                    arrow = false;
            } else {
                const int close = rest.indexOf(QLatin1String("--"), p);
                if (close < 0)
                    return false;
                label = rest.mid(p, close - p).trimmed();
                p = close + 2;
                if (p < rest.size() && rest.at(p) == QLatin1Char('-'))
                    ++p;
                if (p < rest.size() && (rest.at(p) == QLatin1Char('>') || rest.at(p) == QLatin1Char('x')
                                        || rest.at(p) == QLatin1Char('o')))
                    ++p;
                else
                    arrow = false;
            }
        } else {
            return false;
        }

        pos += p;
        while (pos < s.size() && s.at(pos).isSpace())
            ++pos;
        if (pos < s.size() && s.at(pos) == QLatin1Char('|')) {
            const int close = s.indexOf(QLatin1Char('|'), pos + 1);
            if (close > pos) {
                if (label.isEmpty())
                    label = s.mid(pos + 1, close - pos - 1).trimmed();
                pos = close + 1;
            }
        }
        out.style = style;
        out.arrow = arrow;
        out.label = normalizeLabel(label);
        return true;
    }

    QVector<int> parseNodeGroup(const QString &s, int &pos)
    {
        QVector<int> out;
        int idx = -1;
        if (!parseNodeRef(s, pos, idx))
            return out;
        out.append(idx);
        for (;;) {
            const int save = pos;
            while (pos < s.size() && s.at(pos).isSpace())
                ++pos;
            if (pos < s.size() && s.at(pos) == QLatin1Char('&')) {
                ++pos;
                int nxt = -1;
                if (!parseNodeRef(s, pos, nxt)) {
                    pos = save;
                    break;
                }
                out.append(nxt);
            } else {
                pos = save;
                break;
            }
        }
        return out;
    }

    void parseStatement(const QString &stmt)
    {
        int pos = 0;
        QVector<int> cur = parseNodeGroup(stmt, pos);
        if (cur.isEmpty())
            return;
        while (pos < stmt.size()) {
            const int save = pos;
            while (pos < stmt.size() && stmt.at(pos).isSpace())
                ++pos;
            if (pos >= stmt.size())
                break;
            pos = save;
            FEdge e;
            if (!parseEdgeOp(stmt, pos, e))
                break;
            QVector<int> nxt = parseNodeGroup(stmt, pos);
            if (nxt.isEmpty())
                break;
            for (int a : cur) {
                for (int b : nxt) {
                    FEdge one = e;
                    one.from = nodes[a].id;
                    one.to = nodes[b].id;
                    edges.append(one);
                }
            }
            cur = nxt;
        }
    }

    void parseLine(QString line)
    {
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("%%")))
            return;
        const int pct = line.indexOf(QLatin1String("%%"));
        if (pct > 0)
            line = line.left(pct).trimmed();
        if (line.isEmpty())
            return;

        if (line == QLatin1String("end") || line.startsWith(QLatin1String("end "))) {
            if (!groupStack.isEmpty())
                groupStack.removeLast();
            return;
        }
        if (line.startsWith(QLatin1String("subgraph"))) {
            QString rest = line.mid(8).trimmed();
            GGroup g;
            if (rest.startsWith(QLatin1Char('"'))) {
                const int close = rest.indexOf(QLatin1Char('"'), 1);
                g.title = close > 0 ? rest.mid(1, close - 1) : rest.mid(1);
                const QString tail = close > 0 ? rest.mid(close + 1).trimmed() : QString();
                g.id = tail.isEmpty() ? QStringLiteral("g%1").arg(groups.size()) : tail;
            } else {
                const int lb = rest.indexOf(QLatin1Char('['));
                const int rb = rest.lastIndexOf(QLatin1Char(']'));
                if (lb > 0 && rb > lb) {
                    g.id = rest.left(lb).trimmed();
                    g.title = normalizeLabel(rest.mid(lb + 1, rb - lb - 1));
                } else if (rest.contains(QLatin1Char(' '))) {
                    g.id = rest.section(QLatin1Char(' '), 0, 0);
                    g.title = normalizeLabel(rest.section(QLatin1Char(' '), 1));
                } else {
                    g.id = rest;
                    g.title = rest;
                }
            }
            groups.append(g);
            groupStack.append(int(groups.size()) - 1);
            return;
        }
        if (line.startsWith(QLatin1String("direction ")) || line.startsWith(QLatin1String("direction\t")))
            return;
        static const char *kIgnore[] = {"style", "classDef", "class", "linkStyle", "click", "title"};
        for (const char *kw : kIgnore) {
            const QLatin1String k(kw);
            if (line == k || line.startsWith(k + QLatin1Char(' ')) || line.startsWith(k + QLatin1Char(':')))
                return;
        }
        const QStringList parts = line.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (const QString &one : parts) {
            const QString s = one.trimmed();
            if (!s.isEmpty())
                parseStatement(s);
        }
    }
};

QString flowDirection(const QString &line, bool *ok)
{
    *ok = false;
    QStringList tok = line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (tok.isEmpty())
        return QString();
    const QString head = tok.takeFirst().toLower();
    if (head != QLatin1String("flowchart") && head != QLatin1String("graph"))
        return QString();
    *ok = true;
    QString dir = tok.isEmpty() ? QStringLiteral("TD") : tok.first().toUpper();
    if (dir == QLatin1String("TB"))
        dir = QStringLiteral("TD");
    if (dir != QLatin1String("TD") && dir != QLatin1String("BT") && dir != QLatin1String("LR")
        && dir != QLatin1String("RL"))
        dir = QStringLiteral("TD");
    return dir;
}

std::shared_ptr<MermaidDiagram> buildFlowchart(const QStringList &lines, const QString &dir,
                                               const QString &fontFamily, int pixelSize,
                                               qreal maxWidth, QString *error)
{
    FlowParser fp;
    for (int i = 1; i < lines.size(); ++i)
        fp.parseLine(lines.at(i));
    if (fp.nodes.isEmpty()) {
        *error = I18n::translate(QStringLiteral("流程图里没有找到节点"));
        return nullptr;
    }

    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);

    QVector<GNode> gnodes;
    gnodes.reserve(fp.nodes.size());
    for (const FNode &fn : fp.nodes) {
        GNode gn;
        gn.id = fn.id;
        gn.label = fn.label;
        gn.shape = fn.shape;
        gn.size = measureNodeSize(fn.label, fn.shape, {}, font, fm);
        gnodes.append(gn);
    }
    QVector<GEdge> gedges;
    gedges.reserve(fp.edges.size());
    for (const FEdge &fe : fp.edges) {
        const int a = fp.index.value(fe.from, -1);
        const int b = fp.index.value(fe.to, -1);
        if (a < 0 || b < 0)
            continue;
        GEdge e;
        e.from = a;
        e.to = b;
        e.label = fe.label;
        e.style = fe.style;
        e.head = fe.arrow ? MermaidDiagram::HeadArrow : MermaidDiagram::HeadNone;
        gedges.append(e);
    }

    auto result = std::make_shared<MermaidDiagram>();
    result->m_kind = QStringLiteral("flowchart");
    result->m_fontPx = pixelSize;
    result->m_fontFamily = fontFamily;
    layoutGraph(result, gnodes, gedges, fp.groups, dir, font, fm, maxWidth);
    return result;
}

// ---------------------------------------------------------------------------
// 时序图解析 + 布局
// ---------------------------------------------------------------------------

struct SeqPart {
    QString id;
    QString label;
};

struct SeqEvent {
    int type = 0;   // 0=消息 1=备注 2=块开始 3=块结束
    int from = 0;
    int to = 0;
    QString text;
    int style = 0;  // 0=实线 1=虚线
    bool arrow = true;
};

std::shared_ptr<MermaidDiagram> buildSequence(const QStringList &lines, const QString &fontFamily,
                                              int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);

    QVector<SeqPart> parts;
    QHash<QString, int> pidx;
    auto ensurePart = [&](const QString &id, const QString &label) {
        auto it = pidx.constFind(id);
        if (it != pidx.constEnd()) {
            if (!label.isEmpty())
                parts[it.value()].label = label;
            return it.value();
        }
        SeqPart p;
        p.id = id;
        p.label = label.isEmpty() ? id : label;
        parts.append(p);
        pidx.insert(id, int(parts.size()) - 1);
        return int(parts.size()) - 1;
    };

    QVector<SeqEvent> events;
    for (int i = 1; i < lines.size(); ++i) {
        QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("%%")))
            continue;
        const int pct = line.indexOf(QLatin1String("%%"));
        if (pct > 0)
            line = line.left(pct).trimmed();
        if (line.isEmpty())
            continue;

        if (line.startsWith(QLatin1String("participant ")) || line.startsWith(QLatin1String("actor "))) {
            QString rest = line.mid(line.indexOf(QLatin1Char(' ')) + 1).trimmed();
            QString id;
            QString label;
            const int asPos = rest.indexOf(QLatin1String(" as "));
            if (asPos > 0) {
                id = rest.left(asPos).trimmed();
                label = normalizeLabel(rest.mid(asPos + 4));
            } else {
                id = rest.trimmed();
            }
            ensurePart(id, label);
            continue;
        }

        if (line.startsWith(QLatin1String("Note "), Qt::CaseInsensitive)) {
            const int colon = line.indexOf(QLatin1Char(':'));
            if (colon < 0)
                continue;
            const QString head = line.left(colon);
            const QString text = normalizeLabel(line.mid(colon + 1));
            QString who = head;
            who.remove(0, 4);
            who = who.trimmed();
            if (who.startsWith(QLatin1String("over "), Qt::CaseInsensitive))
                who = who.mid(5);
            else if (who.startsWith(QLatin1String("left of "), Qt::CaseInsensitive))
                who = who.mid(8);
            else if (who.startsWith(QLatin1String("right of "), Qt::CaseInsensitive))
                who = who.mid(9);
            const QStringList ids = who.split(QLatin1Char(','), Qt::SkipEmptyParts);
            if (ids.isEmpty())
                continue;
            const int a = ensurePart(ids.first().trimmed(), QString());
            const int b = ids.size() > 1 ? ensurePart(ids.at(1).trimmed(), QString()) : a;
            SeqEvent ev;
            ev.type = 1;
            ev.from = qMin(a, b);
            ev.to = qMax(a, b);
            ev.text = text;
            events.append(ev);
            continue;
        }

        // 块开始 / 结束
        static const char *kBlockStart[] = {"loop", "alt", "opt", "par", "critical", "break", "rect", "box"};
        bool handled = false;
        for (const char *kw : kBlockStart) {
            const QLatin1String k(kw);
            if (line == k || line.startsWith(k + QLatin1Char(' '))) {
                SeqEvent ev;
                ev.type = 2;
                ev.text = line;
                events.append(ev);
                handled = true;
                break;
            }
        }
        if (handled)
            continue;
        if (line == QLatin1String("end")) {
            SeqEvent ev;
            ev.type = 3;
            events.append(ev);
            continue;
        }
        static const char *kIgnore[] = {"else", "and", "option", "autonumber", "activate",
                                        "deactivate", "title"};
        bool ignored = false;
        for (const char *kw : kIgnore) {
            const QLatin1String k(kw);
            if (line == k || line.startsWith(k + QLatin1Char(' '))) {
                ignored = true;
                break;
            }
        }
        if (ignored)
            continue;

        static const char *kArrows[] = {"-->>", "->>", "-->", "->"};
        int arrowPos = -1;
        QString arrowTok;
        for (const char *tok : kArrows) {
            const int p = line.indexOf(QLatin1String(tok));
            if (p > 0 && (arrowPos < 0 || p < arrowPos)) {
                arrowPos = p;
                arrowTok = QLatin1String(tok);
            }
        }
        if (arrowPos <= 0)
            continue;
        const QString fromId = line.left(arrowPos).trimmed();
        const QString rest = line.mid(arrowPos + arrowTok.size());
        const int colon = rest.indexOf(QLatin1Char(':'));
        const QString toId = (colon >= 0 ? rest.left(colon) : rest).trimmed();
        const QString text = colon >= 0 ? normalizeLabel(rest.mid(colon + 1)) : QString();
        if (fromId.isEmpty() || toId.isEmpty())
            continue;
        SeqEvent ev;
        ev.type = 0;
        ev.from = ensurePart(fromId, QString());
        ev.to = ensurePart(toId, QString());
        ev.text = text;
        ev.style = arrowTok.startsWith(QLatin1String("--")) ? 1 : 0;
        ev.arrow = arrowTok.endsWith(QLatin1String(">>"));
        events.append(ev);
    }

    if (parts.isEmpty()) {
        *error = I18n::translate(QStringLiteral("时序图里没有找到参与者"));
        return nullptr;
    }

    // 边标签在 paint() 中以 m_fontPx - 1 字号绘制，因此测量也必须用同一字号，保证换行行数与高度完全一致
    QFont labelFont(fontFamily);
    labelFont.setPixelSize(qMax(9, pixelSize - 1));
    const QFontMetricsF lfm(labelFont);
    auto wrapSize = [](const QString &text, const QFontMetricsF &m, qreal wrapW) {
        const QRectF br = m.boundingRect(QRectF(0, 0, wrapW, 1e6),
                                        Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, text);
        return QSizeF(qMax<qreal>(1.0, std::ceil(br.width())), qMax(m.lineSpacing(), std::ceil(br.height())));
    };

    const int pn = int(parts.size());
    QVector<qreal> colW(pn, 0);
    qreal boxH = qMax<qreal>(36, fm.lineSpacing() + 16);
    for (int i = 0; i < pn; ++i) {
        const QSizeF ps = wrapSize(parts[i].label, fm, 140);
        colW[i] = qMax<qreal>(104, ps.width() + 28);
        boxH = qMax(boxH, ps.height() + 16);
    }
    const qreal colGap = 56; // 加宽生命线间距，给相邻消息文字留出横向空间
    const qreal pad = 18;
    QVector<qreal> cx(pn, 0);
    qreal cursor = pad;
    for (int i = 0; i < pn; ++i) {
        cx[i] = cursor + colW[i] / 2.0;
        cursor += colW[i] + colGap;
    }
    const qreal baseNaturalW = cursor - colGap + pad;
    qreal maxRight = baseNaturalW - pad;
    const qreal boxTop = pad;

    auto result = std::make_shared<MermaidDiagram>();
    result->m_kind = QStringLiteral("sequence");
    result->m_fontPx = pixelSize;
    result->m_fontFamily = fontFamily;

    for (int i = 0; i < pn; ++i) {
        MermaidDiagram::BoxDraw b;
        b.rect = QRectF(cx[i] - colW[i] / 2.0, boxTop, colW[i], boxH);
        b.text = parts[i].label;
        b.style = 0;
        result->m_boxes.append(b);
    }

    // 垂直游标 y 永远指向下一个元素可用的顶部空白处，每个元素按自身实际高度推进，绝不重叠
    qreal y = boxTop + boxH + 16;
    struct Frame {
        QString label;
        qreal startY;
        int depth;
        int boxIndex;
    };
    QVector<Frame> frames;
    QVector<MermaidDiagram::BoxDraw> frameDraws;

    for (const SeqEvent &ev : events) {
        if (ev.type == 2) {
            MermaidDiagram::BoxDraw fb;
            fb.style = 2;
            fb.text = ev.text;
            frameDraws.append(fb);
            frames.append(Frame{ev.text, y, int(frames.size()), int(frameDraws.size()) - 1});
            y += fm.lineSpacing() + 14;
            continue;
        }
        if (ev.type == 3) {
            if (!frames.isEmpty()) {
                const Frame f = frames.takeLast();
                const qreal inset = 4 + f.depth * 8;
                MermaidDiagram::BoxDraw &b = frameDraws[f.boxIndex];
                b.rect = QRectF(pad - 4 + inset, f.startY, baseNaturalW - pad * 2 + 8 - inset * 2,
                                qMax<qreal>(fm.lineSpacing() + 24, y - f.startY + 6));
                y = b.rect.bottom() + 12;
            }
            continue;
        }
        if (ev.type == 1) {
            // Note：按可用宽度换行测量真实文本高度，框高 = 文本高 + 上下留白，行距同步预留
            const qreal mid = (cx[ev.from] + cx[ev.to]) * 0.5;
            const qreal span = qAbs(cx[ev.to] - cx[ev.from]);
            const qreal wrapW = qBound<qreal>(110, qMax<qreal>(200, span + 24), 280);
            const QSizeF ls = wrapSize(ev.text, fm, wrapW);
            const qreal w = qMax(ls.width() + 28, span > 0 ? span + 8 : 0);
            qreal x0 = mid - w / 2.0;
            if (x0 < pad) x0 = pad;
            const qreal h = ls.height() + 18;
            MermaidDiagram::BoxDraw b;
            b.rect = QRectF(x0, y, w, h);
            b.text = ev.text;
            b.style = 1;
            result->m_boxes.append(b);
            maxRight = qMax(maxRight, x0 + w);
            y += h + 16;
            continue;
        }
        MermaidDiagram::EdgeDraw ed;
        ed.style = ev.style == 1 ? MermaidDiagram::EdgeDotted : MermaidDiagram::EdgeSolid;
        ed.head = ev.arrow ? MermaidDiagram::HeadArrow : MermaidDiagram::HeadNone;
        if (ev.from == ev.to) {
            const qreal x = cx[ev.from];
            const qreal loopH = 26;
            const qreal xr = x + 44;
            QSizeF ls;
            qreal lw = 0, lh = 0;
            if (!ev.text.isEmpty()) {
                const qreal availW = qMax<qreal>(100, qMin<qreal>(220, baseNaturalW - (xr + 8) - pad));
                ls = wrapSize(ev.text, lfm, availW);
                lw = ls.width() + 14;
                lh = ls.height() + 6;
            }
            // 文字放在自消息环正上方，行带顶部完整预留文字高度，绝不侵入上一条消息
            const qreal labelTop = y + 2;
            const qreal loopTop = ev.text.isEmpty() ? (y + 8) : (labelTop + lh + 6);
            ed.path.moveTo(x, loopTop);
            ed.path.lineTo(xr, loopTop);
            ed.path.lineTo(xr, loopTop + loopH);
            ed.path.lineTo(x + 2, loopTop + loopH);
            ed.tip = QPointF(x + 2, loopTop + loopH);
            ed.dir = QPointF(-1, 0);
            if (!ev.text.isEmpty()) {
                ed.label = ev.text;
                const qreal lx = x + 12 - lw * 0.25;
                ed.labelRect = QRectF(lx, labelTop, lw, lh);
            }
            result->m_edges.append(ed);
            y = loopTop + loopH + 16;
            continue;
        }
        // 普通跨生命线消息：先算多行文字高度，再把文字放在箭头线上方，整行高度 = 文字高 + 上下间距
        const qreal xA = cx[ev.from], xB = cx[ev.to];
        const qreal span = qAbs(xB - xA);
        const qreal wrapW = qBound<qreal>(100, qMax<qreal>(150, span - 10), 240);
        const QSizeF ls = ev.text.isEmpty() ? QSizeF() : wrapSize(ev.text, lfm, wrapW);
        const qreal lh = ls.height() + 6;
        const qreal yLine = y + (ls.width() > 0 ? (10 + lh + 8) : 18);
        const QPointF s(xA, yLine);
        const QPointF t(xB, yLine);
        ed.path.moveTo(s);
        ed.path.lineTo(t);
        ed.tip = t;
        ed.dir = normalized(t - s);
        if (!ev.text.isEmpty()) {
            ed.label = ev.text;
            const qreal midX = (xA + xB) * 0.5;
            ed.labelRect = QRectF(midX - ls.width() / 2.0 - 7, yLine - lh - 6, ls.width() + 14, lh);
        }
        result->m_edges.append(ed);
        y = yLine + 16;
    }
    while (!frames.isEmpty()) {
        const Frame f = frames.takeLast();
        const qreal inset = 4 + f.depth * 8;
        MermaidDiagram::BoxDraw &b = frameDraws[f.boxIndex];
        b.rect = QRectF(pad - 4 + inset, f.startY, baseNaturalW - pad * 2 + 8 - inset * 2,
                        qMax<qreal>(fm.lineSpacing() + 24, y - f.startY));
        y = b.rect.bottom() + 12;
    }

    // 若有超宽备注把右边撑出 baseNaturalW，同步加宽块框与总宽，避免右侧内容出界
    const qreal naturalW = qMax(baseNaturalW, maxRight + pad);
    const qreal extraW = naturalW - baseNaturalW;
    const qreal naturalH = y + pad - 6;
    for (MermaidDiagram::BoxDraw &fd : frameDraws) {
        if (extraW > 0)
            fd.rect.setWidth(fd.rect.width() + extraW);
        result->m_boxes.append(fd);
    }
    for (int i = 0; i < pn; ++i)
        result->m_lines.append(qMakePair(QLineF(cx[i], boxTop + boxH, cx[i], naturalH - pad + 6), true));

    result->m_naturalSize = QSizeF(naturalW, naturalH);
    result->m_scale = (maxWidth > 0 && naturalW > maxWidth) ? (maxWidth / naturalW) : 1.0;
    return result;
}

// ---------------------------------------------------------------------------
// 类图
// ---------------------------------------------------------------------------

struct ClassNode {
    QString id;
    QString label;
    QStringList members;
};

QString stripCardinality(const QString &s)
{
    QString t = s.trimmed();
    // 去掉 `"1"` / `"0..*"` 之类的基数引号块
    const int q1 = t.indexOf(QLatin1Char('"'));
    if (q1 >= 0) {
        const int q2 = t.indexOf(QLatin1Char('"'), q1 + 1);
        if (q2 > q1)
            t = t.left(q1) + t.mid(q2 + 1);
    }
    return t.trimmed();
}

std::shared_ptr<MermaidDiagram> buildClass(const QStringList &lines, const QString &fontFamily,
                                           int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);

    QVector<ClassNode> cnodes;
    QHash<QString, int> idx;
    auto ensure = [&](const QString &raw) -> int {
        const QString id = stripCardinality(raw);
        if (id.isEmpty())
            return -1;
        auto it = idx.constFind(id);
        if (it != idx.constEnd())
            return it.value();
        ClassNode c;
        c.id = id;
        c.label = id;
        cnodes.append(c);
        idx.insert(id, int(cnodes.size()) - 1);
        return int(cnodes.size()) - 1;
    };

    QVector<GEdge> gedges;
    QString dir = QStringLiteral("TD");
    QString currentClass;
    bool inBlock = false;

    struct RelTok {
        const char *tok;
        int head;
        bool headAtSource;
        int style;
    };
    static const RelTok kRels[] = {
        {"<|--", MermaidDiagram::HeadTriangle, true, 0},
        {"--|>", MermaidDiagram::HeadTriangle, false, 0},
        {"<|..", MermaidDiagram::HeadTriangle, true, 1},
        {"..|>", MermaidDiagram::HeadTriangle, false, 1},
        {"*--", MermaidDiagram::HeadDiamond, true, 0},
        {"--*", MermaidDiagram::HeadDiamond, false, 0},
        {"o--", MermaidDiagram::HeadDiamondHollow, true, 0},
        {"--o", MermaidDiagram::HeadDiamondHollow, false, 0},
        {"-->", MermaidDiagram::HeadArrow, false, 0},
        {"<--", MermaidDiagram::HeadArrow, true, 0},
        {"..>", MermaidDiagram::HeadArrow, false, 1},
        {"<..", MermaidDiagram::HeadArrow, true, 1},
        {"--", MermaidDiagram::HeadNone, false, 0},
        {"..", MermaidDiagram::HeadNone, false, 1},
    };

    for (int i = 1; i < lines.size(); ++i) {
        QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("%%")))
            continue;
        if (line.startsWith(QLatin1String("direction "))) {
            const QString d = line.mid(10).trimmed().toUpper();
            if (d == QLatin1String("LR") || d == QLatin1String("RL") || d == QLatin1String("BT")
                || d == QLatin1String("TD") || d == QLatin1String("TB"))
                dir = (d == QLatin1String("TB")) ? QStringLiteral("TD") : d;
            continue;
        }
        if (inBlock) {
            if (line == QLatin1String("}")) {
                inBlock = false;
                currentClass.clear();
                continue;
            }
            const int ci = idx.value(currentClass, -1);
            if (ci >= 0) {
                // 去掉方法参数里的泛型逗号问题：按整行保留
                QString m = line;
                m.remove(QRegularExpression(QStringLiteral("\\s*\\[\\[.*?\\]\\]\\s*$")));
                cnodes[ci].members.append(m.trimmed());
            }
            continue;
        }
        if (line.startsWith(QLatin1String("<<")))
            continue;

        if (line.startsWith(QLatin1String("class "))) {
            QString rest = line.mid(6).trimmed();
            bool open = false;
            if (rest.endsWith(QLatin1Char('{'))) {
                open = true;
                rest = rest.left(rest.size() - 1).trimmed();
            }
            // 去掉 `<<interface>>` 之类的注解与尾部冒号成员
            const int anno = rest.indexOf(QLatin1String("<<"));
            if (anno >= 0)
                rest = rest.left(anno).trimmed();
            int colon = rest.indexOf(QLatin1Char(':'));
            QString body;
            if (colon > 0) {
                body = rest.mid(colon + 1).trimmed();
                rest = rest.left(colon).trimmed();
            }
            const int ci = ensure(rest);
            if (ci >= 0) {
                if (!body.isEmpty())
                    cnodes[ci].members.append(body);
                if (open) {
                    inBlock = true;
                    currentClass = cnodes[ci].id;
                }
            }
            continue;
        }
        if (line.startsWith(QLatin1String("note")) || line.startsWith(QLatin1String("namespace"))
            || line.startsWith(QLatin1String("style")) || line.startsWith(QLatin1String("cssClass"))
            || line.startsWith(QLatin1String("link ")) || line.startsWith(QLatin1String("click ")))
            continue;

        // 关系？
        const RelTok *hit = nullptr;
        int hitPos = -1;
        for (const RelTok &rt : kRels) {
            const int p = line.indexOf(QLatin1String(rt.tok));
            if (p > 0) {
                // 避免 `-->` 抢先匹配到 `-->` 里的 `--`：按顺序排在前面的是长 token
                if (hitPos < 0 || p < hitPos) {
                    hit = &rt;
                    hitPos = p;
                }
            }
        }
        if (hit) {
            QString lhs = line.left(hitPos).trimmed();
            QString rhs = line.mid(hitPos + int(qstrlen(hit->tok)));
            QString label;
            const int colon = rhs.indexOf(QLatin1Char(':'));
            if (colon >= 0) {
                label = normalizeLabel(rhs.mid(colon + 1));
                rhs = rhs.left(colon).trimmed();
            }
            const int a = ensure(lhs);
            const int b = ensure(rhs);
            if (a < 0 || b < 0)
                continue;
            GEdge e;
            e.from = a;
            e.to = b;
            e.label = label;
            e.head = hit->head;
            e.headAtSource = hit->headAtSource;
            e.style = hit->style;
            gedges.append(e);
            continue;
        }
        // `Foo : +member`
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon > 0) {
            const int ci = ensure(line.left(colon));
            if (ci >= 0)
                cnodes[ci].members.append(line.mid(colon + 1).trimmed());
        }
    }

    if (cnodes.isEmpty()) {
        *error = I18n::translate(QStringLiteral("类图里没有找到类"));
        return nullptr;
    }

    QVector<GNode> gnodes;
    gnodes.reserve(cnodes.size());
    for (const ClassNode &c : cnodes) {
        GNode gn;
        gn.id = c.id;
        gn.label = c.label;
        gn.shape = MermaidDiagram::ShapeClass;
        gn.detail = c.members;
        gn.size = measureNodeSize(c.label, gn.shape, c.members, font, fm, &gn.titleH);
        gnodes.append(gn);
    }

    auto result = std::make_shared<MermaidDiagram>();
    result->m_kind = QStringLiteral("class");
    result->m_fontPx = pixelSize;
    result->m_fontFamily = fontFamily;
    QVector<GGroup> noGroups;
    layoutGraph(result, gnodes, gedges, noGroups, dir, font, fm, maxWidth, /*allowMerge=*/true);
    return result;
}

// ---------------------------------------------------------------------------
// 状态图
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildState(const QStringList &lines, const QString &fontFamily,
                                           int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);

    struct StNode {
        QString id;
        QString label;
        int shape = 1;
    };
    QVector<StNode> snodes;
    QHash<QString, int> idx;
    auto ensure = [&](const QString &id) -> int {
        auto it = idx.constFind(id);
        if (it != idx.constEnd())
            return it.value();
        StNode s;
        s.id = id;
        if (id == QLatin1String("__start__")) {
            s.label.clear();
            s.shape = MermaidDiagram::ShapeDot;
        } else if (id == QLatin1String("__end__")) {
            s.label.clear();
            s.shape = MermaidDiagram::ShapeDotRing;
        } else {
            s.label = id;
            s.shape = MermaidDiagram::ShapeRound;
        }
        snodes.append(s);
        idx.insert(id, int(snodes.size()) - 1);
        return int(snodes.size()) - 1;
    };

    QVector<GEdge> gedges;
    QString dir = QStringLiteral("TD");
    auto mapId = [&](const QString &raw, bool lhs) -> QString {
        const QString t = raw.trimmed();
        if (t == QLatin1String("[*]"))
            return lhs ? QStringLiteral("__start__") : QStringLiteral("__end__");
        return t;
    };

    for (int i = 1; i < lines.size(); ++i) {
        QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("%%")) || line == QLatin1String("}")
            || line == QLatin1String("{"))
            continue;
        if (line.startsWith(QLatin1String("direction "))) {
            const QString d = line.mid(10).trimmed().toUpper();
            if (d == QLatin1String("LR") || d == QLatin1String("RL") || d == QLatin1String("BT")
                || d == QLatin1String("TD") || d == QLatin1String("TB"))
                dir = (d == QLatin1String("TB")) ? QStringLiteral("TD") : d;
            continue;
        }
        if (line.endsWith(QLatin1Char('{'))) { // state X { / state "desc" as X {
            QString head = line.left(line.size() - 1).trimmed();
            if (head.startsWith(QLatin1String("state "))) {
                QString rest = head.mid(6).trimmed();
                const int asPos = rest.indexOf(QLatin1String(" as "));
                if (asPos > 0) {
                    const QString label = normalizeLabel(rest.left(asPos));
                    const QString id = rest.mid(asPos + 4).trimmed();
                    const int ci = ensure(id);
                    if (ci >= 0 && !label.isEmpty())
                        snodes[ci].label = label;
                } else {
                    ensure(rest);
                }
            }
            continue;
        }
        if (line.startsWith(QLatin1String("state "))) {
            QString rest = line.mid(6).trimmed();
            const int asPos = rest.indexOf(QLatin1String(" as "));
            if (asPos > 0) {
                const QString label = normalizeLabel(rest.left(asPos));
                const QString id = rest.mid(asPos + 4).trimmed();
                const int ci = ensure(id);
                if (ci >= 0 && !label.isEmpty())
                    snodes[ci].label = label;
            } else {
                const int colon = rest.indexOf(QLatin1Char(':'));
                if (colon > 0) {
                    const int ci = ensure(rest.left(colon).trimmed());
                    if (ci >= 0)
                        snodes[ci].label = rest.mid(colon + 1).trimmed();
                } else {
                    ensure(rest);
                }
            }
            continue;
        }
        if (line.startsWith(QLatin1String("note ")) || line.startsWith(QLatin1String("classDef"))
            || line.startsWith(QLatin1String("class ")) || line.startsWith(QLatin1String("style ")))
            continue;
        // 状态描述 `X : desc`
        const int arrow = line.indexOf(QLatin1String("-->"));
        if (arrow < 0) {
            const int colon = line.indexOf(QLatin1Char(':'));
            if (colon > 0) {
                const int ci = ensure(line.left(colon).trimmed());
                if (ci >= 0)
                    snodes[ci].label = line.mid(colon + 1).trimmed();
            }
            continue;
        }
        QString lhs = line.left(arrow).trimmed();
        QString rhs = line.mid(arrow + 3);
        QString label;
        const int colon = rhs.indexOf(QLatin1Char(':'));
        if (colon >= 0) {
            label = normalizeLabel(rhs.mid(colon + 1));
            rhs = rhs.left(colon).trimmed();
        }
        if (lhs.isEmpty() || rhs.isEmpty())
            continue;
        const int a = ensure(mapId(lhs, true));
        const int b = ensure(mapId(rhs, false));
        if (a < 0 || b < 0)
            continue;
        GEdge e;
        e.from = a;
        e.to = b;
        e.label = label;
        e.head = MermaidDiagram::HeadArrow;
        gedges.append(e);
    }

    if (snodes.isEmpty()) {
        *error = I18n::translate(QStringLiteral("状态图里没有找到状态"));
        return nullptr;
    }

    QVector<GNode> gnodes;
    gnodes.reserve(snodes.size());
    for (const StNode &s : snodes) {
        GNode gn;
        gn.id = s.id;
        gn.label = s.label;
        gn.shape = s.shape;
        gn.size = measureNodeSize(s.label, s.shape, {}, font, fm);
        gnodes.append(gn);
    }

    auto result = std::make_shared<MermaidDiagram>();
    result->m_kind = QStringLiteral("state");
    result->m_fontPx = pixelSize;
    result->m_fontFamily = fontFamily;
    QVector<GGroup> noGroups;
    layoutGraph(result, gnodes, gedges, noGroups, dir, font, fm, maxWidth);
    return result;
}

// ---------------------------------------------------------------------------
// ER 图
// ---------------------------------------------------------------------------

// ER 基数编码：
//   1 = 恰好一 (|| / ||)   2 = 零或一 (|o / o|)   3 = 一或多 (}| / |{)   4 = 零或多 (}o / o{)
// ER 基数编码：
//   1 = 恰好一 (||)   2 = 零或一 (|o / o|)   3 = 一或多 (}| / |{)   4 = 零或多 (}o / o{)
// 左右两端按各自基数独立编码，绘制时镜像对称。
int erCardinalityCode(const QString &card, bool isLeftEnd)
{
    Q_UNUSED(isLeftEnd);
    const QString t = card.trimmed();
    const bool many = t.contains(QLatin1Char('{')) || t.contains(QLatin1Char('}'));
    const bool zero = t.contains(QLatin1Char('o'));
    if (many)
        return zero ? 4 : 3;
    if (zero)
        return 2;
    if (t.contains(QLatin1Char('|')))
        return 1;
    return 0;
}

std::shared_ptr<MermaidDiagram> buildEr(const QStringList &lines, const QString &fontFamily,
                                        int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);

    struct Entity {
        QString id;
        QString label;
        QStringList attrs;
    };
    QVector<Entity> ents;
    QHash<QString, int> idx;
    auto ensure = [&](const QString &raw) -> int {
        QString id = stripQuotes(raw).trimmed();
        if (id.isEmpty())
            return -1;
        auto it = idx.constFind(id);
        if (it != idx.constEnd())
            return it.value();
        Entity e;
        e.id = id;
        e.label = id;
        ents.append(e);
        idx.insert(id, int(ents.size()) - 1);
        return int(ents.size()) - 1;
    };

    QVector<GEdge> gedges;
    QString dir = QStringLiteral("TD");
    QString currentEntity;
    bool inBlock = false;
    for (int i = 1; i < lines.size(); ++i) {
        QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("%%")))
            continue;
        if (inBlock) {
            if (line == QLatin1String("}")) {
                inBlock = false;
                currentEntity.clear();
                continue;
            }
            const int ei = idx.value(currentEntity, -1);
            if (ei >= 0) {
                QString a = line;
                if (a.size() >= 2 && a.startsWith(QLatin1Char('"')) && a.endsWith(QLatin1Char('"')))
                    a = a.mid(1, a.size() - 2);
                ents[ei].attrs.append(a.trimmed());
            }
            continue;
        }
        if (line.startsWith(QLatin1String("direction "))) {
            const QString d = line.mid(10).trimmed().toUpper();
            if (d == QLatin1String("LR") || d == QLatin1String("RL") || d == QLatin1String("BT")
                || d == QLatin1String("TD") || d == QLatin1String("TB"))
                dir = (d == QLatin1String("TB")) ? QStringLiteral("TD") : d;
            continue;
        }
        if (line.endsWith(QLatin1Char('{'))) {
            const QString name = line.left(line.size() - 1).trimmed();
            const int ei = ensure(name);
            if (ei >= 0) {
                inBlock = true;
                currentEntity = ents[ei].id;
            }
            continue;
        }
        // 关系：A ||--o{ B : label（虚线关系 .. 同样可能带标签）
        QString rel = line;
        QString label;
        const int colon = rel.indexOf(QLatin1Char(':'));
        const int dash = rel.indexOf(QLatin1String("--"));
        const int dotdot = rel.indexOf(QLatin1String(".."));
        int sep = -1;
        bool dotted = false;
        if (dash >= 0 && (dotdot < 0 || dash < dotdot)) {
            sep = dash;
        } else if (dotdot >= 0) {
            sep = dotdot;
            dotted = true;
        }
        if (sep >= 0 && colon > sep) {
            label = normalizeLabel(rel.mid(colon + 1));
            rel = rel.left(colon).trimmed();
        }
        if (sep < 0)
            continue;
        // 找到左右两侧实体的边界：卡片符号由 |、o、{、} 组成
        // 只识别 Mermaid 合法的两字符基数标记（左端 `|o`/`}|`/`}o`，右端 `o|`/`|{`/`o{`，两端通用 `||` 及对称写法），
        // 避免把实体名末尾的字母 `o` 误当成基数吞掉。
        static const QStringList kCards = {
            QStringLiteral("||"), QStringLiteral("|o"), QStringLiteral("o|"),
            QStringLiteral("}|"), QStringLiteral("|{"), QStringLiteral("}o"), QStringLiteral("o{")
        };
        auto matchCardAt = [](const QString &text, int startPos, bool leftSide, QString *card, QString *name) {
            const QString tail = text.mid(startPos);
            for (const QString &c : kCards) {
                if (!tail.startsWith(c))
                    continue;
                *card = c;
                *name = leftSide ? text.left(startPos).trimmed() : tail.mid(c.size()).trimmed();
                return true;
            }
            return false;
        };
        auto splitSide = [&](const QString &s, bool leftSide, QString *card, QString *name) {
            const QString t = s.trimmed();
            card->clear();
            name->clear();
            if (leftSide) {
                if (t.size() >= 2 && matchCardAt(t, t.size() - 2, true, card, name))
                    return;
                if (t.endsWith(QLatin1Char('|'))) {
                    *card = QStringLiteral("|");
                    *name = t.left(t.size() - 1).trimmed();
                    return;
                }
                *name = t;
            } else {
                if (matchCardAt(t, 0, false, card, name))
                    return;
                if (t.startsWith(QLatin1Char('|'))) {
                    *card = QStringLiteral("|");
                    *name = t.mid(1).trimmed();
                    return;
                }
                *name = t;
            }
        };
        QString lcard, lname, rcard, rname;
        splitSide(rel.left(sep), true, &lcard, &lname);
        splitSide(rel.mid(sep + 2), false, &rcard, &rname);
        const int a = ensure(lname);
        const int b = ensure(rname);
        if (a < 0 || b < 0)
            continue;
        GEdge e;
        e.from = a;
        e.to = b;
        e.label = label;
        e.style = dotted ? 1 : 0;
        e.head = MermaidDiagram::HeadNone;
        e.erHeadCode = erCardinalityCode(rcard, false);
        e.erTailCode = erCardinalityCode(lcard, true);
        gedges.append(e);
    }

    if (ents.isEmpty()) {
        *error = I18n::translate(QStringLiteral("ER 图里没有找到实体"));
        return nullptr;
    }

    QVector<GNode> gnodes;
    gnodes.reserve(ents.size());
    for (const Entity &en : ents) {
        GNode gn;
        gn.id = en.id;
        gn.label = en.label;
        gn.shape = MermaidDiagram::ShapeEntity;
        gn.detail = en.attrs;
        gn.size = measureNodeSize(en.label, gn.shape, en.attrs, font, fm, &gn.titleH);
        gnodes.append(gn);
    }

    auto result = std::make_shared<MermaidDiagram>();
    result->m_kind = QStringLiteral("er");
    result->m_fontPx = pixelSize;
    result->m_fontFamily = fontFamily;
    QVector<GGroup> noGroups;
    layoutGraph(result, gnodes, gedges, noGroups, dir, font, fm, maxWidth, false, true);
    return result;
}

// ---------------------------------------------------------------------------
// 饼图
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildPie(const QStringList &lines, const QString &fontFamily,
                                         int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);

    QString title;
    QVector<QPair<QString, qreal>> items;
    for (int i = 0; i < lines.size(); ++i) {
        QString line = lines.at(i).trimmed();
        if (i == 0) {
            // pie title xxx
            const int tpos = line.indexOf(QLatin1String("title "), Qt::CaseInsensitive);
            if (tpos >= 0)
                title = normalizeLabel(line.mid(tpos + 6));
            continue;
        }
        if (line.isEmpty() || line.startsWith(QLatin1String("%%")))
            continue;
        if (line.startsWith(QLatin1String("title "), Qt::CaseInsensitive)) {
            title = normalizeLabel(line.mid(6));
            continue;
        }
        if (line.startsWith(QLatin1String("showData")) || line.startsWith(QLatin1String("accTitle"))
            || line.startsWith(QLatin1String("accDescr")))
            continue;
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon <= 0)
            continue;
        QString name = stripQuotes(line.left(colon));
        bool ok = false;
        const qreal val = line.mid(colon + 1).trimmed().toDouble(&ok);
        if (!ok || val <= 0 || name.isEmpty())
            continue;
        items.append(qMakePair(name, val));
    }
    if (items.isEmpty()) {
        *error = I18n::translate(QStringLiteral("饼图里没有有效数据"));
        return nullptr;
    }
    qreal total = 0;
    for (const auto &it : items)
        total += it.second;

    auto result = std::make_shared<MermaidDiagram>();
    result->m_kind = QStringLiteral("pie");
    result->m_fontPx = pixelSize;
    result->m_fontFamily = fontFamily;

    const qreal pad = 16;
    const qreal R = 88;
    const qreal lh = fm.lineSpacing();
    qreal top = pad;
    if (!title.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(pad, top, 1, lh + 4);
        td.text = title;
        td.role = 2;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        result->m_texts.append(td);
        top += lh + 12;
    }
    const QPointF center(pad + R, top + R);
    const QRectF circle(center.x() - R, center.y() - R, R * 2, R * 2);

    int slot = 0;
    qreal startDeg = 90;
    for (const auto &it : items) {
        const qreal span = it.second / total * 360.0;
        MermaidDiagram::SliceDraw sd;
        sd.slot = slot++;
        sd.path.moveTo(center);
        sd.path.arcTo(circle, startDeg, -span);
        sd.path.closeSubpath();
        result->m_slices.append(sd);
        startDeg -= span;
    }
    // 标题宽度按文字定
    if (!title.isEmpty()) {
        const qreal tw = measureLabel(title, fm, 420).width();
        result->m_texts[0].rect = QRectF(pad, pad, qMin<qreal>(tw + 8, 440), lh + 4);
    }

    const qreal legendX = pad + R * 2 + 28;
    qreal legendW = 0;
    for (int i = 0; i < items.size(); ++i) {
        const qreal pct = items[i].second / total * 100.0;
        const QString txt = QStringLiteral("%1  %2%").arg(items[i].first, QString::number(pct, 'f', (pct >= 10 || pct == int(pct)) ? 0 : 1));
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(legendX + 20, top + i * (lh + 10), 1, lh);
        td.text = txt;
        td.role = 0;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        result->m_texts.append(td);
        legendW = qMax(legendW, measureLabel(txt, fm, 240).width() + 20);
    }
    for (int i = 0; i < result->m_texts.size(); ++i) {
        if (i == 0 && !title.isEmpty())
            continue;
    }
    // 图例文字宽度回填
    int ti = title.isEmpty() ? 0 : 1;
    for (int i = 0; i < items.size(); ++i) {
        const qreal pct = items[i].second / total * 100.0;
        const QString txt = QStringLiteral("%1  %2%").arg(items[i].first, QString::number(pct, 'f', (pct >= 10 || pct == int(pct)) ? 0 : 1));
        result->m_texts[ti + i].rect.setWidth(measureLabel(txt, fm, 240).width() + 8);
    }

    const qreal legendH = items.size() * (lh + 10) - 10;
    const qreal contentH = qMax(R * 2, legendH);
    const qreal naturalW = pad * 2 + R * 2 + 28 + qMax<qreal>(legendW, 60);
    const qreal naturalH = top + contentH + pad;
    result->m_naturalSize = QSizeF(naturalW, naturalH);
    result->m_scale = (maxWidth > 0 && naturalW > maxWidth) ? (maxWidth / naturalW) : 1.0;
    return result;
}

// ---------------------------------------------------------------------------
// 甘特图
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildGantt(const QStringList &lines, const QString &fontFamily,
                                           int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);

    struct Task {
        QString name;
        QString id;
        QDate start;
        qreal days = 1;
        int section = 0;
        bool milestone = false;
        bool hasStart = false;
    };
    struct Section {
        QString name;
        int index = 0;
    };
    QString title;
    QString dateFmt = QStringLiteral("yyyy-MM-dd");
    QVector<Task> tasks;
    QVector<Section> sections;
    QHash<QString, int> idToTask;
    int curSection = 0;

    auto normalizeDateFmt = [](const QString &f) {
        QString out = f;
        out.replace(QLatin1String("YYYY"), QLatin1String("yyyy"));
        out.replace(QLatin1String("YY"), QLatin1String("yy"));
        out.replace(QLatin1String("DD"), QLatin1String("dd"));
        return out;
    };

    for (int i = 1; i < lines.size(); ++i) {
        QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1String("%%")))
            continue;
        if (line.startsWith(QLatin1String("title "))) {
            title = normalizeLabel(line.mid(6));
            continue;
        }
        if (line.startsWith(QLatin1String("dateFormat "))) {
            dateFmt = normalizeDateFmt(line.mid(11).trimmed());
            continue;
        }
        if (line.startsWith(QLatin1String("excludes")) || line.startsWith(QLatin1String("axisFormat"))
            || line.startsWith(QLatin1String("todayMarker")) || line.startsWith(QLatin1String("tickInterval"))
            || line.startsWith(QLatin1String("weekday")) || line.startsWith(QLatin1String("inclusive")))
            continue;
        if (line.startsWith(QLatin1String("section "))) {
            curSection = int(sections.size());
            Section s;
            s.name = line.mid(8).trimmed();
            s.index = curSection;
            sections.append(s);
            continue;
        }
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon <= 0)
            continue;
        Task t;
        t.name = line.left(colon).trimmed();
        t.section = curSection;
        const QStringList fields = line.mid(colon + 1).split(QLatin1Char(','), Qt::SkipEmptyParts);
        for (QString f : fields) {
            f = f.trimmed();
            if (f.isEmpty())
                continue;
            const QString low = f.toLower();
            if (low == QLatin1String("crit") || low == QLatin1String("done")
                || low == QLatin1String("active") || low == QLatin1String("vert")) {
                continue;
            }
            if (low == QLatin1String("milestone")) {
                t.milestone = true;
                continue;
            }
            if (low.startsWith(QLatin1String("after "))) {
                const QString dep = f.mid(6).trimmed().section(QLatin1Char(' '), 0, 0);
                auto it = idToTask.constFind(dep);
                if (it != idToTask.constEnd()) {
                    const Task &prev = tasks.at(it.value());
                    t.start = prev.start.addDays(qCeil(prev.days));
                    t.hasStart = true;
                }
                continue;
            }
            const QDate d = QDate::fromString(f, dateFmt);
            if (d.isValid()) {
                t.start = d;
                t.hasStart = true;
                continue;
            }
            static const QRegularExpression durRe(QStringLiteral("^(\\d+(?:\\.\\d+)?)\\s*(d|w|h|m)$"),
                                                  QRegularExpression::CaseInsensitiveOption);
            const QRegularExpressionMatch m = durRe.match(f);
            if (m.hasMatch()) {
                qreal v = m.captured(1).toDouble();
                const QString unit = m.captured(2).toLower();
                if (unit == QLatin1String("w"))
                    v *= 7;
                else if (unit == QLatin1String("h"))
                    v /= 24.0;
                else if (unit == QLatin1String("m"))
                    v /= 1440.0;
                t.days = qMax<qreal>(0.2, v);
                continue;
            }
            // 其余视作 id
            if (t.id.isEmpty() && !f.contains(QLatin1Char(' ')))
                t.id = f;
        }
        if (!t.id.isEmpty())
            idToTask.insert(t.id, int(tasks.size()));
        tasks.append(t);
    }
    // 没写起始日期的任务按上一个任务结束时间顺延
    for (int i = 0; i < tasks.size(); ++i) {
        if (!tasks[i].start.isValid() && i > 0 && tasks[i - 1].start.isValid())
            tasks[i].start = tasks[i - 1].start.addDays(qCeil(tasks[i - 1].days));
    }
    QVector<Task> valid;
    for (const Task &t : tasks)
        if (t.start.isValid())
            valid.append(t);
    if (valid.isEmpty()) {
        *error = I18n::translate(QStringLiteral("甘特图里没有找到有效任务"));
        return nullptr;
    }
    tasks = valid;

    QDate minD = tasks.first().start;
    QDate maxD = tasks.first().start.addDays(qMax<int>(1, qCeil(tasks.first().days)));
    for (const Task &t : tasks) {
        if (t.start < minD)
            minD = t.start;
        const QDate end = t.start.addDays(qMax<int>(1, qCeil(t.days)));
        if (end > maxD)
            maxD = end;
    }
    const int totalDays = qMax(1, int(minD.daysTo(maxD)));

    auto result = std::make_shared<MermaidDiagram>();
    result->m_kind = QStringLiteral("gantt");
    result->m_fontPx = pixelSize;
    result->m_fontFamily = fontFamily;

    const qreal pad = 16;
    const qreal lh = fm.lineSpacing();
    qreal maxLabelW = 80;
    for (const Task &t : tasks)
        maxLabelW = qMax(maxLabelW, measureLabel(t.name, fm, 200).width() + 20);
    for (const Section &s : sections)
        maxLabelW = qMax(maxLabelW, measureLabel(s.name, fm, 200).width() + 20);
    const qreal labelW = qMin<qreal>(maxLabelW, 200);
    const qreal chartW = 420;
    const qreal chartX = pad + labelW + 20;
    qreal y = pad;
    if (!title.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(pad, y, labelW + 20 + chartW, lh + 6);
        td.text = title;
        td.role = 2;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        result->m_texts.append(td);
        y += lh + 14;
    }
    // 轴：起止与中点日期
    const qreal axisY = y + lh;
    for (int k = 0; k < 3; ++k) {
        const qreal ratio = k == 0 ? 0.0 : (k == 1 ? 0.5 : 1.0);
        const qreal x = chartX + chartW * ratio;
        const QDate d = minD.addDays(int(totalDays * ratio));
        MermaidDiagram::TextDraw td;
        td.role = 1;
        td.sizeScale = 0.9;
        const QString dtxt = d.toString(QStringLiteral("yyyy-MM-dd"));
        const qreal w = measureLabel(dtxt, fm, 120).width();
        qreal tx = x;
        if (k == 0)
            tx = x;
        else if (k == 2)
            tx = x - w;
        else
            tx = x - w / 2.0;
        td.rect = QRectF(tx, y, w + 4, lh);
        td.text = dtxt;
        td.align = (k == 0 ? Qt::AlignLeft : (k == 2 ? Qt::AlignRight : Qt::AlignHCenter)) | Qt::AlignVCenter;
        result->m_texts.append(td);
        result->m_lines.append(qMakePair(QLineF(x, axisY, x, 0), false));
    }
    result->m_lines.append(qMakePair(QLineF(chartX, axisY, chartX + chartW, axisY), false));
    y = axisY + 8;
    const int gridLineStart = result->m_lines.size() - 4;

    const qreal rowH = 26;
    int lastSection = -1;
    for (const Task &t : tasks) {
        if (t.section != lastSection) {
            lastSection = t.section;
            QString sname;
            for (const Section &s : sections)
                if (s.index == t.section)
                    sname = s.name;
            if (sname.isEmpty())
                sname = I18n::translate(QStringLiteral("任务"));
            MermaidDiagram::TextDraw td;
            td.rect = QRectF(pad, y, labelW + 20 + chartW, lh + 4);
            td.text = sname;
            td.role = 2;
            td.align = Qt::AlignLeft | Qt::AlignVCenter;
            result->m_texts.append(td);
            y += lh + 8;
        }
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(pad + 6, y, labelW, rowH);
        td.text = t.name;
        td.role = 0;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        result->m_texts.append(td);

        const qreal startRatio = qreal(minD.daysTo(t.start)) / totalDays;
        const qreal lenRatio = qMax<qreal>(0.5, t.days) / totalDays;
        MermaidDiagram::BarDraw bd;
        bd.slot = qMax(0, t.section);
        if (t.milestone) {
            bd.milestone = true;
            bd.rect = QRectF(chartX + chartW * startRatio - 7, y + rowH / 2.0 - 7, 14, 14);
        } else {
            bd.rect = QRectF(chartX + chartW * startRatio, y + 4, qMax<qreal>(10, chartW * lenRatio), rowH - 8);
        }
        result->m_bars.append(bd);
        y += rowH;
    }
    const qreal naturalH = y + pad;
    const qreal naturalW = pad * 2 + labelW + 20 + chartW;
    // 网格竖线延伸到图表末尾
    for (int i = 0; i < 3; ++i) {
        QLineF &ln = result->m_lines[gridLineStart + i].first;
        ln.setP2(QPointF(ln.x2(), y));
    }
    result->m_naturalSize = QSizeF(naturalW, naturalH);
    result->m_scale = (maxWidth > 0 && naturalW > maxWidth) ? (maxWidth / naturalW) : 1.0;
    return result;
}

// ---------------------------------------------------------------------------
// mindmap：按缩进建树，从左到右排成树状导图（圆角节点 + 平滑连线）
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildMindmap(const QStringList &lines, const QString &fontFamily,
                                             int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);

    auto stripMindLabel = [](QString s) {
        s = s.trimmed();
        static const QRegularExpression iconRe(QStringLiteral("\\s*::icon\\([^)]*\\)\\s*$"));
        s.remove(iconRe);
        s = s.trimmed();
        if (s.isEmpty())
            return s;
        static const QRegularExpression leadIcon(QStringLiteral("^::icon\\([^)]*\\)\\s*"));
        s.remove(leadIcon);
        // 形式：id[文字] / id(文字) / id((文字)) / id{文字} / id{{文字}}；
        // 仅当前缀是纯标识符（或为空）时才按包裹语法取内部文字，避免误伤正文里的括号。
        int wrap = -1;
        for (int i = 0; i < s.size(); ++i) {
            const QChar c = s.at(i);
            if (c == QLatin1Char('[') || c == QLatin1Char('(') || c == QLatin1Char('{')) {
                wrap = i;
                break;
            }
        }
        if (wrap >= 0) {
            const QString prefix = s.left(wrap).trimmed();
            bool plainPrefix = !prefix.contains(QLatin1Char(' ')) && !prefix.contains(QLatin1Char('\t'));
            const QChar open = s.at(wrap);
            const QChar close = open == QLatin1Char('[') ? QLatin1Char(']')
                              : (open == QLatin1Char('(') ? QLatin1Char(')') : QLatin1Char('}'));
            if (plainPrefix && s.endsWith(close)) {
                QString inner = s.mid(wrap + 1, s.size() - wrap - 2).trimmed();
                while (inner.size() >= 2 && inner.startsWith(open) && inner.endsWith(close))
                    inner = inner.mid(1, inner.size() - 2).trimmed();
                if (!inner.isEmpty())
                    return normalizeLabel(inner);
            }
        }
        if (s.size() >= 2 && s.startsWith(QLatin1Char('"')) && s.endsWith(QLatin1Char('"')))
            s = s.mid(1, s.size() - 2).trimmed();
        return s;
    };

    struct MNode {
        QString label;
        int parent = -1;
        int depth = 0;
        QVector<int> children;
        QSizeF size;
        QPointF pos;
    };
    QVector<MNode> nodes;
    QVector<int> stack;
    QVector<int> stackIndent;

    for (int i = 1; i < lines.size(); ++i) {
        const QString raw = lines.at(i);
        const QString t = raw.trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1String("%%")) || t.startsWith(QLatin1String("::icon")))
            continue;
        QString label = stripMindLabel(t);
        if (label.isEmpty())
            continue;
        int indent = 0;
        for (const QChar c : raw) {
            if (c == QLatin1Char(' '))
                ++indent;
            else if (c == QLatin1Char('\t'))
                indent += 4;
            else
                break;
        }
        MNode mn;
        mn.label = label;
        if (nodes.isEmpty()) {
            mn.depth = 0;
            nodes.append(mn);
            stack.append(0);
            stackIndent.append(indent);
            continue;
        }
        while (stack.size() > 1 && indent <= stackIndent.last()) {
            stack.removeLast();
            stackIndent.removeLast();
        }
        const int parent = stack.last();
        mn.parent = parent;
        mn.depth = nodes.at(parent).depth + 1;
        nodes.append(mn);
        const int idx = int(nodes.size()) - 1;
        nodes[parent].children.append(idx);
        stack.append(idx);
        stackIndent.append(indent);
    }
    if (nodes.isEmpty()) {
        *error = I18n::translate(QStringLiteral("思维导图里没有找到节点"));
        return nullptr;
    }

    for (MNode &mn : nodes) {
        const int shape = mn.parent < 0 ? int(MermaidDiagram::ShapeStadium) : int(MermaidDiagram::ShapeRound);
        mn.size = measureNodeSize(mn.label, shape, {}, font, fm);
    }
    const qreal pad = 16;
    const qreal rowGap = qMax<qreal>(10, fm.lineSpacing() * 0.55);
    const qreal colGap = qMax<qreal>(40, fm.lineSpacing() * 2.6);
    int maxDepth = 0;
    for (const MNode &mn : nodes)
        maxDepth = qMax(maxDepth, mn.depth);
    QVector<qreal> maxW(maxDepth + 1, 0);
    for (const MNode &mn : nodes)
        maxW[mn.depth] = qMax(maxW[mn.depth], mn.size.width());
    QVector<qreal> colX(maxDepth + 1, pad);
    for (int d = 1; d <= maxDepth; ++d)
        colX[d] = colX[d - 1] + maxW[d - 1] + colGap;

    qreal yCursor = pad;
    std::function<qreal(int)> assign = [&](int idx) -> qreal {
        MNode &mn = nodes[idx];
        if (mn.children.isEmpty()) {
            const qreal cy = yCursor + mn.size.height() / 2.0;
            yCursor += mn.size.height() + rowGap;
            mn.pos = QPointF(colX[mn.depth], cy - mn.size.height() / 2.0);
            return cy;
        }
        qreal firstC = 0, lastC = 0;
        for (int k = 0; k < mn.children.size(); ++k) {
            const qreal cy = assign(mn.children.at(k));
            if (k == 0)
                firstC = cy;
            lastC = cy;
        }
        const qreal cy = (firstC + lastC) / 2.0;
        mn.pos = QPointF(colX[mn.depth], cy - mn.size.height() / 2.0);
        return cy;
    };
    assign(0);

    auto out = std::make_shared<MermaidDiagram>();
    out->m_kind = QStringLiteral("mindmap");
    out->m_fontPx = pixelSize;
    out->m_fontFamily = fontFamily;

    qreal maxRight = 0;
    qreal maxBottom = 0;
    for (const MNode &mn : nodes) {
        MermaidDiagram::NodeDraw nd;
        nd.rect = QRectF(mn.pos, mn.size);
        nd.shape = mn.parent < 0 ? MermaidDiagram::ShapeStadium : MermaidDiagram::ShapeRound;
        nd.label = mn.label;
        out->m_nodes.append(nd);
        maxRight = qMax(maxRight, nd.rect.right());
        maxBottom = qMax(maxBottom, nd.rect.bottom());
    }
    for (int i = 1; i < nodes.size(); ++i) {
        const MNode &child = nodes.at(i);
        if (child.parent < 0)
            continue;
        const QRectF pr(nodes.at(child.parent).pos, nodes.at(child.parent).size);
        const QRectF cr(child.pos, child.size);
        const QPointF s(pr.right(), pr.center().y());
        const QPointF t(cr.left(), cr.center().y());
        const qreal midX = (s.x() + t.x()) / 2.0;
        MermaidDiagram::EdgeDraw ed;
        ed.path.moveTo(s);
        ed.path.cubicTo(QPointF(midX, s.y()), QPointF(midX, t.y()), t);
        ed.tip = t;
        ed.dir = normalized(t - QPointF(midX, t.y()));
        ed.head = MermaidDiagram::HeadNone;
        out->m_edges.append(ed);
    }
    const qreal naturalW = maxRight + pad;
    const qreal naturalH = maxBottom + pad;
    out->m_naturalSize = QSizeF(naturalW, naturalH);
    out->m_scale = (maxWidth > 0 && naturalW > maxWidth) ? (maxWidth / naturalW) : 1.0;
    return out;
}

// ---------------------------------------------------------------------------
// timeline：按时期卡片时间轴（自动换行 / 分组）
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildTimeline(const QStringList &lines, const QString &fontFamily,
                                              int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);

    struct Period {
        QString period;
        QStringList events;
    };
    struct Section {
        QString name;
        QVector<Period> periods;
    };
    QString title;
    QVector<Section> sections;
    Section *cur = nullptr;
    for (int i = 1; i < lines.size(); ++i) {
        const QString t = lines.at(i).trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1String("%%")))
            continue;
        if (t.startsWith(QLatin1String("title "))) {
            title = normalizeLabel(t.mid(6));
            continue;
        }
        if (t.startsWith(QLatin1String("section "))) {
            Section s;
            s.name = normalizeLabel(t.mid(8));
            sections.append(s);
            cur = &sections.last();
            continue;
        }
        if (t.startsWith(QLatin1String("tickInterval")) || t.startsWith(QLatin1String("axisFormat")))
            continue;
        const QStringList parts = t.split(QLatin1Char(':'));
        QStringList clean;
        for (const QString &p : parts) {
            const QString v = normalizeLabel(p);
            if (!v.isEmpty())
                clean.append(v);
        }
        if (clean.isEmpty())
            continue;
        if (!cur) {
            sections.append(Section());
            cur = &sections.last();
        }
        Period p;
        p.period = clean.first();
        for (int k = 1; k < clean.size(); ++k)
            p.events.append(clean.at(k));
        cur->periods.append(p);
    }
    int totalPeriods = 0;
    for (const Section &s : sections)
        totalPeriods += s.periods.size();
    if (totalPeriods == 0) {
        *error = I18n::translate(QStringLiteral("时间轴里没有找到时期"));
        return nullptr;
    }

    auto out = std::make_shared<MermaidDiagram>();
    out->m_kind = QStringLiteral("timeline");
    out->m_fontPx = pixelSize;
    out->m_fontFamily = fontFamily;

    const qreal lh = fm.lineSpacing();
    const qreal pad = 16;
    const qreal targetW = maxWidth > 0 ? qBound<qreal>(320, maxWidth, 980) : 920;
    const qreal gap = 14;
    int cols = int((targetW - pad * 2 + gap) / (190 + gap));
    cols = qBound(1, cols, 5);
    const qreal cardW = (targetW - pad * 2 - gap * (cols - 1)) / cols;
    qreal y = pad;
    if (!title.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(pad, y, targetW - pad * 2, lh + 8);
        td.text = title;
        td.role = 2;
        td.sizeScale = 1.12;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        out->m_texts.append(td);
        y += lh + 18;
    }

    for (const Section &sec : sections) {
        if (!sec.name.isEmpty()) {
            MermaidDiagram::TextDraw td;
            td.rect = QRectF(pad, y, targetW - pad * 2, lh + 6);
            td.text = sec.name;
            td.role = 3;
            td.align = Qt::AlignLeft | Qt::AlignVCenter;
            out->m_texts.append(td);
            y += lh + 12;
        }
        int col = 0;
        qreal rowTop = y;
        qreal rowH = 0;
        QVector<QRectF> rowHeaders;
        auto flushRow = [&]() {
            const qreal cy = rowHeaders.isEmpty() ? 0 : rowHeaders.first().center().y();
            for (int k = 1; k < rowHeaders.size(); ++k) {
                const QRectF &a = rowHeaders.at(k - 1);
                const QRectF &b = rowHeaders.at(k);
                MermaidDiagram::EdgeDraw ed;
                const QPointF s(a.right() + 2, cy);
                const QPointF t(b.left() - 2, cy);
                ed.path.moveTo(s);
                ed.path.lineTo(t);
                ed.tip = t;
                ed.dir = normalized(t - s);
                ed.head = MermaidDiagram::HeadNone;
                out->m_edges.append(ed);
            }
            rowHeaders.clear();
        };
        for (const Period &p : sec.periods) {
            if (col >= cols) {
                flushRow();
                y = rowTop + rowH + gap;
                rowTop = y;
                rowH = 0;
                col = 0;
            }
            const qreal x = pad + col * (cardW + gap);
            const QStringList evLines = p.events;
            QString body;
            for (int k = 0; k < evLines.size(); ++k)
                body += (k == 0 ? QStringLiteral("• ") : QStringLiteral("\n• ")) + evLines.at(k);
            const QSizeF ph = measureLabel(p.period, fm, cardW - 20);
            const QSizeF bh = body.isEmpty() ? QSizeF(0, 0) : measureLabel(body, fm, cardW - 20);
            const qreal headH = qMax<qreal>(lh + 12, ph.height() + 12);
            const qreal bodyH = body.isEmpty() ? 0 : bh.height() + 14;
            MermaidDiagram::BoxDraw head;
            head.rect = QRectF(x, rowTop, cardW, headH);
            head.text = p.period;
            head.style = 1;
            out->m_boxes.append(head);
            rowHeaders.append(head.rect);
            if (!body.isEmpty()) {
                MermaidDiagram::BoxDraw bd;
                bd.rect = QRectF(x, rowTop + headH + 4, cardW, bodyH);
                bd.text = body;
                bd.style = 0;
                out->m_boxes.append(bd);
            }
            rowH = qMax(rowH, headH + (body.isEmpty() ? 0 : bodyH + 4));
            ++col;
        }
        flushRow();
        if (rowH > 0)
            y = rowTop + rowH + gap + 6;
    }

    const qreal naturalW = targetW;
    const qreal naturalH = y + pad;
    out->m_naturalSize = QSizeF(naturalW, naturalH);
    out->m_scale = (maxWidth > 0 && naturalW > maxWidth) ? (maxWidth / naturalW) : 1.0;
    return out;
}

// ---------------------------------------------------------------------------
// journey（userJourney）：按阶段分组的任务行 + 评分条
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildJourney(const QStringList &lines, const QString &fontFamily,
                                             int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);
    struct Task {
        QString name;
        int score = 1;
        QString actors;
    };
    struct Stage {
        QString name;
        QVector<Task> tasks;
    };
    QString title;
    QVector<Stage> stages;
    Stage *cur = nullptr;
    for (int i = 1; i < lines.size(); ++i) {
        const QString t = lines.at(i).trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1String("%%")))
            continue;
        if (t.startsWith(QLatin1String("title "))) {
            title = normalizeLabel(t.mid(6));
            continue;
        }
        if (t.startsWith(QLatin1String("section "))) {
            Stage st;
            st.name = normalizeLabel(t.mid(8));
            stages.append(st);
            cur = &stages.last();
            continue;
        }
        const int c1 = t.indexOf(QLatin1Char(':'));
        if (c1 <= 0)
            continue;
        const QString name = normalizeLabel(t.left(c1));
        const QString rest = t.mid(c1 + 1);
        const int c2 = rest.indexOf(QLatin1Char(':'));
        const QString scoreTxt = c2 >= 0 ? rest.left(c2).trimmed() : rest.trimmed();
        const QString actors = c2 >= 0 ? normalizeLabel(rest.mid(c2 + 1)) : QString();
        bool ok = false;
        int score = scoreTxt.toInt(&ok);
        if (!ok)
            score = 3;
        score = qBound(1, score, 5);
        if (!cur) {
            stages.append(Stage());
            cur = &stages.last();
        }
        Task tk;
        tk.name = name;
        tk.score = score;
        tk.actors = actors;
        cur->tasks.append(tk);
    }
    int count = 0;
    for (const Stage &st : stages)
        count += st.tasks.size();
    if (count == 0) {
        *error = I18n::translate(QStringLiteral("用户旅程图里没有找到任务"));
        return nullptr;
    }

    auto out = std::make_shared<MermaidDiagram>();
    out->m_kind = QStringLiteral("journey");
    out->m_fontPx = pixelSize;
    out->m_fontFamily = fontFamily;

    const qreal lh = fm.lineSpacing();
    const qreal pad = 14;
    // 窄屏（手机竖屏）按版心宽度排版，所有内容严格限制在 [pad, targetW - pad] 内，不画到外面。
    const qreal targetW = maxWidth > 0 ? qBound<qreal>(260, maxWidth, 820) : 760;
    const qreal innerW = qMax<qreal>(80, targetW - pad * 2);

    // 文字折行测量：所有标题、任务名、角色名都按分配宽度换行测高，杜绝超框。
    auto wrappedSize = [&](const QString &text, const QFont &f, qreal width) -> QSizeF {
        const QFontMetricsF m(f);
        const QRectF br = m.boundingRect(QRectF(0, 0, qMax<qreal>(20, width), 100000),
                                         Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, text);
        return QSizeF(qMin<qreal>(width, qMax<qreal>(1, br.width())),
                      qMax<qreal>(m.lineSpacing(), br.height()));
    };

    qreal y = pad;
    if (!title.isEmpty()) {
        QFont tf = font;
        tf.setBold(true);
        tf.setPixelSize(qMax(10, int(pixelSize * 1.12)));
        const QSizeF ts = wrappedSize(title, tf, innerW);
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(pad, y, innerW, ts.height() + 6);
        td.text = title;
        td.role = 2;
        td.sizeScale = 1.12;
        td.align = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap;
        out->m_texts.append(td);
        y += td.rect.height() + 10;
    }

    // 竖向任务卡片布局（手机窄屏最稳）：
    // 每个任务一张占满内宽的小卡片，卡片第一行是任务名称，第二行左侧 5 格评分条、右侧角色名。
    // 所有元素宽度之和严格 <= 内宽，角色名超长时自动折行并加高卡片。
    QFont actorFont = font;
    actorFont.setPixelSize(qMax(9, int(pixelSize * 0.88)));
    const qreal segW = 14;
    const qreal segGap = 4;
    const qreal scoreW = 5 * segW + 4 * segGap;
    const qreal innerGap = 10;

    for (const Stage &st : stages) {
        if (!st.name.isEmpty()) {
            const QSizeF ss = wrappedSize(st.name, font, innerW);
            MermaidDiagram::TextDraw td;
            td.rect = QRectF(pad, y, innerW, ss.height() + 4);
            td.text = st.name;
            td.role = 3;
            td.align = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap;
            out->m_texts.append(td);
            y += td.rect.height() + 6;
        }
        for (const Task &tk : st.tasks) {
            const qreal nameLineH = wrappedSize(tk.name, font, innerW - 20).height();
            const qreal barRowH = qMax<qreal>(14, QFontMetricsF(actorFont).lineSpacing());
            const bool hasActor = !tk.actors.isEmpty();
            // 若角色区宽度足够（>= 32px）就放第二行右侧，否则角色单独占一行
            const qreal actorsAvailW = innerW - 24 - scoreW - innerGap;
            const bool actorBeside = hasActor && actorsAvailW >= 36;
            const qreal actorBelowW = innerW - 20;
            const qreal actorH = hasActor
                    ? (actorBeside ? wrappedSize(tk.actors, actorFont, actorsAvailW).height()
                                   : wrappedSize(tk.actors, actorFont, actorBelowW).height())
                    : 0;
            const qreal cardH = nameLineH + 16 + barRowH + (actorBeside ? 0 : (hasActor ? actorH + 2 : 0)) + 6;

            MermaidDiagram::BoxDraw card;
            card.rect = QRectF(pad, y, innerW, cardH);
            card.text = tk.name;
            card.style = 0;
            card.text.clear();
            out->m_boxes.append(card);

            // 任务名文字放在卡片上方区域
            MermaidDiagram::TextDraw nameTd;
            nameTd.rect = QRectF(pad + 10, y + 5, innerW - 20, nameLineH + 4);
            nameTd.text = tk.name;
            nameTd.role = 0;
            nameTd.align = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap;
            out->m_texts.append(nameTd);

            const qreal row2Y = y + 12 + nameLineH;
            const qreal barY = row2Y + (barRowH - 10) / 2.0;
            const qreal scoreX = pad + 10;
            for (int s = 0; s < 5; ++s) {
                MermaidDiagram::BarDraw bd;
                bd.slot = s < tk.score ? 0 : 4;
                bd.rect = QRectF(scoreX + s * (segW + segGap), barY, segW, 10);
                out->m_bars.append(bd);
            }

            if (hasActor) {
                MermaidDiagram::TextDraw td;
                if (actorBeside) {
                    td.rect = QRectF(scoreX + scoreW + innerGap, row2Y - 2, actorsAvailW, barRowH + 4);
                    td.align = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap;
                } else {
                    td.rect = QRectF(pad + 10, row2Y + barRowH + 2, actorBelowW, actorH + 4);
                    td.align = Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap;
                }
                td.text = tk.actors;
                td.role = 1;
                td.sizeScale = 0.88;
                out->m_texts.append(td);
            }
            y += cardH + 8;
        }
        y += 6;
    }
    out->m_naturalSize = QSizeF(targetW, y + pad);
    out->m_scale = (maxWidth > 0 && targetW > maxWidth) ? (maxWidth / targetW) : 1.0;
    return out;
}

// ---------------------------------------------------------------------------
// gitGraph：分泳道提交图（branch / checkout / commit / merge / cherry-pick）
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildGitGraph(const QStringList &lines, const QString &fontFamily,
                                              int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);
    struct Commit {
        QString label;
        int lane = 0;
        QVector<int> parents;
    };
    struct Branch {
        QString name;
        int lane = 0;
        int head = -1;
    };
    QVector<Commit> commits;
    QVector<Branch> branches;
    QHash<QString, int> branchIndex;
    int curBranch = -1;
    auto findOrAddBranch = [&](const QString &name, int startHead) {
        auto it = branchIndex.constFind(name);
        if (it != branchIndex.constEnd())
            return it.value();
        Branch b;
        b.name = name;
        b.lane = int(branches.size());
        b.head = startHead;
        branches.append(b);
        const int idx = int(branches.size()) - 1;
        branchIndex.insert(name, idx);
        return idx;
    };
    curBranch = findOrAddBranch(QStringLiteral("main"), -1);
    int autoId = 0;
    auto parseId = [](const QString &rest) {
        static const QRegularExpression re(QStringLiteral("id\\s*:\\s*(?:\"([^\"]*)\"|(\\S+))"));
        const QRegularExpressionMatch m = re.match(rest);
        if (!m.hasMatch())
            return QString();
        return !m.captured(1).isEmpty() ? m.captured(1) : m.captured(2);
    };
    for (int i = 1; i < lines.size(); ++i) {
        QString t = lines.at(i).trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1String("%%")) || t.startsWith(QLatin1String("config"))
            || t.startsWith(QLatin1String("options")) || t.startsWith(QLatin1String("showBranches"))
            || t.startsWith(QLatin1String("showCommitLabel")) || t.startsWith(QLatin1String("orientation")))
            continue;
        const QString cmd = t.section(QLatin1Char(' '), 0, 0).toLower();
        const QString rest = t.section(QLatin1Char(' '), 1).trimmed();
        if (cmd == QLatin1String("commit")) {
            Commit c;
            c.lane = branches.at(curBranch).lane;
            c.label = parseId(rest);
            if (c.label.isEmpty())
                c.label = QString::number(++autoId);
            if (branches.at(curBranch).head >= 0)
                c.parents.append(branches.at(curBranch).head);
            commits.append(c);
            branches[curBranch].head = int(commits.size()) - 1;
        } else if (cmd == QLatin1String("branch")) {
            const QString name = rest.section(QLatin1Char(' '), 0, 0).trimmed();
            if (name.isEmpty())
                continue;
            const int fromHead = branches.at(curBranch).head;
            curBranch = findOrAddBranch(name, fromHead);
        } else if (cmd == QLatin1String("checkout") || cmd == QLatin1String("switch")) {
            const QString name = rest.section(QLatin1Char(' '), 0, 0).trimmed();
            if (name.isEmpty())
                continue;
            curBranch = findOrAddBranch(name, branches.at(curBranch).head);
        } else if (cmd == QLatin1String("merge")) {
            const QString name = rest.section(QLatin1Char(' '), 0, 0).trimmed();
            if (name.isEmpty())
                continue;
            auto it = branchIndex.constFind(name);
            if (it == branchIndex.constEnd())
                continue;
            Commit c;
            c.lane = branches.at(curBranch).lane;
            c.label = parseId(rest);
            if (c.label.isEmpty())
                c.label = QStringLiteral("merge ") + name;
            if (branches.at(curBranch).head >= 0)
                c.parents.append(branches.at(curBranch).head);
            const int other = branches.at(it.value()).head;
            if (other >= 0 && !c.parents.contains(other))
                c.parents.append(other);
            commits.append(c);
            branches[curBranch].head = int(commits.size()) - 1;
        } else if (cmd == QLatin1String("cherry-pick")) {
            const QString id = parseId(rest);
            if (id.isEmpty())
                continue;
            Commit c;
            c.lane = branches.at(curBranch).lane;
            c.label = QStringLiteral("pick ") + id;
            if (branches.at(curBranch).head >= 0)
                c.parents.append(branches.at(curBranch).head);
            commits.append(c);
            branches[curBranch].head = int(commits.size()) - 1;
        }
    }
    if (commits.isEmpty()) {
        *error = I18n::translate(QStringLiteral("gitGraph 里没有找到提交"));
        return nullptr;
    }
    auto out = std::make_shared<MermaidDiagram>();
    out->m_kind = QStringLiteral("gitGraph");
    out->m_fontPx = pixelSize;
    out->m_fontFamily = fontFamily;

    const qreal lh = fm.lineSpacing();
    const qreal pad = 16;
    qreal labelW = 48;
    for (const Branch &b : branches)
        labelW = qMax(labelW, measureLabel(b.name, fm, 140).width() + 12);
    const qreal colGap = qMax<qreal>(78, lh * 5.8);
    const qreal rowH = qMax<qreal>(64, lh * 3.4);
    const qreal x0 = pad + labelW + 26;
    const qreal y0 = pad + lh + 18;
    const int laneCount = int(branches.size());

    for (const Branch &b : branches) {
        const qreal cy = y0 + b.lane * rowH;
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(pad, cy - lh / 2.0, labelW, lh + 4);
        td.text = b.name;
        td.role = 3;
        td.sizeScale = 0.92;
        td.align = Qt::AlignRight | Qt::AlignVCenter;
        out->m_texts.append(td);
    }
    QVector<QPointF> centers(commits.size());
    for (int i = 0; i < commits.size(); ++i) {
        const QPointF c(x0 + i * colGap, y0 + commits.at(i).lane * rowH);
        centers[i] = c;
        MermaidDiagram::NodeDraw nd;
        nd.shape = MermaidDiagram::ShapeDot;
        nd.rect = QRectF(c.x() - 9, c.y() - 9, 18, 18);
        out->m_nodes.append(nd);
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(c.x() - colGap / 2.0 + 3, c.y() + 12, colGap - 6, lh * 2.0);
        td.text = commits.at(i).label;
        td.role = 0;
        td.sizeScale = 0.84;
        td.align = Qt::AlignHCenter | Qt::AlignTop;
        out->m_texts.append(td);
    }
    for (int i = 0; i < commits.size(); ++i) {
        const Commit &c = commits.at(i);
        for (int pi : c.parents) {
            if (pi < 0 || pi >= centers.size())
                continue;
            const QPointF s = centers.at(pi);
            const QPointF t = centers.at(i);
            MermaidDiagram::EdgeDraw ed;
            ed.path.moveTo(s);
            if (qAbs(s.y() - t.y()) < 0.5) {
                ed.path.lineTo(t);
                ed.dir = normalized(t - s);
            } else {
                const qreal dx = t.x() - s.x();
                const QPointF c1(s.x() + dx * 0.45, s.y());
                const QPointF c2(t.x() - dx * 0.45, t.y());
                ed.path.cubicTo(c1, c2, t);
                ed.dir = normalized(t - c2);
            }
            ed.tip = t;
            ed.head = MermaidDiagram::HeadNone;
            ed.style = MermaidDiagram::EdgeSolid;
            out->m_edges.append(ed);
        }
    }
    const qreal naturalW = x0 + (commits.size() - 1) * colGap + colGap / 2.0 + pad;
    const qreal naturalH = y0 + qMax(0, laneCount - 1) * rowH + lh * 2.0 + pad + 12;
    out->m_naturalSize = QSizeF(naturalW, naturalH);
    out->m_scale = (maxWidth > 0 && naturalW > maxWidth) ? (maxWidth / naturalW) : 1.0;
    return out;
}

// ---------------------------------------------------------------------------
// quadrantChart：四象限散点图
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildQuadrantChart(const QStringList &lines, const QString &fontFamily,
                                                   int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);
    QString title;
    QString xLo, xHi, yLo, yHi;
    QString quad[4];
    struct Pt {
        QString name;
        qreal x = 0.5;
        qreal y = 0.5;
    };
    QVector<Pt> points;
    bool sawChartKeyword = false;
    for (int i = 1; i < lines.size(); ++i) {
        const QString t = lines.at(i).trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1String("%%")))
            continue;
        if (t.startsWith(QLatin1String("title "))) {
            title = normalizeLabel(t.mid(6));
            continue;
        }
        if (t.startsWith(QLatin1String("x-axis"))) {
            sawChartKeyword = true;
            QString axis = t.mid(6).trimmed();
            const QStringList ab = axis.split(QLatin1String("-->"), Qt::SkipEmptyParts);
            if (ab.size() >= 2) {
                xLo = normalizeLabel(ab.first());
                xHi = normalizeLabel(ab.last());
            } else {
                xLo = normalizeLabel(axis);
            }
            continue;
        }
        if (t.startsWith(QLatin1String("y-axis"))) {
            sawChartKeyword = true;
            QString axis = t.mid(6).trimmed();
            const QStringList ab = axis.split(QLatin1String("-->"), Qt::SkipEmptyParts);
            if (ab.size() >= 2) {
                yLo = normalizeLabel(ab.first());
                yHi = normalizeLabel(ab.last());
            } else {
                yLo = normalizeLabel(axis);
            }
            continue;
        }
        static const QRegularExpression qRe(QStringLiteral("^quadrant-(\\d)\\s+(.*)$"));
        const QRegularExpressionMatch qm = qRe.match(t);
        if (qm.hasMatch()) {
            sawChartKeyword = true;
            const int idx = qm.captured(1).toInt() - 1;
            if (idx >= 0 && idx < 4)
                quad[idx] = normalizeLabel(qm.captured(2));
            continue;
        }
        static const QRegularExpression ptRe(
            QStringLiteral("^(.*?)\\s*:\\s*\\[\\s*([-0-9.]+)\\s*,\\s*([-0-9.]+)\\s*\\]"));
        const QRegularExpressionMatch pm = ptRe.match(t);
        if (pm.hasMatch()) {
            Pt p;
            p.name = normalizeLabel(pm.captured(1));
            p.x = qBound<qreal>(0.0, pm.captured(2).toDouble(), 1.0);
            p.y = qBound<qreal>(0.0, pm.captured(3).toDouble(), 1.0);
            points.append(p);
            sawChartKeyword = true;
        }
    }
    if (!sawChartKeyword && points.isEmpty()) {
        *error = I18n::translate(QStringLiteral("象限图里没有找到有效内容"));
        return nullptr;
    }
    auto out = std::make_shared<MermaidDiagram>();
    out->m_kind = QStringLiteral("quadrantChart");
    out->m_fontPx = pixelSize;
    out->m_fontFamily = fontFamily;

    const qreal lh = fm.lineSpacing();
    const qreal pad = 16;
    qreal leftW = 64;
    if (!yLo.isEmpty())
        leftW = qMax(leftW, measureLabel(yLo, fm, 110).width());
    if (!yHi.isEmpty())
        leftW = qMax(leftW, measureLabel(yHi, fm, 110).width());
    const qreal naturalW = maxWidth > 0 ? qBound<qreal>(320, maxWidth, 620) : 520;
    const qreal chartW = qMax<qreal>(220, naturalW - pad * 2 - leftW - 16);
    const qreal chartH = qBound<qreal>(220, chartW * 0.82, 360);
    qreal y = pad;
    if (!title.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(pad, y, naturalW - pad * 2, lh + 8);
        td.text = title;
        td.role = 2;
        td.sizeScale = 1.1;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        out->m_texts.append(td);
        y += lh + 16;
    }
    if (!yHi.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.role = 1;
        td.sizeScale = 0.85;
        td.rect = QRectF(pad, y, leftW, lh);
        td.text = yHi;
        td.align = Qt::AlignRight | Qt::AlignVCenter;
        out->m_texts.append(td);
    }
    const qreal x0 = pad + leftW + 16;
    const qreal y0 = y + lh + 8;
    const QRectF chart(x0, y0, chartW, chartH);
    out->m_lines.append(qMakePair(QLineF(chart.left(), chart.top(), chart.right(), chart.top()), false));
    out->m_lines.append(qMakePair(QLineF(chart.left(), chart.bottom(), chart.right(), chart.bottom()), false));
    out->m_lines.append(qMakePair(QLineF(chart.left(), chart.top(), chart.left(), chart.bottom()), false));
    out->m_lines.append(qMakePair(QLineF(chart.right(), chart.top(), chart.right(), chart.bottom()), false));
    out->m_lines.append(qMakePair(QLineF(chart.left(), chart.center().y(), chart.right(), chart.center().y()), false));
    out->m_lines.append(qMakePair(QLineF(chart.center().x(), chart.top(), chart.center().x(), chart.bottom()), false));

    auto addQuadLabel = [&](int idx, Qt::Alignment al) {
        if (quad[idx].isEmpty())
            return;
        const QRectF cell(chart.left() + (idx == 0 || idx == 3 ? chartW / 2.0 : 0),
                          chart.top() + (idx == 0 || idx == 1 ? 0 : chartH / 2.0),
                          chartW / 2.0, chartH / 2.0);
        MermaidDiagram::TextDraw td;
        td.rect = cell.adjusted(8, 6, -8, -6);
        td.text = quad[idx];
        td.role = 1;
        td.sizeScale = 0.85;
        td.align = al;
        out->m_texts.append(td);
    };
    addQuadLabel(1, Qt::AlignLeft | Qt::AlignTop);
    addQuadLabel(0, Qt::AlignRight | Qt::AlignTop);
    addQuadLabel(2, Qt::AlignLeft | Qt::AlignBottom);
    addQuadLabel(3, Qt::AlignRight | Qt::AlignBottom);

    if (!yLo.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.role = 1;
        td.sizeScale = 0.85;
        td.rect = QRectF(pad, chart.bottom() - lh, leftW, lh);
        td.text = yLo;
        td.align = Qt::AlignRight | Qt::AlignVCenter;
        out->m_texts.append(td);
    }
    const qreal xLabelY = chart.bottom() + 8;
    if (!xLo.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.role = 1;
        td.sizeScale = 0.85;
        td.rect = QRectF(chart.left(), xLabelY, chartW / 2.0, lh);
        td.text = xLo;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        out->m_texts.append(td);
    }
    if (!xHi.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.role = 1;
        td.sizeScale = 0.85;
        td.rect = QRectF(chart.left() + chartW / 2.0, xLabelY, chartW / 2.0, lh);
        td.text = xHi;
        td.align = Qt::AlignRight | Qt::AlignVCenter;
        out->m_texts.append(td);
    }
    for (const Pt &p : points) {
        const QPointF c(chart.left() + p.x * chart.width(), chart.top() + (1.0 - p.y) * chart.height());
        MermaidDiagram::NodeDraw nd;
        nd.shape = MermaidDiagram::ShapeDot;
        nd.rect = QRectF(c.x() - 8, c.y() - 8, 16, 16);
        out->m_nodes.append(nd);
        MermaidDiagram::TextDraw td;
        td.role = 0;
        td.sizeScale = 0.86;
        const qreal tw = measureLabel(p.name, fm, 140).width() + 8;
        qreal tx = c.x() + 9;
        if (tx + tw > chart.right() + pad)
            tx = c.x() - tw - 8;
        tx = qBound<qreal>(chart.left() + 2, tx, chart.right() - 2);
        qreal ty = c.y() - lh - 2;
        if (ty < chart.top() + 2)
            ty = c.y() + 4;
        td.rect = QRectF(tx, ty, tw, lh + 2);
        td.text = p.name;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        out->m_texts.append(td);
    }
    out->m_naturalSize = QSizeF(naturalW, xLabelY + lh + pad);
    out->m_scale = (maxWidth > 0 && naturalW > maxWidth) ? (maxWidth / naturalW) : 1.0;
    return out;
}

// ---------------------------------------------------------------------------
// requirementDiagram：需求 / 元素框 + 关系连线（复用分层布局）
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildRequirement(const QStringList &lines, const QString &fontFamily,
                                                 int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);
    QVector<GNode> nodes;
    QVector<GEdge> edges;
    QHash<QString, int> index;
    auto ensure = [&](const QString &id) {
        auto it = index.constFind(id);
        if (it != index.constEnd())
            return it.value();
        GNode gn;
        gn.id = id;
        gn.label = id;
        gn.shape = int(MermaidDiagram::ShapeClass);
        nodes.append(gn);
        const int idx = int(nodes.size()) - 1;
        index.insert(id, idx);
        return idx;
    };
    bool inBlock = false;
    int blockNode = -1;
    static const QRegularExpression blockRe(
        QStringLiteral("^(requirement|functionalRequirement|performanceRequirement|interfaceRequirement|"
                       "physicalRequirement|designConstraint|element)\\s+([^\\s{]+)\\s*\\{?\\s*(.*)$"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression relRe(
        QStringLiteral("^([\\w-]+)\\s+-\\s*(.*?)\\s*->\\s*([\\w-]+)\\s*$"));
    static const QRegularExpression relBare(QStringLiteral("^([\\w-]+)\\s*-->\\s*([\\w-]+)\\s*$"));
    QSet<QString> blockKinds = {QStringLiteral("requirement"),
                                QStringLiteral("functionalrequirement"),
                                QStringLiteral("performancerequirement"),
                                QStringLiteral("interfacerequirement"),
                                QStringLiteral("physicalrequirement"),
                                QStringLiteral("designconstraint"),
                                QStringLiteral("element")};
    for (int i = 1; i < lines.size(); ++i) {
        const QString t = lines.at(i).trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1String("%%")))
            continue;
        if (inBlock) {
            if (t == QLatin1String("}")) {
                inBlock = false;
                blockNode = -1;
                continue;
            }
            if (blockNode >= 0) {
                QString d = t;
                if (d.startsWith(QLatin1Char('"')))
                    d = d.mid(1, d.size() - 2);
                nodes[blockNode].detail.append(d);
            }
            continue;
        }
        const QString first = t.section(QRegularExpression(QStringLiteral("\\s+")), 0, 0).toLower();
        if (blockKinds.contains(first)) {
            QString rest = t.mid(first.size()).trimmed();
            QString id = rest.section(QRegularExpression(QStringLiteral("\\s+")), 0, 0);
            id.remove(QLatin1Char('{'));
            if (id.isEmpty())
                continue;
            blockNode = ensure(id);
            inBlock = true;
            if (rest.contains(QLatin1Char('}')) && rest.contains(QLatin1Char('{'))) {
                QString inlineDetail = rest.section(QLatin1Char('{'), 1);
                inlineDetail.remove(QLatin1Char('}'));
                if (!inlineDetail.trimmed().isEmpty())
                    nodes[blockNode].detail.append(inlineDetail.trimmed());
                inBlock = false;
                blockNode = -1;
            }
            continue;
        }
        const QRegularExpressionMatch rm = relRe.match(t);
        if (rm.hasMatch()) {
            const int a = ensure(rm.captured(1));
            const int b = ensure(rm.captured(3));
            GEdge ge;
            ge.from = a;
            ge.to = b;
            ge.label = rm.captured(2).trimmed();
            ge.head = MermaidDiagram::HeadArrow;
            ge.style = MermaidDiagram::EdgeSolid;
            edges.append(ge);
            continue;
        }
        const QRegularExpressionMatch bm = relBare.match(t);
        if (bm.hasMatch()) {
            GEdge ge;
            ge.from = ensure(bm.captured(1));
            ge.to = ensure(bm.captured(2));
            ge.head = MermaidDiagram::HeadArrow;
            edges.append(ge);
        }
    }
    if (nodes.isEmpty()) {
        *error = I18n::translate(QStringLiteral("需求图里没有找到需求或元素"));
        return nullptr;
    }
    for (GNode &gn : nodes)
        gn.size = measureNodeSize(gn.label, gn.shape, gn.detail, font, fm, &gn.titleH);
    auto out = std::make_shared<MermaidDiagram>();
    out->m_kind = QStringLiteral("requirementDiagram");
    out->m_fontPx = pixelSize;
    out->m_fontFamily = fontFamily;
    QVector<GGroup> groups;
    layoutGraph(out, nodes, edges, groups, QStringLiteral("TB"), font, fm, maxWidth);
    return out;
}

// ---------------------------------------------------------------------------
// sankey-beta：流量条带图（列布局 + 三次贝塞尔带）
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildSankey(const QStringList &lines, const QString &fontFamily,
                                            int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);
    struct Link {
        int from = 0;
        int to = 0;
        qreal value = 0;
    };
    QVector<QString> names;
    QHash<QString, int> index;
    auto ensure = [&](const QString &name) {
        auto it = index.constFind(name);
        if (it != index.constEnd())
            return it.value();
        names.append(name);
        index.insert(name, int(names.size()) - 1);
        return int(names.size()) - 1;
    };
    QVector<Link> links;
    auto splitCsv = [](const QString &line) {
        QStringList out;
        QString cur;
        bool quoted = false;
        for (int i = 0; i < line.size(); ++i) {
            const QChar c = line.at(i);
            if (c == QLatin1Char('"')) {
                if (quoted && i + 1 < line.size() && line.at(i + 1) == QLatin1Char('"')) {
                    cur.append(QLatin1Char('"'));
                    ++i;
                } else {
                    quoted = !quoted;
                }
            } else if (c == QLatin1Char(',') && !quoted) {
                out.append(cur.trimmed());
                cur.clear();
            } else {
                cur.append(c);
            }
        }
        out.append(cur.trimmed());
        return out;
    };
    for (int i = 1; i < lines.size(); ++i) {
        QString t = lines.at(i).trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1String("%%")))
            continue;
        if (t.startsWith(QChar(0xfeff)))
            t.remove(0, 1);
        const QStringList cols = splitCsv(t);
        if (cols.size() < 3)
            continue;
        bool ok = false;
        const qreal v = cols.at(2).toDouble(&ok);
        if (!ok || v <= 0)
            continue;
        Link l;
        l.from = ensure(normalizeLabel(cols.at(0)));
        l.to = ensure(normalizeLabel(cols.at(1)));
        l.value = v;
        links.append(l);
    }
    if (links.isEmpty()) {
        *error = I18n::translate(QStringLiteral("桑基图里没有找到有效的流量数据"));
        return nullptr;
    }
    const int n = int(names.size());
    QVector<int> rank(n, 0);
    for (int pass = 0; pass < n; ++pass) {
        bool changed = false;
        for (const Link &l : links) {
            if (rank[l.to] <= rank[l.from] && rank[l.from] + 1 < n) {
                rank[l.to] = rank[l.from] + 1;
                changed = true;
            }
        }
        if (!changed)
            break;
    }
    int maxRank = 0;
    for (int r : rank)
        maxRank = qMax(maxRank, r);
    QVector<qreal> inSum(n, 0), outSum(n, 0);
    for (const Link &l : links) {
        outSum[l.from] += l.value;
        inSum[l.to] += l.value;
    }
    QVector<qreal> nodeVal(n, 0);
    for (int i = 0; i < n; ++i)
        nodeVal[i] = qMax(inSum.at(i), outSum.at(i));
    QVector<QVector<int>> columns(maxRank + 1);
    for (int i = 0; i < n; ++i)
        columns[rank.at(i)].append(i);
    qreal maxColSum = 1;
    for (const QVector<int> &col : columns) {
        qreal sum = 0;
        for (int idx : col)
            sum += qMax<qreal>(26, nodeVal.at(idx));
        maxColSum = qMax(maxColSum, sum);
    }
    const qreal pad = 16;
    const qreal nodeW = 96;
    const qreal colGap = 68;
    qreal maxNameW = 60;
    for (const QString &nm : names)
        maxNameW = qMax(maxNameW, measureLabel(nm, fm, 120).width());
    const qreal realNodeW = qMax(nodeW, qMin<qreal>(150, maxNameW + 20));
    const qreal unit = qMin<qreal>(1.4, 200.0 / maxColSum);
    QVector<QRectF> rects(n);
    qreal maxColH = 0;
    for (int r = 0; r <= maxRank; ++r) {
        qreal colH = 0;
        for (int idx : columns[r])
            colH += qMax<qreal>(26, nodeVal.at(idx) * unit) + 18;
        if (!columns[r].isEmpty())
            colH -= 18;
        maxColH = qMax(maxColH, colH);
    }
    for (int r = 0; r <= maxRank; ++r) {
        qreal colH = 0;
        for (int idx : columns[r])
            colH += qMax<qreal>(26, nodeVal.at(idx) * unit) + 18;
        if (!columns[r].isEmpty())
            colH -= 18;
        qreal y = pad + (maxColH - colH) / 2.0;
        const qreal x = pad + r * (realNodeW + colGap);
        for (int idx : columns[r]) {
            const qreal h = qMax<qreal>(26, nodeVal.at(idx) * unit);
            rects[idx] = QRectF(x, y, realNodeW, h);
            y += h + 18;
        }
    }
    QVector<qreal> outCursor(n), inCursor(n);
    for (int i = 0; i < n; ++i) {
        outCursor[i] = rects.at(i).top();
        inCursor[i] = rects.at(i).top();
    }
    auto out = std::make_shared<MermaidDiagram>();
    out->m_kind = QStringLiteral("sankey-beta");
    out->m_fontPx = pixelSize;
    out->m_fontFamily = fontFamily;
    for (int i = 0; i < n; ++i) {
        MermaidDiagram::NodeDraw nd;
        nd.shape = MermaidDiagram::ShapeRect;
        nd.rect = rects.at(i);
        nd.label = names.at(i);
        out->m_nodes.append(nd);
    }
    for (const Link &l : links) {
        const QRectF &sr = rects.at(l.from);
        const QRectF &tr = rects.at(l.to);
        const qreal sh = qMin<qreal>(qMax<qreal>(2, l.value * unit),
                                     qMax<qreal>(2, sr.bottom() - outCursor.at(l.from)));
        const qreal th = qMin<qreal>(qMax<qreal>(2, l.value * unit),
                                     qMax<qreal>(2, tr.bottom() - inCursor.at(l.to)));
        const qreal sy = outCursor.at(l.from);
        const qreal ty = inCursor.at(l.to);
        outCursor[l.from] += sh;
        inCursor[l.to] += th;
        const qreal sx = sr.right();
        const qreal tx = tr.left();
        const qreal c1x = sx + colGap * 0.45;
        const qreal c2x = tx - colGap * 0.45;
        MermaidDiagram::BandDraw bd;
        bd.slot = l.from % 2;
        bd.path.moveTo(sx, sy);
        bd.path.cubicTo(QPointF(c1x, sy), QPointF(c2x, ty), QPointF(tx, ty));
        bd.path.lineTo(tx, ty + th);
        bd.path.cubicTo(QPointF(c2x, ty + th), QPointF(c1x, sy + sh), QPointF(sx, sy + sh));
        bd.path.closeSubpath();
        out->m_bands.append(bd);
    }
    const qreal naturalW = pad * 2 + (maxRank + 1) * realNodeW + maxRank * colGap;
    const qreal naturalH = maxColH + pad * 2;
    out->m_naturalSize = QSizeF(naturalW, naturalH);
    out->m_scale = (maxWidth > 0 && naturalW > maxWidth) ? (maxWidth / naturalW) : 1.0;
    return out;
}

// ---------------------------------------------------------------------------
// xychart-beta：柱状 / 折线组合图
// ---------------------------------------------------------------------------

std::shared_ptr<MermaidDiagram> buildXyChart(const QStringList &lines, const QString &fontFamily,
                                             int pixelSize, qreal maxWidth, QString *error)
{
    QFont font(fontFamily);
    font.setPixelSize(pixelSize);
    const QFontMetricsF fm(font);
    struct Series {
        bool bar = true;
        QString label;
        QVector<qreal> vals;
    };
    QString title;
    QString yLabel;
    QStringList cats;
    QVector<Series> series;
    bool hasYRange = false;
    qreal yMin = 0, yMax = 0;
    auto extractList = [](const QString &s, QString *before) {
        const int lb = s.indexOf(QLatin1Char('['));
        const int rb = s.lastIndexOf(QLatin1Char(']'));
        if (before)
            *before = lb > 0 ? normalizeLabel(s.left(lb)) : QString();
        QStringList out;
        if (lb < 0 || rb <= lb)
            return out;
        for (const QString &p : s.mid(lb + 1, rb - lb - 1).split(QLatin1Char(',')))
            out.append(normalizeLabel(p));
        return out;
    };
    for (int i = 1; i < lines.size(); ++i) {
        const QString t = lines.at(i).trimmed();
        if (t.isEmpty() || t.startsWith(QLatin1String("%%")))
            continue;
        if (t.startsWith(QLatin1String("title "))) {
            title = normalizeLabel(t.mid(6));
            continue;
        }
        if (t.startsWith(QLatin1String("x-axis"))) {
            cats = extractList(t.mid(6).trimmed(), nullptr);
            continue;
        }
        if (t.startsWith(QLatin1String("y-axis"))) {
            QString rest = t.mid(6).trimmed();
            static const QRegularExpression rangeRe(
                QStringLiteral("(-?\\d+(?:\\.\\d+)?)\\s*-->\\s*(-?\\d+(?:\\.\\d+)?)"));
            const QRegularExpressionMatch m = rangeRe.match(rest);
            if (m.hasMatch()) {
                yMin = m.captured(1).toDouble();
                yMax = m.captured(2).toDouble();
                hasYRange = true;
                QString before = rest.left(m.capturedStart()).trimmed();
                yLabel = normalizeLabel(before);
            } else {
                yLabel = normalizeLabel(rest);
            }
            continue;
        }
        QString before;
        const bool isBar = t.startsWith(QLatin1String("bar"));
        const bool isLine = t.startsWith(QLatin1String("line"));
        if (!isBar && !isLine)
            continue;
        const QString rest = t.mid(isBar ? 3 : 4).trimmed();
        QStringList vals = extractList(rest, &before);
        Series s;
        s.bar = isBar;
        s.label = before;
        for (const QString &v : vals) {
            bool ok = false;
            const qreal d = v.toDouble(&ok);
            if (ok)
                s.vals.append(d);
        }
        if (!s.vals.isEmpty())
            series.append(s);
    }
    if (series.isEmpty()) {
        *error = I18n::translate(QStringLiteral("xy 图表里没有找到数据"));
        return nullptr;
    }
    int nCat = cats.size();
    for (const Series &s : series)
        nCat = qMax(nCat, int(s.vals.size()));
    if (cats.isEmpty()) {
        for (int i = 0; i < nCat; ++i)
            cats.append(QString::number(i + 1));
    }
    while (cats.size() < nCat)
        cats.append(QString::number(cats.size() + 1));
    if (cats.size() > nCat)
        nCat = cats.size();

    qreal dMin = 0, dMax = 0;
    bool firstVal = true;
    for (const Series &s : series) {
        for (qreal v : s.vals) {
            if (firstVal) {
                dMin = dMax = v;
                firstVal = false;
            } else {
                dMin = qMin(dMin, v);
                dMax = qMax(dMax, v);
            }
        }
    }
    if (!hasYRange) {
        yMin = qMin<qreal>(0, dMin);
        yMax = dMax;
        if (qFuzzyCompare(yMin + 1.0, yMax + 1.0))
            yMax = yMin + 1;
        const qreal span = yMax - yMin;
        yMin -= span * 0.05;
        yMax += span * 0.08;
        if (yMin > 0)
            yMin = 0;
    } else if (qFuzzyCompare(yMin + 1.0, yMax + 1.0)) {
        yMax = yMin + 1;
    }

    auto out = std::make_shared<MermaidDiagram>();
    out->m_kind = QStringLiteral("xychart-beta");
    out->m_fontPx = pixelSize;
    out->m_fontFamily = fontFamily;

    const qreal lh = fm.lineSpacing();
    const qreal pad = 16;
    const qreal leftW = 52;
    const qreal naturalW = maxWidth > 0 ? qBound<qreal>(320, maxWidth, 900) : 600;
    qreal y = pad;
    if (!title.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(pad, y, naturalW - pad * 2, lh + 8);
        td.text = title;
        td.role = 2;
        td.sizeScale = 1.1;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        out->m_texts.append(td);
        y += lh + 10;
    }
    if (!yLabel.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.role = 1;
        td.sizeScale = 0.82;
        td.rect = QRectF(pad, y, naturalW - pad * 2, lh);
        td.text = yLabel;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        out->m_texts.append(td);
        y += lh + 4;
    }
    QStringList legends;
    for (const Series &s : series)
        if (!s.label.isEmpty())
            legends.append((s.bar ? QStringLiteral("■ ") : QStringLiteral("▬ ")) + s.label);
    if (!legends.isEmpty()) {
        MermaidDiagram::TextDraw td;
        td.rect = QRectF(pad, y, naturalW - pad * 2, lh);
        td.text = legends.join(QStringLiteral("    "));
        td.role = 1;
        td.sizeScale = 0.85;
        td.align = Qt::AlignLeft | Qt::AlignVCenter;
        out->m_texts.append(td);
        y += lh + 4;
    }
    const qreal chartX = pad + leftW;
    const qreal chartW = naturalW - chartX - pad;
    const qreal chartY = y + 4;
    const qreal chartH = 180;
    const QRectF chart(chartX, chartY, chartW, chartH);

    auto yToPx = [&](qreal v) {
        const qreal r = (v - yMin) / (yMax - yMin);
        return chart.bottom() - qBound<qreal>(0.0, r, 1.0) * chartH;
    };
    // 网格与 y 轴刻度
    for (int k = 0; k <= 4; ++k) {
        const qreal ratio = k / 4.0;
        const qreal v = yMin + (yMax - yMin) * ratio;
        const qreal gy = chart.bottom() - ratio * chartH;
        out->m_lines.append(qMakePair(QLineF(chart.left(), gy, chart.right(), gy),
                                      k != 0));
        MermaidDiagram::TextDraw td;
        td.role = 1;
        td.sizeScale = 0.8;
        td.rect = QRectF(pad, gy - lh / 2.0, leftW - 6, lh);
        td.text = QString::number(v, 'g', 5);
        td.align = Qt::AlignRight | Qt::AlignVCenter;
        out->m_texts.append(td);
    }
    out->m_lines.append(qMakePair(QLineF(chart.left(), chart.top(), chart.left(), chart.bottom()), false));

    const qreal catW = chartW / qMax(1, nCat);
    int barCount = 0;
    for (const Series &s : series)
        if (s.bar)
            ++barCount;
    int barOrd = 0;
    const qreal groupW = qMin<qreal>(catW * 0.72, 46);
    const qreal oneBarW = barCount > 0 ? qMax<qreal>(4, groupW / barCount) : groupW;
    for (const Series &s : series) {
        if (s.bar) {
            for (int i = 0; i < s.vals.size() && i < nCat; ++i) {
                const qreal py = yToPx(s.vals.at(i));
                const qreal bx = chart.left() + (i + 0.5) * catW - groupW / 2.0 + barOrd * oneBarW;
                MermaidDiagram::BarDraw bd;
                bd.slot = barOrd;
                bd.rect = QRectF(bx + 1, py, qMax<qreal>(2, oneBarW - 2), qMax<qreal>(1, chart.bottom() - py));
                out->m_bars.append(bd);
            }
            ++barOrd;
        } else {
            QPainterPath path;
            bool started = false;
            for (int i = 0; i < s.vals.size() && i < nCat; ++i) {
                const QPointF pt(chart.left() + (i + 0.5) * catW, yToPx(s.vals.at(i)));
                if (!started) {
                    path.moveTo(pt);
                    started = true;
                } else {
                    path.lineTo(pt);
                }
                MermaidDiagram::NodeDraw nd;
                nd.shape = MermaidDiagram::ShapeDot;
                nd.rect = QRectF(pt.x() - 8, pt.y() - 8, 16, 16);
                out->m_nodes.append(nd);
            }
            if (started) {
                MermaidDiagram::EdgeDraw ed;
                ed.path = path;
                ed.head = MermaidDiagram::HeadNone;
                ed.style = MermaidDiagram::EdgeSolid;
                const QRectF br = path.boundingRect();
                ed.tip = QPointF(br.right(), br.bottom());
                ed.dir = QPointF(1, 0);
                out->m_edges.append(ed);
            }
        }
    }
    // x 轴分类标签（太密时隔几个画一个）
    const int step = qMax(1, int(std::ceil(nCat / 12.0)));
    for (int i = 0; i < cats.size(); ++i) {
        if (i % step != 0)
            continue;
        MermaidDiagram::TextDraw td;
        td.role = 1;
        td.sizeScale = 0.8;
        td.rect = QRectF(chart.left() + i * catW, chart.bottom() + 6, catW * step, lh);
        td.text = cats.at(i);
        td.align = Qt::AlignHCenter | Qt::AlignTop;
        out->m_texts.append(td);
    }
    out->m_naturalSize = QSizeF(naturalW, chart.bottom() + 6 + lh + pad);
    out->m_scale = (maxWidth > 0 && naturalW > maxWidth) ? (maxWidth / naturalW) : 1.0;
    return out;
}

} // namespace

// ---------------------------------------------------------------------------
// 对外入口
// ---------------------------------------------------------------------------

std::shared_ptr<const MermaidDiagram> MermaidDiagram::build(const QString &source,
                                                            const QString &fontFamily,
                                                            int pixelSize,
                                                            qreal maxWidth,
                                                            QString *error)
{
    QString localError;
    QString *err = error ? error : &localError;
    const QStringList rawLines = source.split(QLatin1Char('\n'));
    QStringList lines;
    lines.reserve(rawLines.size());
    for (const QString &l : rawLines)
        lines.append(QString(l).remove(QLatin1Char('\r')));

    int first = 0;
    while (first < lines.size() && lines.at(first).trimmed().isEmpty())
        ++first;
    if (first >= lines.size()) {
        *err = I18n::translate(QStringLiteral("空的 mermaid 代码块"));
        return nullptr;
    }
    if (lines.at(first).trimmed() == QLatin1String("---")) {
        int close = -1;
        for (int i = first + 1; i < lines.size(); ++i) {
            if (lines.at(i).trimmed() == QLatin1String("---")) {
                close = i;
                break;
            }
        }
        if (close > first)
            first = close + 1;
    }
    while (first < lines.size() && (lines.at(first).trimmed().isEmpty()
                                    || lines.at(first).trimmed().startsWith(QLatin1String("%%"))))
        ++first;
    if (first >= lines.size()) {
        *err = I18n::translate(QStringLiteral("空的 mermaid 代码块"));
        return nullptr;
    }

    const QStringList body = lines.mid(first);
    const QString head = body.first().trimmed();
    const QString kw = head.section(QRegularExpression(QStringLiteral("\\s+")), 0, 0).toLower();

    if (kw == QLatin1String("sequencediagram"))
        return buildSequence(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("flowchart") || kw == QLatin1String("graph")) {
        bool ok = false;
        const QString dir = flowDirection(head, &ok);
        if (ok)
            return buildFlowchart(body, dir, fontFamily, pixelSize, maxWidth, err);
    }
    if (kw == QLatin1String("classdiagram") || kw == QLatin1String("classdiagram-v2"))
        return buildClass(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("statediagram") || kw == QLatin1String("statediagram-v2"))
        return buildState(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("erdiagram"))
        return buildEr(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("pie"))
        return buildPie(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("gantt"))
        return buildGantt(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("mindmap"))
        return buildMindmap(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("timeline"))
        return buildTimeline(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("journey") || kw == QLatin1String("userjourney"))
        return buildJourney(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("gitgraph"))
        return buildGitGraph(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("quadrantchart"))
        return buildQuadrantChart(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("requirementdiagram") || kw == QLatin1String("requirement"))
        return buildRequirement(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("sankey-beta") || kw == QLatin1String("sankey"))
        return buildSankey(body, fontFamily, pixelSize, maxWidth, err);
    if (kw == QLatin1String("xychart-beta") || kw == QLatin1String("xychart"))
        return buildXyChart(body, fontFamily, pixelSize, maxWidth, err);

    *err = I18n::translate(QStringLiteral("暂不支持该图表类型：%1")).arg(kw.isEmpty() ? I18n::translate(QStringLiteral("(未知)")) : kw);
    return nullptr;
}

// ---------------------------------------------------------------------------
// 绘制
// ---------------------------------------------------------------------------

namespace {

QVector<QColor> makePalette(const MermaidTheme &t)
{
    auto mix = [](const QColor &a, const QColor &b, qreal k) {
        return QColor::fromRgbF(a.redF() * k + b.redF() * (1 - k), a.greenF() * k + b.greenF() * (1 - k),
                                a.blueF() * k + b.blueF() * (1 - k));
    };
    return {t.accent,
            mix(t.accent, t.background, 0.55),
            mix(t.edge, t.background, 0.55),
            mix(t.accent, t.text, 0.55),
            mix(t.muted, t.background, 0.6),
            mix(t.accent, t.background, 0.3)};
}

// 画单个端点符号（不含主连线）。对非 ER 箭头：tip 是尖端，dir 是指向尖端的单位向量。
// 对 ER 基数符号（erCode：1=恰好一 2=零或一 3=一或多 4=零或多）：tip 是实体框边缘点，dir 指向框内。
void drawSingleHead(QPainter *p, const QPointF &tip, const QPointF &rawDir, int head, int erCode,
                    const MermaidTheme &theme)
{
    const QPointF dir = normalized(rawDir);
    const QPointF perp(-dir.y(), dir.x());
    p->save();

    auto strokeCircle = [&](const QPointF &c, qreal r) {
        p->setPen(QPen(theme.edge, 1.3));
        p->setBrush(QBrush(theme.background));
        p->drawEllipse(c, r, r);
    };
    auto drawBar = [&](const QPointF &at, qreal halfH) {
        p->setPen(QPen(theme.edge, 1.5));
        p->drawLine(at + perp * halfH, at - perp * halfH);
    };
    if (erCode != 0) {
        // tip 贴在实体框边缘，dir 指向框内，P(d) = tip - dir*d 沿连线离开实体框距离 d（单位：像素，14px 字号 1:1）。
        // 对照官方未缩放渲染实测像素（框边 d=0）：圆圈下沿 y=170、框边 y=192，圆心距框 27px、半径 5.5px；
        // 乌鸦脚尖距框 16px、左右脚落在框边半宽 9px（中间腿就是连线本身）。
        auto drawCrow = [&]() {
            // 官方像素实测几何（14px 字号 1:1）：
            //   收拢尖距框 d=16.5，三条腿落在框边 d=0 处（横向 -9 / 0 / +9）；
            //   外腿在 d=9 处横向约 ±5.5（外张微弧）。中间那条腿必须由符号自己画：
            //   若靠连线充当，虚线关系（..）时中线变成断开的短划、曲线关系时连线在符号区已拐走，鸟爪就只剩两条腿。
            const QPointF apex = tip - dir * 16.5;
            const QPointF footL = tip + perp * 9.0;
            const QPointF footR = tip - perp * 9.0;
            const QPointF ctrlL = tip - dir * 9.0 + perp * 5.8;
            const QPointF ctrlR = tip - dir * 9.0 - perp * 5.8;
            QPainterPath cp;
            cp.moveTo(apex);
            cp.quadTo(ctrlL, footL);
            cp.moveTo(apex);
            cp.quadTo(ctrlR, footR);
            cp.moveTo(apex);
            cp.lineTo(tip); // 中线腿（与连线同轴，重合处只是同色叠画）
            p->setPen(QPen(theme.edge, 1.35));
            p->setBrush(Qt::NoBrush);
            p->drawPath(cp);
        };
        p->setPen(QPen(theme.edge, 1.4));
        if (erCode == 1) { // || 恰好一：两根竖线（距框 9 / 15，半长 8）
            drawBar(tip - dir * 9.0, 8.0);
            drawBar(tip - dir * 15.0, 8.0);
        } else if (erCode == 2) { // |o / o| 零或一：靠框竖线 d=9，外侧空心圆（圆心 d=23，半径 5.5）
            drawBar(tip - dir * 9.0, 8.0);
            strokeCircle(tip - dir * 23.0, 5.5);
        } else if (erCode == 3) { // |{ / }| 一或多：靠框乌鸦脚（尖 d=16.5），尖外侧竖线 d=25（之间露出 ~6px 连线）
            drawCrow();
            drawBar(tip - dir * 25.0, 8.0);
        } else { // o{ / }o 零或多：靠框乌鸦脚（尖 d=16.5），尖外侧空心圆（圆心 d=28，圆下沿 22.5，之间露出 ~6px 连线）
            drawCrow();
            strokeCircle(tip - dir * 28.0, 5.5);
        }
        p->restore();
        return;
    }

    switch (head) {
    case MermaidDiagram::HeadNone:
        break;
    case MermaidDiagram::HeadArrow:
    case MermaidDiagram::HeadTriangle:
    case MermaidDiagram::HeadDiamond:
    case MermaidDiagram::HeadDiamondHollow: {
        const bool hollow = (head == MermaidDiagram::HeadTriangle || head == MermaidDiagram::HeadDiamondHollow);
        if (head == MermaidDiagram::HeadDiamond || head == MermaidDiagram::HeadDiamondHollow) {
            const qreal len = 16.0;
            const qreal half = 5.0;
            const QPointF mid = tip - dir * (len / 2.0);
            const QPointF back = tip - dir * len;
            QPolygonF poly;
            poly << tip << mid + perp * half << back << mid - perp * half;
            p->setPen(QPen(theme.edge, 1.4));
            p->setBrush(hollow ? QBrush(theme.background) : QBrush(theme.edge));
            p->drawPolygon(poly);
        } else {
            const qreal len = head == MermaidDiagram::HeadTriangle ? 13.0 : 11.0;
            const qreal half = head == MermaidDiagram::HeadTriangle ? 6.5 : 5.2;
            const QPointF base = tip - dir * len;
            QPolygonF poly;
            poly << tip << base + perp * half << base - perp * half;
            p->setPen(hollow ? QPen(theme.edge, 1.4) : Qt::NoPen);
            p->setBrush(hollow ? QBrush(theme.background) : QBrush(theme.edge));
            p->drawPolygon(poly);
        }
        break;
    }
    default:
        break;
    }
    p->restore();
}

void drawArrowHead(QPainter *p, const MermaidDiagram::EdgeDraw &ed, const MermaidTheme &theme,
                   const QVector<QColor> &palette)
{
    Q_UNUSED(palette);
    if (ed.head != MermaidDiagram::HeadNone || ed.erHeadCode != 0)
        drawSingleHead(p, ed.tip, ed.dir, ed.head, ed.erHeadCode, theme);
    if (ed.tailHead != MermaidDiagram::HeadNone || ed.erTailCode != 0)
        drawSingleHead(p, ed.tailTip, ed.tailDir, ed.tailHead, ed.erTailCode, theme);
}

} // namespace

void MermaidDiagram::paint(QPainter *p, const QPointF &topLeft, const MermaidTheme &theme) const
{
    if (!p)
        return;
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    p->setRenderHint(QPainter::TextAntialiasing, true);
    p->translate(topLeft);
    p->scale(m_scale, m_scale);

    QFont font(m_fontFamily);
    font.setPixelSize(m_fontPx);
    p->setFont(font);
    const QFontMetricsF fm(font);
    const QVector<QColor> palette = makePalette(theme);
    auto slotColor = [&](int slot) { return palette.isEmpty() ? theme.accent : palette.at(qAbs(slot) % palette.size()); };

    // 0) subgraph 分组框
    for (const MermaidDiagram::GroupDraw &gd : m_groups) {
        QColor fill = theme.nodeFill;
        fill.setAlpha(90);
        p->setPen(QPen(QColor(theme.edge.red(), theme.edge.green(), theme.edge.blue(), 170), 1.1,
                       Qt::DashLine));
        p->setBrush(fill);
        p->drawRoundedRect(gd.rect, 8, 8);
        if (!gd.title.isEmpty()) {
            p->setPen(theme.muted);
            p->drawText(QRectF(gd.rect.left() + 8, gd.rect.top() + 3, gd.rect.width() - 16, fm.lineSpacing()),
                        Qt::AlignLeft | Qt::AlignVCenter, gd.title);
        }
    }

    // 1) 辅助线
    for (const auto &ln : m_lines) {
        QPen pen(theme.edge, 1.1);
        pen.setStyle(ln.second ? Qt::DashLine : Qt::SolidLine);
        p->setPen(pen);
        p->drawLine(ln.first);
    }

    // 2) 饼图扇区
    for (const SliceDraw &sd : m_slices) {
        p->setPen(QPen(theme.background, 1.4));
        p->setBrush(slotColor(sd.slot));
        p->drawPath(sd.path);
    }

    // 2.5) 流量带（sankey）
    for (const BandDraw &bd : m_bands) {
        QColor c = slotColor(bd.slot);
        c.setAlpha(145);
        p->setPen(Qt::NoPen);
        p->setBrush(c);
        p->drawPath(bd.path);
    }

    // 旅程图的任务卡片框先画在评分条底层，避免卡片底色盖住评分条
    if (m_kind == QLatin1String("journey")) {
        for (const BoxDraw &b : m_boxes) {
            p->setPen(QPen(theme.nodeBorder, 1.1));
            p->setBrush(theme.nodeFill);
            p->drawRoundedRect(b.rect, 5, 5);
        }
    }

    // 3) 甘特条 / 旅程评分格
    for (const BarDraw &bd : m_bars) {
        p->setPen(Qt::NoPen);
        p->setBrush(slotColor(bd.slot));
        if (bd.milestone) {
            const QPointF c = bd.rect.center();
            QPolygonF poly;
            poly << QPointF(c.x(), bd.rect.top()) << QPointF(bd.rect.right(), c.y())
                 << QPointF(c.x(), bd.rect.bottom()) << QPointF(bd.rect.left(), c.y());
            p->drawPolygon(poly);
        } else {
            p->drawRoundedRect(bd.rect, 3, 3);
        }
    }

    // 4) 边
    for (const EdgeDraw &ed : m_edges) {
        QPen pen(theme.edge, ed.style == EdgeThick ? 2.4 : 1.4);
        pen.setCapStyle(Qt::FlatCap);
        if (ed.style == EdgeDotted)
            pen.setStyle(Qt::DashLine);
        p->setPen(pen);
        p->setBrush(Qt::NoBrush);
        p->drawPath(ed.path);
    }

    // 6) 框（参与者 / 备注 / 块框）
    p->setFont(font);
    for (const BoxDraw &b : m_boxes) {
        if (m_kind == QLatin1String("journey"))
            continue;
        if (b.style == 2) {
            p->setPen(QPen(theme.muted, 1.1));
            p->setBrush(Qt::NoBrush);
            p->drawRect(b.rect);
            const qreal tw = measureLabel(b.text, fm, 260).width() + 14;
            const QRectF tab(b.rect.left(), b.rect.top(), qMin(tw, b.rect.width()), fm.lineSpacing() + 4);
            p->setPen(QPen(theme.muted, 1.0));
            p->setBrush(theme.nodeFill);
            p->drawRect(tab);
            p->setPen(theme.muted);
            p->drawText(tab.adjusted(5, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter, b.text);
            continue;
        }
        QColor fill = theme.nodeFill;
        QColor border = theme.nodeBorder;
        if (b.style == 1)
            border = theme.accent;
        p->setPen(QPen(border, 1.2));
        p->setBrush(fill);
        p->drawRoundedRect(b.rect, 4, 4);
        p->setPen(theme.text);
        p->drawText(b.rect.adjusted(8, 2, -8, -2), Qt::AlignCenter | Qt::TextWordWrap, b.text);
    }

    // 7) 节点
    for (const NodeDraw &nd : m_nodes) {
        const QRectF r = nd.rect;
        if (nd.shape == ShapeClass || nd.shape == ShapeEntity) {
            p->setPen(QPen(theme.nodeBorder, 1.3));
            p->setBrush(theme.nodeFill);
            p->drawRoundedRect(r, 5, 5);
            QFont tf = font;
            tf.setBold(true);
            p->setFont(tf);
            p->setPen(theme.text);
            p->drawText(QRectF(r.left() + 6, r.top(), r.width() - 12, nd.titleH), Qt::AlignCenter, nd.label);
            if (!nd.detail.isEmpty()) {
                const qreal sepY = r.top() + nd.titleH;
                p->setPen(QPen(theme.nodeBorder, 1.0));
                p->drawLine(QPointF(r.left(), sepY), QPointF(r.right(), sepY));
                QFont df = font;
                df.setPixelSize(qMax(9, m_fontPx - 1));
                const QFontMetricsF dfm(df);
                p->setFont(df);
                p->setPen(theme.text);
                qreal ty = sepY + 5;
                for (const QString &d : nd.detail) {
                    p->drawText(QRectF(r.left() + 10, ty, r.width() - 20, dfm.lineSpacing()),
                                Qt::AlignLeft | Qt::AlignVCenter, d);
                    ty += dfm.lineSpacing();
                }
                p->setFont(font);
            }
            continue;
        }
        if (nd.shape == ShapeDot || nd.shape == ShapeDotRing) {
            const QPointF c = r.center();
            if (nd.shape == ShapeDot) {
                p->setPen(Qt::NoPen);
                p->setBrush(theme.edge);
                p->drawEllipse(c, 6, 6);
            } else {
                p->setPen(QPen(theme.edge, 1.4));
                p->setBrush(theme.background);
                p->drawEllipse(c, 7, 7);
                p->setPen(Qt::NoPen);
                p->setBrush(theme.edge);
                p->drawEllipse(c, 3.2, 3.2);
            }
            continue;
        }
        p->setPen(QPen(theme.nodeBorder, 1.3));
        p->setBrush(theme.nodeFill);
        QPainterPath path;
        switch (nd.shape) {
        case ShapeRound:
            path.addRoundedRect(r, 9, 9);
            break;
        case ShapeStadium:
            path.addRoundedRect(r, r.height() / 2.0, r.height() / 2.0);
            break;
        case ShapeDiamond: {
            const QPointF c = r.center();
            path.moveTo(c.x(), r.top());
            path.lineTo(r.right(), c.y());
            path.lineTo(c.x(), r.bottom());
            path.lineTo(r.left(), c.y());
            path.closeSubpath();
            break;
        }
        case ShapeCircle:
            path.addEllipse(r);
            break;
        case ShapeHexagon: {
            const qreal inset = qMin<qreal>(r.width() * 0.18, 18);
            path.moveTo(r.left() + inset, r.top());
            path.lineTo(r.right() - inset, r.top());
            path.lineTo(r.right(), r.center().y());
            path.lineTo(r.right() - inset, r.bottom());
            path.lineTo(r.left() + inset, r.bottom());
            path.lineTo(r.left(), r.center().y());
            path.closeSubpath();
            break;
        }
        case ShapeParallelogram: {
            const qreal skew = 10;
            path.moveTo(r.left() + skew, r.top());
            path.lineTo(r.right(), r.top());
            path.lineTo(r.right() - skew, r.bottom());
            path.lineTo(r.left(), r.bottom());
            path.closeSubpath();
            break;
        }
        case ShapeDatabase: {
            const qreal ry = qMin<qreal>(8, r.height() * 0.16);
            path.moveTo(r.left(), r.top() + ry);
            path.arcMoveTo(QRectF(r.left(), r.top(), r.width(), ry * 2), 180);
            path.arcTo(QRectF(r.left(), r.top(), r.width(), ry * 2), 180, -180);
            path.lineTo(r.right(), r.bottom() - ry);
            path.arcTo(QRectF(r.left(), r.bottom() - ry * 2, r.width(), ry * 2), 0, -180);
            path.closeSubpath();
            break;
        }
        case ShapeSubroutine:
            path.addRect(r);
            break;
        default:
            path.addRoundedRect(r, 4, 4);
            break;
        }
        p->drawPath(path);
        if (nd.shape == ShapeSubroutine) {
            p->drawLine(QPointF(r.left() + 8, r.top()), QPointF(r.left() + 8, r.bottom()));
            p->drawLine(QPointF(r.right() - 8, r.top()), QPointF(r.right() - 8, r.bottom()));
        }
        p->setPen(theme.text);
        p->drawText(r, Qt::AlignCenter | Qt::TextWordWrap, nd.label);
    }

    // 8) 文本（标题 / 图例 / 甘特标签等）
    for (const TextDraw &td : m_texts) {
        QFont tf = font;
        if (td.sizeScale != 1.0)
            tf.setPixelSize(qMax(9, int(m_fontPx * td.sizeScale)));
        if (td.role == 2)
            tf.setBold(true);
        p->setFont(tf);
        if (td.role == 1)
            p->setPen(theme.muted);
        else if (td.role == 3)
            p->setPen(theme.accent);
        else
            p->setPen(theme.text);
        int fl = td.align;
        if (m_kind == QLatin1String("journey"))
            fl |= Qt::TextWordWrap;
        p->drawText(td.rect, fl, td.text);
    }
    p->setFont(font);

    // 9) 饼图图例色块
    if (m_kind == QLatin1String("pie")) {
        int ti = 0;
        // 有标题时第一个 TextDraw 是标题；图例项紧随其后
        const bool hasTitle = !m_texts.isEmpty() && m_texts.first().role == 2;
        ti = hasTitle ? 1 : 0;
        for (int i = 0; i < m_slices.size() && ti + i < m_texts.size(); ++i) {
            const QRectF tr = m_texts.at(ti + i).rect;
            const QRectF sw(tr.left() - 18, tr.center().y() - 5, 10, 10);
            p->setPen(Qt::NoPen);
            p->setBrush(slotColor(i));
            p->drawRoundedRect(sw, 2, 2);
        }
    }

    // 10) 箭头 / ER 基数符号与边标签最后绘制：标签底片为不透明主题底色盖在线上，文字清晰不被方框遮挡。
    for (const EdgeDraw &ed : m_edges)
        drawArrowHead(p, ed, theme, palette);

    QFont small = font;
    small.setPixelSize(qMax(9, m_fontPx - 1));
    p->setFont(small);
    for (const EdgeDraw &ed : m_edges) {
        if (ed.label.isEmpty())
            continue;
        p->setPen(Qt::NoPen);
        p->setBrush(theme.background);
        p->drawRoundedRect(ed.labelRect, 3, 3);
        p->setPen(theme.muted);
        p->drawText(ed.labelRect, Qt::AlignCenter | Qt::TextWordWrap, ed.label);
    }

    p->restore();
}

} // namespace LiteMark