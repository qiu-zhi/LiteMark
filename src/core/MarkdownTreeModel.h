#pragma once

#include "WorkspaceProvider.h"

#include <QAbstractListModel>
#include <memory>
#include <QFileSystemWatcher>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

namespace LiteMark {

// 目录树：只读用户展开的目录一层，后台线程扫描、增量插入可见行。
// 节点路径是稳定 ID；异步批次按路径定位父节点，不依赖 QVector 下标。
class MarkdownTreeModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QString rootPath READ rootPath NOTIFY rootPathChanged)
    Q_PROPERTY(QString rootName READ rootName NOTIFY rootPathChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(int scannedCount READ scannedCount NOTIFY progressChanged)
    Q_PROPERTY(QString currentScanPath READ currentScanPath NOTIFY progressChanged)
    Q_PROPERTY(int errorCount READ errorCount NOTIFY errorSummaryChanged)
    Q_PROPERTY(bool incomplete READ incomplete NOTIFY errorSummaryChanged)

public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        PathRole,
        IsDirRole,
        DepthRole,
        ExpandedRole,
        HasChildrenRole,
        LoadStateRole,
        ErrorRole,
    };
    Q_ENUM(Roles)

    enum LoadState {
        Unloaded = 0,
        Loading = 1,
        Loaded = 2,
        Error = 3,
    };

    static MarkdownTreeModel *instance();
    static MarkdownTreeModel *create(QQmlEngine *qml, QJSEngine *js);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString rootPath() const { return m_rootPath; }
    QString rootName() const;
    int count() const { return int(m_visible.size()); }
    bool loading() const { return m_loading; }
    int scannedCount() const { return m_scannedCount; }
    QString currentScanPath() const { return m_currentScanPath; }
    int errorCount() const { return m_errorCount; }
    bool incomplete() const { return m_incomplete; }

    Q_INVOKABLE void setRootPath(const QString &path);
    Q_INVOKABLE void clear();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void toggle(int row);
    Q_INVOKABLE void ensureChildrenLoaded(const QString &path);
    Q_INVOKABLE void reloadDirectory(const QString &path);
    Q_INVOKABLE void cancelLoading();
    Q_INVOKABLE QStringList expandedPaths() const;
    Q_INVOKABLE void applyExpandedPaths(const QStringList &paths);

signals:
    void rootPathChanged();
    void countChanged();
    void loadingChanged();
    void progressChanged();
    void errorSummaryChanged();
    void expandedChanged();
    void scanProgress(qint64 generation, int scanned, const QString &currentPath);

private slots:
    void onBatch(const ScanBatch &batch);
    void onScanFinished(const ScanResult &result);
    void onProgress(qint64 generation, int scanned, const QString &currentPath);
    void onDirectoryChanged(const QString &path);
    void flushWatchReloads();

private:
    struct Node {
        QString path;
        QString name;
        bool isDir = false;
        int parent = -1;
        QVector<int> children;
        bool expanded = false;
        int loadState = Unloaded;
        qint64 mtime = 0;
        QString error;
    };

    explicit MarkdownTreeModel(QObject *parent = nullptr);

    int addNode(const Node &node);
    int nodeIndex(const QString &path) const;
    int rowOfNode(int nodeIdx) const;
    int countVisibleDescendants(int nodeIdx) const;
    void collectVisibleDescendants(int nodeIdx, QVector<int> &out) const;
    void collectExpanded(int nodeIdx, QSet<QString> &out) const;
    void rebuildVisibleRows();
    void buildPendingRoot(const QVector<ScanEntry> &entries);
    void insertCachedChildren(int nodeIdx);
    void applyPendingExpanded();
    void resetWatchers();
    void updateLoadingState();
    void dropIndexSubtree(int nodeIdx);
    ScanOptions scanOptions() const;
    void startScan(const ScanRequest &request);
    void cancelScan();

    QVector<Node> m_nodes;
    QHash<QString, int> m_index;
    QVector<int> m_visible;
    QString m_rootPath;
    QString m_pendingRoot;
    bool m_pendingSwap = false;
    QStringList m_pendingExpandedPaths;
    quint64 m_generation = 0;
    bool m_loading = false;
    int m_scannedCount = 0;
    QString m_currentScanPath;
    int m_errorCount = 0;
    bool m_incomplete = false;

    // 内部实验开关由 CMake 的 LITEMARK_WORKSPACE_PROVIDER 控制：
    // 关闭时保持原来的 DirectoryScanner 直连路径；打开后才走 provider 抽象。
#ifdef LITEMARK_WORKSPACE_PROVIDER
    std::unique_ptr<WorkspaceProvider> m_provider;
#else
    DirectoryScanner m_scanner;
#endif
    QFileSystemWatcher m_watcher;
    QTimer m_watchTimer;
    QSet<QString> m_pendingWatchPaths;
};

} // namespace LiteMark
