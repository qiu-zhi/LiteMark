#pragma once

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QRecursiveMutex>
#include <QVector>
#include <qqmlintegration.h>

#include <vector>

namespace LiteMark {

// 行高记账：滚动条拖动 / 双栏联动用的"行号 ⇄ 像素"换算表。
//
// 为什么要单独一个类：原来这份账记在 QML 的两个 JS 数组里（_hSeen / _hVal），
// 任何一次换算都要先把**全部行**的前缀和算一遍（buildPrefix，O(行数)）。
// 10M 的文档 28 万行，一遍 39ms；100M 的 280 万行，一遍 376ms —— 而拖动滚动条时
// 每量到一行新高度前缀和就要重建一次，鼠标每挪一步都在重建，100M 文档
// 拖起来只有 0.6 帧/秒。根因不是渲染慢，是换算表的数据结构选错了。
//
// 现在的记法：把行号空间按 kBlock 行切成块，
//   · 块级：Fenwick 树存"这一块里已测行高与估值的差额之和"，前缀和 O(log 块数)；
//   · 行级：每个块一张小散列表，只存**真正量过**的那几十行的高度。
// 于是"第 i 行顶边在哪"= 估值 × i + 块前缀和 + 块内零头，和文档总行数无关。
//
// 冻结（snapshot）：拖动滚动条时要求"累计位置 → 行号"的映射整段不变，
// 联动跟随同理。冻结就是把块级的 Fenwick 数组复制一份（几百到几万个 double），
// 行级散列表靠 Qt 的隐式共享零拷贝 —— 只有后来真被改到的那一块才复制。
class HeightLedger : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    // 总行数。行数一变账就作废（旧行号对不上新内容），由 reset() 重建。
    Q_PROPERTY(int count READ count WRITE setCount NOTIFY countChanged)
    Q_PROPERTY(qreal padTop READ padTop WRITE setPadTop NOTIFY padTopChanged)
    Q_PROPERTY(qreal padBottom READ padBottom WRITE setPadBottom NOTIFY padBottomChanged)
    // ListView 自己的平均行高（contentHeight / count）。只用来给"还没量到的行"估值：
    // 和已测行平均取较小值（宁可少估，绝不冒高）。
    Q_PROPERTY(qreal listAvg READ listAvg WRITE setListAvg NOTIFY listAvgChanged)
    // 换算用冻结快照还是实时账（拖动中 / 联动窗口内 = true）
    Q_PROPERTY(bool frozen READ frozen WRITE setFrozen NOTIFY frozenChanged)

    Q_PROPERTY(int measuredCount READ measuredCount NOTIFY changed)
    Q_PROPERTY(qreal measuredSum READ measuredSum NOTIFY changed)
    Q_PROPERTY(qreal measuredAvg READ measuredAvg NOTIFY changed)
    // 未测行的估值
    Q_PROPERTY(qreal avg READ avg NOTIFY changed)
    // 总高 = 已测行高之和 + 未测行 × 估值 + 上下留白
    Q_PROPERTY(qreal total READ total NOTIFY changed)

public:
    explicit HeightLedger(QObject *parent = nullptr);

    int count() const { QMutexLocker lk(&m_mutex); return m_count; }
    void setCount(int c);
    // 行数变了、但只是**局部增删**（输入回车 / 删行）时用这个：
    // 从 invalidFrom 起已测的行号平移后对不上，丢掉；**前缀保留**。
    // 不整表清空，否则总高瞬间塌成 0、contentY 被夹回 0 —— 预览会跳到首行。
    void setCount(int c, int invalidFrom);
    qreal padTop() const { QMutexLocker lk(&m_mutex); return m_padTop; }
    void setPadTop(qreal v);
    qreal padBottom() const { QMutexLocker lk(&m_mutex); return m_padBottom; }
    void setPadBottom(qreal v);
    qreal listAvg() const { QMutexLocker lk(&m_mutex); return m_listAvg; }
    void setListAvg(qreal v);
    bool frozen() const { QMutexLocker lk(&m_mutex); return m_frozen; }
    void setFrozen(bool v);

