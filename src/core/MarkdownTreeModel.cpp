#include <QDateTime>
#include "MarkdownTreeModel.h"

#include "app/AppSettings.h"

#include <QDir>
#include <QFileInfo>
#include <QJSEngine>
#include <QQmlEngine>
#include <algorithm>
#include <functional>

namespace LiteMark {

namespace {
MarkdownTreeModel *g_tree = nullptr;

QString loadStateName(int state)
{
    switch (state) {
    case MarkdownTreeModel::Loading:
        return QStringLiteral("loading");
    case MarkdownTreeModel::Loaded:
        return QStringLiteral("loaded");
    case MarkdownTreeModel::Error:
        return QStringLiteral("error");
    default:
        return QStringLiteral("unloaded");
    }
}
} // namespace

MarkdownTreeModel *MarkdownTreeModel::instance()
{
    if (!g_tree)
        g_tree = new MarkdownTreeModel;
    return g_tree;
}

MarkdownTreeModel *MarkdownTreeModel::create(QQmlEngine *, QJSEngine *)
{
    auto *m = instance();
    QQmlEngine::setObjectOwnership(m, QQmlEngine::CppOwnership);
    return m;
}

MarkdownTreeModel::MarkdownTreeModel(QObject *parent)
    : QAbstractListModel(parent)
{
    m_watchTimer.setSingleShot(true);
    m_watchTimer.setInterval(450);
    connect(&m_watchTimer, &QTimer::timeout, this, &MarkdownTreeModel::flushWatchReloads);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
            &MarkdownTreeModel::onDirectoryChanged);
#ifdef LITEMARK_WORKSPACE_PROVIDER
    m_provider = createWorkspaceProvider();
    connect(m_provider.get(), &WorkspaceProvider::batchReady,
            this, &MarkdownTreeModel::onBatch);
    connect(m_provider.get(), &WorkspaceProvider::scanFinished,
            this, &MarkdownTreeModel::onScanFinished);
    connect(m_provider.get(), &WorkspaceProvider::progressed,
            this, &MarkdownTreeModel::onProgress);
#else
    connect(&m_scanner, &DirectoryScanner::batchReady, this, &MarkdownTreeModel::onBatch);
    connect(&m_scanner, &DirectoryScanner::scanFinished, this,
            &MarkdownTreeModel::onScanFinished);
    connect(&m_scanner, &DirectoryScanner::progressed, this, &MarkdownTreeModel::onProgress);
#endif
}

void MarkdownTreeModel::startScan(const ScanRequest &request)
{
#ifdef LITEMARK_WORKSPACE_PROVIDER
    if (m_provider)
        m_provider->startScan(request);
#else
    m_scanner.startScan(request);
#endif
}

void MarkdownTreeModel::cancelScan()
{
#ifdef LITEMARK_WORKSPACE_PROVIDER
    if (m_provider)
        m_provider->cancel();
#else
    m_scanner.cancel();
#endif
}

QString MarkdownTreeModel::rootName() const
{
    if (m_rootPath.isEmpty())
        return {};
    const QString name = QFileInfo(m_rootPath).fileName();
    return name.isEmpty() ? m_rootPath : name;
}

int MarkdownTreeModel::addNode(const Node &node)
{
    const int idx = int(m_nodes.size());
    m_nodes.append(node);
    m_index.insert(node.path, idx);
    return idx;
}

int MarkdownTreeModel::nodeIndex(const QString &path) const
{
    return m_index.value(path, -1);
}

int MarkdownTreeModel::rowOfNode(int nodeIdx) const
{
    return int(m_visible.indexOf(nodeIdx));
}

int MarkdownTreeModel::countVisibleDescendants(int nodeIdx) const
{
    int count = 0;
    const Node &node = m_nodes.at(nodeIdx);
    for (int child : node.children) {
        ++count;
        if (m_nodes.at(child).isDir && m_nodes.at(child).expanded)
            count += countVisibleDescendants(child);
    }
    return count;
}

