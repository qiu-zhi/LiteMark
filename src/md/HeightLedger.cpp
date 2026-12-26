#include "HeightLedger.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace LiteMark {

HeightLedger::HeightLedger(QObject *parent)
    : QObject(parent)
{
}

void HeightLedger::setCount(int c)
{
    QMutexLocker lk(&m_mutex);
    // 整篇换了内容（打开文件 / setText）：旧行号全部对不上，整表作废。
    if (c == m_count)
        return;
    m_count = c;
    emit countChanged();
    reset();
}

void HeightLedger::setCount(int c, int invalidFrom)
{
    QMutexLocker lk(&m_mutex);
    // 行数变了、但只有 invalidFrom 之后的行号变了（局部增删）。前缀那部分账
    // 仍然有效：保留它，只把后面的行清掉 —— 否则每次回车都把整张高度表清零，
    // 总高瞬间塌成 0、contentY 被夹回 0，预览就"跳到首行"。
    if (c <= 0) {
        if (c != m_count) {
            m_count = c;
            emit countChanged();
            reset();
        }
        return;
    }
    if (c == m_count) {
        // 行数没变：什么都不做。**绝不能**顺手 reset —— applyRaw 每次编辑都发
        // countChanged，那样等于每敲一个字就把整张表清零。
        return;
    }
    const int keep = std::clamp(invalidFrom, 0, qMin(c, m_count));
    const int nb = (c + kBlock - 1) / kBlock;
    if (int(m_cells.size()) != (m_count + kBlock - 1) / kBlock) {
        m_count = c;
        emit countChanged();
        reset();
        return;
    }
    m_count = c;
    emit countChanged();
    // 记账规模变了，先把结构按新行数对齐（多出来的块补空，少的截掉）
    if (int(m_cells.size()) != nb) {
        m_cells.resize(nb);
        m_fenH.resize(nb + 1);
        m_fenC.resize(nb + 1);
    }
    // 逐个已测行检查：>= keep 的丢掉并重算 Fenwick 与 measuredSum。
    // 已测行总数通常只有视口附近那几十上百行，扫一遍很便宜。
    m_measuredCount = 0;
    m_measuredSum = 0;
    std::fill(m_fenH.begin(), m_fenH.end(), 0.0);
    std::fill(m_fenC.begin(), m_fenC.end(), 0.0);
    for (int b = 0; b < int(m_cells.size()); ++b) {
        QHash<int, float> &block = m_cells[size_t(b)];
        for (auto it = block.begin(); it != block.end();) {
            if (it.key() >= keep || it.key() >= m_count) {
                it = block.erase(it);
                continue;
            }
            const qreal eff = it.value() > 0 ? qreal(it.value()) : 1.0;
            fenAdd(m_fenH, b + 1, double(eff));
            fenAdd(m_fenC, b + 1, 1.0);
            ++m_measuredCount;
            m_measuredSum += eff;
            ++it;
        }
    }
    emit changed();
}

void HeightLedger::setPadTop(qreal v)
{
    QMutexLocker lk(&m_mutex);
    if (qFuzzyCompare(v, m_padTop))
        return;
    m_padTop = v;
    emit padTopChanged();
    emit changed();
}

void HeightLedger::setPadBottom(qreal v)
{
    QMutexLocker lk(&m_mutex);
    if (qFuzzyCompare(v, m_padBottom))
        return;
    m_padBottom = v;
    emit padBottomChanged();
    emit changed();
}

void HeightLedger::setListAvg(qreal v)
{
    QMutexLocker lk(&m_mutex);
    if (qFuzzyCompare(v, m_listAvg))
        return;
    m_listAvg = v;
    emit listAvgChanged();
    emit changed();
}

void HeightLedger::setFrozen(bool v)
{
    QMutexLocker lk(&m_mutex);
    if (v == m_frozen)
        return;
    m_frozen = v;
    emit frozenChanged();
}

