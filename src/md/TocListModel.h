#pragma once

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QTimer>
#include <QVariant>
#include <QVector>

namespace LiteMark {

class MarkdownLineModel;

// 文章目录的懒加载模型（QML ListView 使用），避免把整份目录拷成 JS 数组。
//
// 加载策略：
//   - 文档打开时不扫描标题（构造后 count == 0、hasMore == true）；
//   - 用户切到"目录"分页才调用 ensureFirstPage()/loadMore()，每次只扫一页
//     （默认 200 个标题），扫描游标停在行表中间，不阻塞打开/编辑；
//   - 视图滚动到接近底部时再 loadMore()；
//   - 文档编辑后 350ms 防抖重扫第一页，并且只有这个模型真正被使用过才参与。
class TocListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY hasMoreChanged)

public:
    enum Role {
        LevelRole = Qt::UserRole + 1,
        TitleRole,
        LineRole
    };

    struct Entry {
        int level = 1;
        int line = 0;
        QString title;
    };

    explicit TocListModel(MarkdownLineModel *owner, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_entries.size(); }
    bool hasMore() const { return m_hasMore; }
    // 仅 GUI 线程读取（VirtualPaintItem 用它维护渲染线程用的只读快照）。
    const Entry &entryAt(int row) const { return m_entries.at(row); }

    // 从当前游标继续扫描，最多收集 maxCount 个标题；返回新增条目数。
    Q_INVOKABLE int loadMore(int maxCount = 200);
    // 首次进入目录页时只加载第一页；已经加载过则有内容就直接复用。
    Q_INVOKABLE void ensureFirstPage();
    // 文档内容变化（防抖后）或外部要求时，重置并重新加载第一页。
    Q_INVOKABLE void reload();

signals:
    void countChanged();
    void hasMoreChanged();

private slots:
    void onTextChanged();
    void onReloadTimer();

private:
    MarkdownLineModel *m_owner = nullptr;
    QVector<Entry> m_entries;
    int m_cursor = 0;
    bool m_hasMore = true;
    bool m_started = false;
    QTimer m_reloadTimer;
};

} // namespace LiteMark