void MarkdownTreeModel::collectVisibleDescendants(int nodeIdx, QVector<int> &out) const
{
    const Node &node = m_nodes.at(nodeIdx);
    for (int child : node.children) {
        out.append(child);
        if (m_nodes.at(child).isDir && m_nodes.at(child).expanded)
            collectVisibleDescendants(child, out);
    }
}

void MarkdownTreeModel::collectExpanded(int nodeIdx, QSet<QString> &out) const
{
    const Node &node = m_nodes.at(nodeIdx);
    if (node.expanded)
        out.insert(node.path);
    for (int child : node.children)
        collectExpanded(child, out);
}

ScanOptions MarkdownTreeModel::scanOptions() const
{
    ScanOptions opt;
    AppSettings *settings = AppSettings::instance();
    opt.maxNodes = settings->workspaceMaxNodes();
    opt.maxDepth = settings->workspaceMaxDepth();
    static const QStringList defaults = {
        QStringLiteral(".git"),        QStringLiteral(".svn"),
        QStringLiteral(".hg"),         QStringLiteral("node_modules"),
        QStringLiteral("bower_components"), QStringLiteral("build"),
        QStringLiteral("dist"),        QStringLiteral("out"),
        QStringLiteral("target"),      QStringLiteral("obj"),
        QStringLiteral("bin"),         QStringLiteral(".venv"),
        QStringLiteral("venv"),        QStringLiteral("__pycache__"),
        QStringLiteral(".idea"),       QStringLiteral(".vs"),
        QStringLiteral(".gradle"),     QStringLiteral(".next"),
        QStringLiteral(".nuxt"),       QStringLiteral("vendor"),
        QStringLiteral("Pods"),        QStringLiteral("DerivedData"),
    };
    opt.excludes = defaults;
    for (const QString &e : settings->workspaceExcludes()) {
        if (!e.trimmed().isEmpty() && !opt.excludes.contains(e, Qt::CaseInsensitive))
            opt.excludes.append(e.trimmed());
    }
    return opt;
}

void MarkdownTreeModel::setRootPath(const QString &path)
{
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isDir())
        return;
    const QString absolute = fi.absoluteFilePath();
    if (absolute == m_rootPath && !m_nodes.isEmpty()) {
        refresh();
        return;
    }
    if (!fi.isReadable())
        return;

    QStringList carryExpanded = m_pendingExpandedPaths;
    if (!m_nodes.isEmpty()) {
        QSet<QString> expanded;
        collectExpanded(0, expanded);
        carryExpanded.append(expanded.values());
    }

    m_pendingRoot = absolute;
    m_pendingSwap = true;
    m_pendingExpandedPaths = carryExpanded;
    ++m_generation;
    cancelScan();
    m_errorCount = 0;
    m_incomplete = false;
    emit errorSummaryChanged();
    m_loading = true;
    emit loadingChanged();

    ScanRequest req;
    req.generation = m_generation;
    req.rootPath = absolute;
    req.targetPath = absolute;
    req.mode = ScanRequest::LoadChildren;
    req.options = scanOptions();
    startScan(req);
}

void MarkdownTreeModel::clear()
{
    if (m_rootPath.isEmpty() && m_nodes.isEmpty())
        return;
    ++m_generation;
    cancelScan();
    m_pendingSwap = false;
    m_pendingRoot.clear();
    m_pendingExpandedPaths.clear();
    m_watchTimer.stop();
    m_pendingWatchPaths.clear();
    beginResetModel();
    m_rootPath.clear();
    m_nodes.clear();
    m_index.clear();
    m_visible.clear();
    resetWatchers();
    endResetModel();
    m_loading = false;
    m_scannedCount = 0;
    m_currentScanPath.clear();
    m_errorCount = 0;
    m_incomplete = false;
    emit loadingChanged();
    emit progressChanged();
    emit errorSummaryChanged();
    emit countChanged();
    emit rootPathChanged();
}