qreal HeightLedger::avg() const
{
    QMutexLocker lk(&m_mutex);
    // 估值必须是**稳定**的：一旦随着"量到更多行"来回变，整张图的
    // 像素⇄行号映射就会整体缩放。1G 文档上量 120 行能让总高缩 1600 万像素，
    // 滚动位置瞬间对到别的行 —— 画出来就是整片空白。调用方给了 listAvg
    // （字号推出来的固定估值）就用它；没给才退回已测均值。
    if (m_listAvg > 0)
        return m_listAvg;
    return measuredAvg();
}

qreal HeightLedger::total() const
{
    QMutexLocker lk(&m_mutex);
    if (m_count <= 0 || m_measuredCount <= 0)
        return 0;
    const int unknown = std::max(0, m_count - m_measuredCount);
    return m_measuredSum + unknown * avg() + m_padTop + m_padBottom;
}

void HeightLedger::reset()
{
    QMutexLocker lk(&m_mutex);
    const int nb = (m_count + kBlock - 1) / kBlock;
    m_fenH.fill(0.0, std::max(1, nb + 1));
    m_fenC.fill(0.0, std::max(1, nb + 1));
    m_cells.assign(std::max(1, nb), QHash<int, float>());
    m_measuredCount = 0;
    m_measuredSum = 0;
    emit changed();
}

// ---- Fenwick（下标 1..n） ----
void HeightLedger::fenAdd(QVector<double> &fen, int i, double d)
{
    for (; i < fen.size(); i += i & -i)
        fen[i] += d;
}

double HeightLedger::fenPrefix(const QVector<double> &fen, int i) const
{
    double s = 0.0;
    for (; i > 0; i -= i & -i)
        s += fen[i];
    return s;
}

qreal HeightLedger::hOf(int i, const std::vector<QHash<int, float>> &cells, qreal a) const
{
    const auto &block = cells[std::min<size_t>(i / kBlock, cells.size() - 1)];
    const auto it = block.constFind(i);
    if (it == block.cend())
        return a > 0 ? a : 1.0;
    // 量到 0 高的行（表格分隔线、setext 下划线）按 1px 计：行顶边必须严格递增，
    // 否则 rowAtY 的二分会落到 0 高行上打转。
    return it.value() > 0 ? qreal(it.value()) : 1.0;
}

qreal HeightLedger::topOf(int i, const QVector<double> &fenH, const QVector<double> &fenC,
                          const std::vector<QHash<int, float>> &cells, qreal a) const
{
    const int b = i / kBlock;
    // 块级：i 之前**整块**里已测行的高度和 / 个数（Fenwick 前缀）
    qreal s = qreal(fenPrefix(fenH, b));
    int c = int(fenPrefix(fenC, b));
    // 块内：只有真正量过的行才在散列表里，遍历的是"已测行数"而不是 kBlock
    const auto &block = cells[std::min<size_t>(b, cells.size() - 1)];
    for (auto it = block.cbegin(); it != block.cend(); ++it) {
        if (it.key() < i) {
            s += it.value() > 0 ? qreal(it.value()) : 1.0;
            ++c;
        }
    }
    // 没量到的行一律按估值 a 摊平
    return (i - c) * a + s;
}

