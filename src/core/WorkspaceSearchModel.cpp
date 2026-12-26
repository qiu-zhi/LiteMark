#include "WorkspaceSearchModel.h"

#include "AppSettings.h"

#include <QDir>
#include <QFileInfo>
#include <QQmlEngine>
#include <QJSEngine>

namespace LiteMark {

namespace {
WorkspaceSearchModel *g_searchModel = nullptr;
constexpr int kMaxResults = 500;
}

WorkspaceSearchModel *WorkspaceSearchModel::instance()
{
    if (!g_searchModel)
        g_searchModel = new WorkspaceSearchModel;
    return g_searchModel;
}

WorkspaceSearchModel *WorkspaceSearchModel::create(QQmlEngine *, QJSEngine *)
{
    auto *m = instance();
    QQmlEngine::setObjectOwnership(m, QQmlEngine::CppOwnership);
    return m;
}

WorkspaceSearchModel::WorkspaceSearchModel(QObject *parent)
    : QAbstractListModel(parent)
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(250);
    connect(&m_debounce, &QTimer::timeout, this, &WorkspaceSearchModel::restartSearch);
    connect(&m_scanner, &DirectoryScanner::batchReady,
            this, &WorkspaceSearchModel::onBatch);
    connect(&m_scanner, &DirectoryScanner::scanFinished,
            this, &WorkspaceSearchModel::onScanFinished);
}

void WorkspaceSearchModel::setRootPath(const QString &v)
{
    const QString next = v.trimmed();
    if (m_rootPath == next)
        return;
    m_rootPath = next;
    emit rootPathChanged();
    clearResults();
    if (!m_query.trimmed().isEmpty())
        m_debounce.start();
}

void WorkspaceSearchModel::setQuery(const QString &v)
{
    if (m_query == v)
        return;
    m_query = v;
    emit queryChanged();
    if (m_query.trimmed().isEmpty()) {
        m_debounce.stop();
        m_generation++;
        m_scanner.cancel();
        clearResults();
        if (m_searching) {
            m_searching = false;
            emit searchingChanged();
        }
        return;
    }
    m_debounce.start();
}

int WorkspaceSearchModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_results.size());
}

QVariant WorkspaceSearchModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_results.size())
        return {};
    const ScanEntry &e = m_results.at(index.row());
    switch (role) {
    case NameRole:
        return e.name;
    case PathRole:
        return e.path;
    case RelativePathRole:
        return QDir(m_rootPath).relativeFilePath(e.path);
    default:
        return {};
    }
}

QHash<int, QByteArray> WorkspaceSearchModel::roleNames() const
{
    return {
        { NameRole, QByteArrayLiteral("name") },
        { PathRole, QByteArrayLiteral("path") },
        { RelativePathRole, QByteArrayLiteral("relativePath") },
    };
}

void WorkspaceSearchModel::clearResults()
{
    if (m_results.isEmpty()) {
        if (m_truncated) {
            m_truncated = false;
            emit truncatedChanged();
        }
        return;
    }
    beginResetModel();
    m_results.clear();
    endResetModel();
    if (m_truncated) {
        m_truncated = false;
        emit truncatedChanged();
    }
    emit countChanged();
}

void WorkspaceSearchModel::restartSearch()
{
    m_debounce.stop();
    if (m_rootPath.isEmpty() || m_query.trimmed().isEmpty()) {
        m_searching = false;
        emit searchingChanged();
        return;
    }

    m_generation++;
    m_scanner.cancel();
    clearResults();
    m_searching = true;
    emit searchingChanged();

    ScanRequest req;
    req.generation = m_generation;
    req.rootPath = m_rootPath;
    req.targetPath = m_rootPath;
    req.mode = ScanRequest::FullScan;
    req.options = searchOptions();
    m_scanner.startScan(req);
}

void WorkspaceSearchModel::onBatch(const LiteMark::ScanBatch &batch)
{
    if (batch.generation != m_generation || m_truncated)
        return;

    const QString needle = m_query.trimmed();
    QVector<ScanEntry> matches;
    for (const ScanEntry &e : batch.entries) {
        if (e.isDir || !e.isMarkdown)
            continue;
        const QString rel = QDir(m_rootPath).relativeFilePath(e.path);
        if (e.name.contains(needle, Qt::CaseInsensitive)
            || rel.contains(needle, Qt::CaseInsensitive)) {
            matches.append(e);
        }
    }
    if (matches.isEmpty())
        return;

    int accepted = 0;
    QVector<ScanEntry> added;
    for (const ScanEntry &e : std::as_const(matches)) {
        if (int(m_results.size()) >= kMaxResults) {
            m_truncated = true;
            emit truncatedChanged();
            m_scanner.cancel();
            break;
        }
        added.append(e);
        ++accepted;
    }
    if (added.isEmpty())
        return;

    const int first = int(m_results.size());
    beginInsertRows(QModelIndex(), first, first + added.size() - 1);
    for (const ScanEntry &e : std::as_const(added))
        m_results.append(e);
    endInsertRows();
    emit countChanged();
}

void WorkspaceSearchModel::onScanFinished(const LiteMark::ScanResult &result)
{
    if (result.generation != m_generation)
        return;
    if (m_searching) {
        m_searching = false;
        emit searchingChanged();
    }
    if (result.status == ScanResult::LimitReached && !m_truncated) {
        m_truncated = true;
        emit truncatedChanged();
    }
}

ScanOptions WorkspaceSearchModel::searchOptions() const
{
    ScanOptions opt;
    opt.maxDepth = AppSettings::instance()->workspaceMaxDepth();
    opt.maxNodes = AppSettings::instance()->workspaceMaxNodes();
    opt.maxEntriesPerDir = 50000;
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
    for (const QString &e : AppSettings::instance()->workspaceExcludes()) {
        if (!e.trimmed().isEmpty() && !opt.excludes.contains(e, Qt::CaseInsensitive))
            opt.excludes.append(e.trimmed());
    }
    return opt;
}

} // namespace LiteMark