void MarkdownTreeModel::refresh()
{
    if (m_rootPath.isEmpty())
        return;
    const QFileInfo rootInfo(m_rootPath);
    if (!rootInfo.exists() || !rootInfo.isDir() || !rootInfo.isReadable()) {
        clear();
        return;
    }
    QStringList expanded;
    if (!m_nodes.isEmpty()) {
        QSet<QString> set;
        collectExpanded(0, set);
        expanded = set.values();
    }
    m_pendingRoot = m_rootPath;
    m_pendingSwap = true;
    m_pendingExpandedPaths = expanded;
    ++m_generation;
    cancelScan();
    m_loading = true;
    emit loadingChanged();
    ScanRequest req;
    req.generation = m_generation;
    req.rootPath = m_rootPath;
    req.targetPath = m_rootPath;
    req.mode = ScanRequest::LoadChildren;
    req.options = scanOptions();
    startScan(req);
}

void MarkdownTreeModel::buildPendingRoot(const QVector<ScanEntry> &entries)
{
    beginResetModel();
    m_rootPath = m_pendingRoot;
    m_pendingSwap = false;
    m_nodes.clear();
    m_index.clear();
    m_visible.clear();

    Node root;
    root.path = m_rootPath;
    root.name = QFileInfo(m_rootPath).fileName();
    if (root.name.isEmpty())
        root.name = m_rootPath;
    root.isDir = true;
    root.parent = -1;
    root.loadState = Loaded;
    root.mtime = QFileInfo(m_rootPath).lastModified().toMSecsSinceEpoch();
    addNode(root);

    QVector<ScanEntry> sorted = entries;
    std::sort(sorted.begin(), sorted.end(), [](const ScanEntry &a, const ScanEntry &b) {
        if (a.isDir != b.isDir)
            return a.isDir;
        return a.name.localeAwareCompare(b.name) < 0;
    });
    for (const ScanEntry &e : std::as_const(sorted)) {
        Node child;
        child.path = e.path;
        child.name = e.name;
        child.isDir = e.isDir;
        child.parent = 0;
        child.mtime = e.mtime;
        const int idx = addNode(child);
        m_nodes[0].children.append(idx);
    }
    rebuildVisibleRows();
    endResetModel();
    emit countChanged();
    emit rootPathChanged();
    resetWatchers();
    applyPendingExpanded();
}

void MarkdownTreeModel::onBatch(const ScanBatch &batch)
{
    if (batch.generation != m_generation)
        return;
    m_scannedCount = batch.scannedCount;
    m_currentScanPath = batch.currentPath;
    emit progressChanged();

    if (m_pendingSwap) {
        buildPendingRoot(batch.entries);
        return;
    }
    if (batch.entries.isEmpty())
        return;

    const QString parentPath = batch.entries.constFirst().parentPath;
    const int parentIdx = nodeIndex(parentPath);
    if (parentIdx < 0)
        return;
    if (m_nodes.at(parentIdx).loadState != Loading)
        m_nodes[parentIdx].loadState = Loading;
    const bool parentExpanded = m_nodes.at(parentIdx).expanded;

    QVector<int> newIndices;
    for (const ScanEntry &e : batch.entries) {
        if (e.parentPath != parentPath)
            continue;
        if (m_index.contains(e.path))
            continue;
        Node child;
        child.path = e.path;
        child.name = e.name;
        child.isDir = e.isDir;
        child.parent = parentIdx;
        child.mtime = e.mtime;
        newIndices.append(addNode(child));
    }
    if (newIndices.isEmpty())
        return;
    // addNode() 会让 m_nodes 扩容，之前拿着的 Node& 会悬空 —— 这里必须重新按下标
    // 取。大目录一次插入几百个子项时，旧代码就是在这里 use-after-free 崩溃的
    // （用户 2026-12-03：加载大目录后展开子目录 / 打开文件闪退）。
    for (int idx : std::as_const(newIndices))
        m_nodes[parentIdx].children.append(idx);

    const int parentRow = rowOfNode(parentIdx);
    if (parentIdx == 0) {
        // 根节点本身不出现在可见行里，它的子项永远可见；后续批次追加到列表末尾。
        const int start = int(m_visible.size());
        beginInsertRows(QModelIndex(), start, start + int(newIndices.size()) - 1);
        for (int i = 0; i < newIndices.size(); ++i)
            m_visible.append(newIndices.at(i));
        endInsertRows();
        emit countChanged();
    } else if (parentExpanded && parentRow >= 0) {
        const int start = parentRow + 1 + countVisibleDescendants(parentIdx)
                - newIndices.size();
        beginInsertRows(QModelIndex(), start, start + int(newIndices.size()) - 1);
        for (int i = 0; i < newIndices.size(); ++i)
            m_visible.insert(start + i, newIndices.at(i));
        endInsertRows();
        emit countChanged();
    }
    applyPendingExpanded();
}

