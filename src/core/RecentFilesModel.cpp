#include "RecentFilesModel.h"

#include "FileUtils.h"
#include "app/AppSettings.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJSEngine>
#include <QQmlEngine>

namespace LiteMark {

namespace {
RecentFilesModel *g_recent = nullptr;
}

RecentFilesModel *RecentFilesModel::instance()
{
    if (!g_recent)
        g_recent = new RecentFilesModel;
    return g_recent;
}

RecentFilesModel *RecentFilesModel::create(QQmlEngine *, QJSEngine *)
{
    auto *m = instance();
    QQmlEngine::setObjectOwnership(m, QQmlEngine::CppOwnership);
    return m;
}

RecentFilesModel::RecentFilesModel(QObject *parent)
    : QAbstractListModel(parent)
{
    load();
    connect(AppSettings::instance(), &AppSettings::recentLimitChanged, this, [this] {
        const int limit = AppSettings::instance()->recentLimit();
        if (m_paths.size() > limit) {
            beginResetModel();
            m_paths = m_paths.mid(0, limit);
            endResetModel();
            emit countChanged();
            save();
        }
    });
}

void RecentFilesModel::load()
{
    QStringList paths = AppSettings::instance()->recentFiles();
    const int limit = AppSettings::instance()->recentLimit();
    if (paths.size() > limit)
        paths = paths.mid(0, limit);
    applyList(paths);
}

void RecentFilesModel::save()
{
    AppSettings::instance()->setRecentFiles(m_paths);
}

void RecentFilesModel::applyList(const QStringList &paths)
{
    beginResetModel();
    m_paths = paths;
    endResetModel();
    emit countChanged();
}

int RecentFilesModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_paths.size());
}

QVariant RecentFilesModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_paths.size())
        return {};
    const QString &path = m_paths.at(index.row());
    switch (role) {
    case PathRole:
        return path;
    case TitleRole:
        return QFileInfo(path).fileName();
    case FolderRole:
        return QFileInfo(path).absolutePath();
    case ExistsRole:
        return QFileInfo::exists(path);
    default:
        return {};
    }
}

QHash<int, QByteArray> RecentFilesModel::roleNames() const
{
    return {
        { PathRole, "path" },
        { TitleRole, "title" },
        { FolderRole, "folder" },
        { ExistsRole, "exists" },
    };
}

void RecentFilesModel::add(const QString &path)
{
    if (path.isEmpty())
        return;
    // 冒烟 / 自检会打开临时样本文档，别把它们塞进用户的"最近文件"。
    // （--smoke 是自检专用入口，正常启动不会带。）
    if (QCoreApplication::arguments().contains(QStringLiteral("--smoke")))
        return;
    const QFileInfo fi(path);
    const QString canonical = fi.canonicalFilePath();
    const QString value = canonical.isEmpty() ? fi.absoluteFilePath() : canonical;
    if (value.isEmpty())
        return;

    QStringList next = m_paths;
    // Windows 路径不区分大小写，removeAll 会把 c:\A.md 与 C:\a.md 当成两条。
    for (int i = next.size() - 1; i >= 0; --i) {
        if (samePath(next.at(i), value))
            next.removeAt(i);
    }
    next.prepend(value);
    const int limit = AppSettings::instance()->recentLimit();
    if (next.size() > limit)
        next = next.mid(0, limit);
    if (next == m_paths)
        return;
    applyList(next);
    save();
}

void RecentFilesModel::removeAt(int row)
{
    if (row < 0 || row >= m_paths.size())
        return;
    QStringList next = m_paths;
    next.removeAt(row);
    applyList(next);
    save();
}

void RecentFilesModel::clear()
{
    if (m_paths.isEmpty())
        return;
    applyList({});
    save();
}

} // namespace LiteMark
