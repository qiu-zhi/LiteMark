#include "TocListModel.h"

#include "MarkdownLineModel.h"

#include <QVariantList>
#include <QVariantMap>

namespace LiteMark {

TocListModel::TocListModel(MarkdownLineModel *owner, QObject *parent)
    : QAbstractListModel(parent), m_owner(owner)
{
    m_reloadTimer.setSingleShot(true);
    m_reloadTimer.setInterval(350);
    connect(&m_reloadTimer, &QTimer::timeout, this, &TocListModel::onReloadTimer);
    if (m_owner)
        connect(m_owner, &MarkdownLineModel::textChanged, this, &TocListModel::onTextChanged);
}

int TocListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid())
        return 0;
    return m_entries.size();
}

QVariant TocListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(index.row());
    switch (role) {
    case LevelRole:
        return e.level;
    case TitleRole:
        return e.title;
    case LineRole:
        return e.line;
    default:
        return {};
    }
}

QHash<int, QByteArray> TocListModel::roleNames() const
{
    return {
        { LevelRole, "level" },
        { TitleRole, "title" },
        { LineRole, "line" },
    };
}

int TocListModel::loadMore(int maxCount)
{
    if (!m_owner || !m_hasMore)
        return 0;
    maxCount = qBound(1, maxCount, 5000);
    const QVariantMap page = m_owner->tocScanPage(m_cursor, maxCount);
    const QVariantList list = page.value(QStringLiteral("entries")).toList();
    const int next = page.value(QStringLiteral("next")).toInt();
    const bool more = page.value(QStringLiteral("hasMore")).toBool();
    m_started = true;

    QVector<Entry> add;
    add.reserve(list.size());
    for (const QVariant &v : list) {
        const QVariantMap m = v.toMap();
        Entry e;
        e.level = qMax(1, m.value(QStringLiteral("level")).toInt());
        e.line = m.value(QStringLiteral("line")).toInt();
        e.title = m.value(QStringLiteral("title")).toString();
        add.append(std::move(e));
    }
    if (!add.isEmpty()) {
        const int first = m_entries.size();
        beginInsertRows(QModelIndex(), first, first + add.size() - 1);
        m_entries += add;
        endInsertRows();
        emit countChanged();
    }
    if (next != m_cursor)
        m_cursor = next;
    if (more != m_hasMore) {
        m_hasMore = more;
        emit hasMoreChanged();
    }
    return add.size();
}

void TocListModel::ensureFirstPage()
{
    if (m_entries.isEmpty() && m_hasMore)
        loadMore(200);
}

void TocListModel::reload()
{
    beginResetModel();
    m_entries.clear();
    m_cursor = 0;
    m_hasMore = true;
    endResetModel();
    emit countChanged();
    emit hasMoreChanged();
    m_started = true;
    loadMore(200);
}

void TocListModel::onTextChanged()
{
    // 没进过目录页就不扫描，确保编辑/打开大文件时零额外开销。
    if (!m_started)
        return;
    m_reloadTimer.start();
}

void TocListModel::onReloadTimer()
{
    if (!m_started)
        return;
    reload();
}

} // namespace LiteMark