void MarkdownTreeModel::onScanFinished(const ScanResult &result)
{
    if (result.generation != m_generation)
        return;

    m_errorCount += int(result.errors.size());
    if (result.status == ScanResult::LimitReached || result.status == ScanResult::Failed)
        m_incomplete = true;
    emit errorSummaryChanged();

    if (m_pendingSwap) {
        if (result.status == ScanResult::Failed) {
            m_pendingSwap = false;
            m_pendingRoot.clear();
        } else {
            buildPendingRoot({});
        }
    } else {
        const QString target = result.targetPath.isEmpty() ? result.rootPath
                                                           : result.targetPath;
        const int idx = nodeIndex(target);
        if (idx >= 0 && m_nodes.at(idx).isDir) {
            m_nodes[idx].loadState =
                    result.status == ScanResult::Failed ? Error : Loaded;
            m_nodes[idx].error = result.errors.join(QStringLiteral("; "));
            const int row = rowOfNode(idx);
            if (row >= 0)
                emit dataChanged(index(row, 0), index(row, 0),
                                 { LoadStateRole, ErrorRole, HasChildrenRole });
        }
    }
    resetWatchers();
    updateLoadingState();
    applyPendingExpanded();
}

void MarkdownTreeModel::onProgress(qint64 generation, int scanned, const QString &currentPath)
{
    if (generation != m_generation)
        return;
    m_scannedCount = scanned;
    m_currentScanPath = currentPath;
    emit progressChanged();
    emit scanProgress(generation, scanned, currentPath);
}

void MarkdownTreeModel::updateLoadingState()
{
    bool anyLoading = m_pendingSwap;
    for (const Node &n : std::as_const(m_nodes)) {
        if (n.loadState == Loading) {
            anyLoading = true;
            break;
        }
    }
    if (m_loading == anyLoading)
        return;
    m_loading = anyLoading;
    emit loadingChanged();
}

void MarkdownTreeModel::ensureChildrenLoaded(const QString &path)
{
    const int idx = nodeIndex(path);
    if (idx < 0)
        return;
    Node &node = m_nodes[idx];
    if (!node.isDir)
        return;
    if (node.loadState == Loading || node.loadState == Loaded)
        return;
    node.loadState = Loading;
    node.error.clear();
    const int row = rowOfNode(idx);
    if (row >= 0)
        emit dataChanged(index(row, 0), index(row, 0),
                         { LoadStateRole, HasChildrenRole, ErrorRole });
    m_loading = true;
    emit loadingChanged();

    ScanRequest req;
    req.generation = m_generation;
    req.rootPath = m_rootPath;
    req.targetPath = path;
    req.mode = ScanRequest::LoadChildren;
    req.options = scanOptions();
    startScan(req);
}

void MarkdownTreeModel::insertCachedChildren(int nodeIdx)
{
    const int row = rowOfNode(nodeIdx);
    if (row < 0)
        return;
    QVector<int> added;
    collectVisibleDescendants(nodeIdx, added);
    if (added.isEmpty())
        return;
    beginInsertRows(QModelIndex(), row + 1, row + int(added.size()));
    for (int i = 0; i < added.size(); ++i)
        m_visible.insert(row + 1 + i, added.at(i));
    endInsertRows();
    emit countChanged();
}