void HeightLedger::report(int line, qreal h)
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_count || !std::isfinite(h) || h < 0)
        return;
    const int nb = (m_count + kBlock - 1) / kBlock;
    if (int(m_cells.size()) != nb) {
        // 结构还没按当前行数建好（setCount 之后调用方没来得及 reset）
        reset();
    }
    const int b = line / kBlock;
    QHash<int, float> &block = m_cells[size_t(b)];
    const qreal eff = h > 0 ? h : 1.0;
    const auto it = block.find(line);
    if (it != block.end()) {
        const qreal prev = qreal(it.value());
        if (std::abs(prev - h) < 0.5)
            return;
        const qreal effPrev = prev > 0 ? prev : 1.0;
        if (!qFuzzyCompare(eff, effPrev))
            fenAdd(m_fenH, b + 1, double(eff - effPrev));
        // measuredSum 必须和 Fenwick / hOf 用**同一个有效高度**（0 高行按 1px 计）。
        // 否则 total() 会比 yOfRow 实算的末行底边少掉"每一条 0 高行 1px"：
        // 空行多的文档上实测差 429px，拖到底时末行底边就对不上视口底。
        m_measuredSum += eff - effPrev;
        it.value() = float(h);
    } else {
        // 记账只记"真正量过的高度"，是**随滚动增长**的：长时间在大文件里来回拖，
        // 路过的每一行都会留下来（每行 ~20 字节 + 散列开销），2800 万行的文档
        // 能攒到几百 MB。超过上限就不再收新行（已记的仍然更新）——
        // 估值本来就用"已测均值"外推，记满之后精度不会再明显变好。
        static constexpr int kMaxMeasured = 600000;
        if (m_measuredCount >= kMaxMeasured)
            return;
        block.insert(line, float(h));
        fenAdd(m_fenH, b + 1, double(eff));
        fenAdd(m_fenC, b + 1, 1.0);
        ++m_measuredCount;
        m_measuredSum += eff;
    }
    emit changed();
}

qreal HeightLedger::reportedH(int line) const
{
    QMutexLocker lk(&m_mutex);
    if (line < 0 || line >= m_count || m_cells.empty())
        return -1;
    const auto &block = m_cells[std::min<size_t>(line / kBlock, m_cells.size() - 1)];
    const auto it = block.constFind(line);
    return it == block.cend() ? qreal(-1) : qreal(it.value());
}

qreal HeightLedger::yOfRow(qreal l) const
{
    QMutexLocker lk(&m_mutex);
    const int n = m_count;
    if (n <= 0)
        return 0;
    const qreal c = std::clamp<qreal>(l, 0, n - 1);
    const int i = int(c);
    const qreal frac = c - i;
    const bool useSnap = m_frozen && !m_snapFenH.isEmpty();
    const qreal a = useSnap ? m_snapAvg : avg();
    const qreal top = m_padTop + topOf(i, useSnap ? m_snapFenH : m_fenH,
                                       useSnap ? m_snapFenC : m_fenC,
                                       useSnap ? m_snapCells : m_cells, a > 0 ? a : 1.0);
    return top + frac * hOf(i, useSnap ? m_snapCells : m_cells, a);
}

qreal HeightLedger::rowAtY(qreal y) const
{
    QMutexLocker lk(&m_mutex);
    const int n = m_count;
    if (n <= 0)
        return 0;
    const bool useSnap = m_frozen && !m_snapFenH.isEmpty();
    const QVector<double> &fenH = useSnap ? m_snapFenH : m_fenH;
    const QVector<double> &fenC = useSnap ? m_snapFenC : m_fenC;
    const std::vector<QHash<int, float>> &cells = useSnap ? m_snapCells : m_cells;
    qreal a = useSnap ? m_snapAvg : avg();
    if (a <= 0)
        a = 1.0;
    const qreal yy = y - m_padTop;
    if (yy <= 0)
        return 0;
    // 行顶边严格递增（每行记账高度 ≥ 1），二分找最大的 i 使 top(i) <= yy
    int lo = 0, hi = n - 1, best = 0;
    while (lo <= hi) {
        const int mid = lo + ((hi - lo) >> 1);
        if (topOf(mid, fenH, fenC, cells, a) <= yy) {
            best = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    const qreal top = topOf(best, fenH, fenC, cells, a);
    const qreal h = hOf(best, cells, a);
    return best + (h > 0 ? std::clamp((yy - top) / h, 0.0, 0.999) : 0.0);
}

void HeightLedger::snapshot()
{
    QMutexLocker lk(&m_mutex);
    m_snapFenH = m_fenH;
    m_snapFenC = m_fenC;
    m_snapCells = m_cells;      // 每个 QHash 隐式共享，之后只有被改到的块才复制
    m_snapAvg = avg();
}

} // namespace LiteMark
