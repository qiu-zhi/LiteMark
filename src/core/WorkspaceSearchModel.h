#pragma once

#include "DirectoryScanner.h"

#include <QAbstractListModel>
#include <QTimer>
#include <QVector>
#include <qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

namespace LiteMark {

// 工作区文件名搜索：只在工作区打开时使用，后台全量扫描后按文件名 / 相对路径
// 过滤，只接受 Markdown 文件。查询为空时不启动扫描。
class WorkspaceSearchModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString rootPath READ rootPath WRITE setRootPath NOTIFY rootPathChanged)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool searching READ searching NOTIFY searchingChanged)
    Q_PROPERTY(bool truncated READ truncated NOTIFY truncatedChanged)

public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        PathRole,
        RelativePathRole,
    };

    explicit WorkspaceSearchModel(QObject *parent = nullptr);

    static WorkspaceSearchModel *instance();
    static WorkspaceSearchModel *create(QQmlEngine *, QJSEngine *);

    QString rootPath() const { return m_rootPath; }
    void setRootPath(const QString &v);
    QString query() const { return m_query; }
    void setQuery(const QString &v);
    int count() const { return int(m_results.size()); }
    bool searching() const { return m_searching; }
    bool truncated() const { return m_truncated; }

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void rootPathChanged();
    void queryChanged();
    void countChanged();
    void searchingChanged();
    void truncatedChanged();

private slots:
    void restartSearch();
    void onBatch(const LiteMark::ScanBatch &batch);
    void onScanFinished(const LiteMark::ScanResult &result);

private:
    void clearResults();
    ScanOptions searchOptions() const;

    DirectoryScanner m_scanner;
    QTimer m_debounce;
    QString m_rootPath;
    QString m_query;
    QVector<ScanEntry> m_results;
    quint64 m_generation = 0;
    bool m_searching = false;
    bool m_truncated = false;
};

} // namespace LiteMark