void MarkdownTreeModel::toggle(int row)
{
    if (row < 0 || row >= m_visible.size())
        return;
    const int nodeIdx = m_visible.at(row);
    Node &node = m_nodes[nodeIdx];
    if (!node.isDir)
        return;

    if (node.expanded) {
        QVector<int> removed;
        collectVisibleDescendants(nodeIdx, removed);
        node.expanded = false;
        if (!removed.isEmpty()) {
            beginRemoveRows(QModelIndex(), row + 1, row + int(removed.size()));
            m_visible.remove(row + 1, int(removed.size()));
            endRemoveRows();
            emit countChanged();
        }
        emit dataChanged(index(row, 0), index(row, 0),
                         { ExpandedRole, HasChildrenRole, LoadStateRole });
    } else {
        node.expanded = true;
        if (node.loadState == Loaded) {
            insertCachedChildren(nodeIdx);
        } else {
            ensureChildrenLoaded(node.path);
        }
        emit dataChanged(index(row, 0), index(row, 0),
                         { ExpandedRole, HasChildrenRole, LoadStateRole });
    }
    resetWatchers();
    emit expandedChanged();
}

void MarkdownTreeModel::reloadDirectory(const QString &path)
{
    const int idx = nodeIndex(path);
    if (idx < 0)
        return;
    Node &node = m_nodes[idx];
    if (!node.isDir || node.loadState == Loading)
        return;

    QVector<int> removed;
    if (node.expanded)
        collectVisibleDescendants(idx, removed);
    if (!removed.isEmpty()) {
        const int row = rowOfNode(idx);
        if (row >= 0) {
            beginRemoveRows(QModelIndex(), row + 1, row + int(removed.size()));
            m_visible.remove(row + 1, int(removed.size()));
            endRemoveRows();
            emit countChanged();
        }
    }
    // 旧子树的索引从哈希里摘掉（节点本体留在向量里当孤儿，不阻断行号），
    // 这样重新加载同名路径时不会因为旧索引被判成重复。
    for (int child : std::as_const(node.children))
        dropIndexSubtree(child);
    node.children.clear();
    node.loadState = Loading;
    node.error.clear();
    const int row = rowOfNode(idx);
    if (row >= 0)
        emit dataChanged(index(row, 0), index(row, 0),
                         { LoadStateRole, HasChildrenRole, ErrorRole });
    m_loading = true;
    emit loadingChanged();

    ScanRequest req;
    req.generation = m_generation;
    req.rootPath = m_rootPath;
    req.targetPath = path;
    req.mode = ScanRequest::LoadChildren;
    req.options = scanOptions();
    startScan(req);
    resetWatchers();
}

void MarkdownTreeModel::dropIndexSubtree(int nodeIdx)
{
    const Node &node = m_nodes.at(nodeIdx);
    m_index.remove(node.path);
    for (int child : node.children)
        dropIndexSubtree(child);
}

void MarkdownTreeModel::applyPendingExpanded()
{
    if (m_pendingExpandedPaths.isEmpty() || m_nodes.isEmpty())
        return;
    QStringList remaining;
    for (const QString &path : std::as_const(m_pendingExpandedPaths)) {
        const int idx = nodeIndex(path);
        if (idx < 0) {
            remaining.append(path);
            continue;
        }
        Node &node = m_nodes[idx];
        if (!node.isDir)
            continue;
        const bool wasExpanded = node.expanded;
        if (!wasExpanded) {
            node.expanded = true;
            const int row = rowOfNode(idx);
            if (row >= 0)
                emit dataChanged(index(row, 0), index(row, 0), { ExpandedRole });
            if (node.loadState == Loaded)
                insertCachedChildren(idx);
            else
                ensureChildrenLoaded(path);
        } else if (node.loadState == Unloaded || node.loadState == Error) {
            ensureChildrenLoaded(path);
        }
    }
    m_pendingExpandedPaths = remaining;
    emit expandedChanged();
}