    int measuredCount() const { QMutexLocker lk(&m_mutex); return m_measuredCount; }
    qreal measuredSum() const { QMutexLocker lk(&m_mutex); return m_measuredSum; }
    qreal measuredAvg() const
    {
        QMutexLocker lk(&m_mutex);
        return m_measuredCount > 0 ? m_measuredSum / m_measuredCount : 0;
    }
    qreal avg() const;
    qreal total() const;

    // 代理回报：第 line 行现在高 h 像素。同一行重复回报同一高度直接返回。
    Q_INVOKABLE void report(int line, qreal h);
    // 第 line 行记的高度（没记过返回 -1）
    Q_INVOKABLE qreal reportedH(int line) const;
    // 第 l 行（可带小数）顶边在记账坐标系里的 y
    Q_INVOKABLE qreal yOfRow(qreal l) const;
    // 记账坐标系里的 y 落在哪一行（小数行号）
    Q_INVOKABLE qreal rowAtY(qreal y) const;
    // 把实时账复制成冻结快照；之后的换算走快照，直到 frozen 置回 false
    Q_INVOKABLE void snapshot();
    // 账全部作废（行数变了 / 版心变了）
    Q_INVOKABLE void reset();

signals:
    void countChanged();
    void padTopChanged();
    void padBottomChanged();
    void listAvgChanged();
    void frozenChanged();
    void changed();

private:
    static constexpr int kBlock = 256;

    // 账本的锁。GUI 线程与渲染线程都会碰它：GUI 侧在命中 / 滚动换算里读
    // （yOfRow / rowAtY / total），渲染线程在 layout() 里写（report）、
    // 在 renderFrame 里读。不加锁时"读到一半被改"的 Fenwick 前缀和 / 块内
    // 散列表会给出**互相矛盾**的数字，表现就是偶发的一格偏移。
    //
    // 用**递归**锁：公开方法之间有嵌套（total() → avg() / hOf()；
    // QML 读属性时信号回调可能又读同一个账本）。
    mutable QRecursiveMutex m_mutex;

    // Fenwick：下标 1..n
    void fenAdd(QVector<double> &fen, int i, double d);
    double fenPrefix(const QVector<double> &fen, int i) const;

    // 第 i 行顶边的 y（不含 padTop）。账本由调用方选（实时 / 快照）
    qreal topOf(int i, const QVector<double> &fenH, const QVector<double> &fenC,
                const std::vector<QHash<int, float>> &cells, qreal a) const;
    // 第 i 行的记账高度（没量到 = 估值 a）
    qreal hOf(int i, const std::vector<QHash<int, float>> &cells, qreal a) const;

    int m_count = 0;
    qreal m_padTop = 0;
    qreal m_padBottom = 0;
    qreal m_listAvg = 0;
    bool m_frozen = false;
    int m_measuredCount = 0;
    qreal m_measuredSum = 0;

    // 实时账：块级 Fenwick 存"块里已测行的（有效）高度和 / 个数"，行级散列表只存量过的行。
    // 存绝对高度而不是"与估值的差额"：估值（avg）会随量到更多行而变，差额会过期。
    // 用 std::vector 而不是 QVector：它没有隐式共享，改一块不会把整份账 detach 一遍。
    QVector<double> m_fenH;
    QVector<double> m_fenC;
    std::vector<QHash<int, float>> m_cells;
    // 冻结快照（拖动 / 联动期间换算走这一份，映射不随新量到的行变）
    QVector<double> m_snapFenH;
    QVector<double> m_snapFenC;
    std::vector<QHash<int, float>> m_snapCells;
    qreal m_snapAvg = 0;
};

} // namespace LiteMark