void MarkdownTreeModel::cancelLoading()
{
    ++m_generation;
    cancelScan();
    m_pendingSwap = false;
    m_pendingRoot.clear();
    m_pendingExpandedPaths.clear();
    for (Node &node : m_nodes) {
        if (node.loadState == Loading)
            node.loadState = node.children.isEmpty() ? Unloaded : Loaded;
    }
    if (!m_visible.isEmpty())
        emit dataChanged(index(0, 0), index(int(m_visible.size()) - 1, 0),
                         { LoadStateRole, ErrorRole, HasChildrenRole });
    m_loading = false;
    emit loadingChanged();
    resetWatchers();
}

QStringList MarkdownTreeModel::expandedPaths() const
{
    if (m_nodes.isEmpty())
        return {};
    QSet<QString> set;
    collectExpanded(0, set);
    return set.values();
}

void MarkdownTreeModel::applyExpandedPaths(const QStringList &paths)
{
    m_pendingExpandedPaths = paths;
    applyPendingExpanded();
}

void MarkdownTreeModel::resetWatchers()
{
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());
    if (m_rootPath.isEmpty())
        return;
    QStringList dirs;
    dirs.append(m_rootPath);
    for (const Node &n : std::as_const(m_nodes)) {
        if (n.isDir && n.expanded && n.loadState == Loaded && n.path != m_rootPath)
            dirs.append(n.path);
    }
    dirs.removeDuplicates();
    if (!dirs.isEmpty())
        m_watcher.addPaths(dirs);
}

void MarkdownTreeModel::onDirectoryChanged(const QString &path)
{
    m_pendingWatchPaths.insert(path);
    m_watchTimer.start();
}

void MarkdownTreeModel::flushWatchReloads()
{
    const QSet<QString> paths = m_pendingWatchPaths;
    m_pendingWatchPaths.clear();
    for (const QString &path : paths) {
        if (path == m_rootPath) {
            refresh();
            continue;
        }
        const int idx = nodeIndex(path);
        if (idx >= 0 && m_nodes.at(idx).isDir && m_nodes.at(idx).expanded)
            reloadDirectory(path);
    }
}

void MarkdownTreeModel::rebuildVisibleRows()
{
    m_visible.clear();
    if (m_nodes.isEmpty())
        return;
    std::function<void(int)> walk = [&](int nodeIdx) {
        for (int child : m_nodes.at(nodeIdx).children) {
            m_visible.append(child);
            if (m_nodes.at(child).isDir && m_nodes.at(child).expanded)
                walk(child);
        }
    };
    walk(0);
}

int MarkdownTreeModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_visible.size());
}

QVariant MarkdownTreeModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_visible.size())
        return {};
    const Node &n = m_nodes.at(m_visible.at(index.row()));
    switch (role) {
    case NameRole:
        return n.name;
    case PathRole:
        return n.path;
    case IsDirRole:
        return n.isDir;
    case DepthRole: {
        int depth = 0;
        int p = n.parent;
        while (p > 0) {
            ++depth;
            p = m_nodes.at(p).parent;
        }
        return depth;
    }
    case ExpandedRole:
        return n.expanded;
    case HasChildrenRole:
        return n.isDir && (n.loadState != Loaded || !n.children.isEmpty());
    case LoadStateRole:
        return loadStateName(n.loadState);
    case ErrorRole:
        return n.error;
    default:
        return {};
    }
}

QHash<int, QByteArray> MarkdownTreeModel::roleNames() const
{
    return {
        { NameRole, "name" },
        { PathRole, "path" },
        { IsDirRole, "isDir" },
        { DepthRole, "depth" },
        { ExpandedRole, "expanded" },
        { HasChildrenRole, "hasChildren" },
        { LoadStateRole, "loadState" },
        { ErrorRole, "errorText" },
    };
}

} // namespace LiteMark
