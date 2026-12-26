#include "WorkspaceStore.h"

#include "app/AppSettings.h"

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJSEngine>
#include <QQmlEngine>
#include <QSaveFile>
#include <QStandardPaths>

namespace LiteMark {

namespace {
constexpr int kRecentWorkspaceLimit = 10;
constexpr int kSnapshotVersion = 1;

QString normalizeRoot(const QString &root)
{
    const QFileInfo fi(root);
    return fi.exists() ? fi.absoluteFilePath() : root;
}
} // namespace

WorkspaceStore *WorkspaceStore::g_store = nullptr;

WorkspaceStore::WorkspaceStore(QObject *parent)
    : QObject(parent)
{
}

WorkspaceStore *WorkspaceStore::instance()
{
    if (!g_store)
        g_store = new WorkspaceStore;
    return g_store;
}

WorkspaceStore *WorkspaceStore::create(QQmlEngine *, QJSEngine *)
{
    auto *s = instance();
    QQmlEngine::setObjectOwnership(s, QQmlEngine::CppOwnership);
    return s;
}

QString WorkspaceStore::snapshotPath(const QString &root) const
{
    const QString hash = QString::fromLatin1(
            QCryptographicHash::hash(normalizeRoot(root).toUtf8(), QCryptographicHash::Sha1)
                    .toHex());
    const QString dir = AppSettings::instance()->dataPath() + QStringLiteral("/workspaces");
    QDir().mkpath(dir);
    return dir + QLatin1Char('/') + hash + QStringLiteral(".json");
}

WorkspaceSnapshot WorkspaceStore::loadSnapshot(const QString &root) const
{
    WorkspaceSnapshot snap;
    QFile f(snapshotPath(root));
    if (!f.open(QIODevice::ReadOnly))
        return snap;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return snap;
    const QJsonObject o = doc.object();
    snap.version = o.value(QStringLiteral("version")).toInt(kSnapshotVersion);
    snap.root = o.value(QStringLiteral("root")).toString();
    for (const QJsonValue &v : o.value(QStringLiteral("expandedPaths")).toArray())
        snap.expandedPaths.append(v.toString());
    snap.selectedPath = o.value(QStringLiteral("selectedPath")).toString();
    snap.scrollTop = o.value(QStringLiteral("scrollTop")).toInt();
    snap.savedAt = qint64(o.value(QStringLiteral("savedAt")).toDouble());
    snap.rootMtime = qint64(o.value(QStringLiteral("rootMtime")).toDouble());
    return snap;
}

bool WorkspaceStore::saveSnapshot(const QString &root, const WorkspaceSnapshot &snap)
{
    if (root.isEmpty())
        return false;
    QJsonObject o;
    o.insert(QStringLiteral("version"), kSnapshotVersion);
    o.insert(QStringLiteral("root"), root);
    QJsonArray expanded;
    for (const QString &p : snap.expandedPaths)
        expanded.append(p);
    o.insert(QStringLiteral("expandedPaths"), expanded);
    o.insert(QStringLiteral("selectedPath"), snap.selectedPath);
    o.insert(QStringLiteral("scrollTop"), snap.scrollTop);
    o.insert(QStringLiteral("savedAt"), double(snap.savedAt));
    o.insert(QStringLiteral("rootMtime"), double(snap.rootMtime));

    QSaveFile f(snapshotPath(root));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
    return f.commit();
}

QVariantList WorkspaceStore::parseRecent() const
{
    const QString json = AppSettings::instance()->workspaceRecentJson();
    if (json.isEmpty())
        return {};
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isArray())
        return {};
    QVariantList items;
    for (const QJsonValue &v : doc.array()) {
        const QJsonObject o = v.toObject();
        const QString root = o.value(QStringLiteral("root")).toString();
        if (root.isEmpty())
            continue;
        QVariantMap m;
        m.insert(QStringLiteral("root"), root);
        m.insert(QStringLiteral("displayName"),
                 o.value(QStringLiteral("displayName")).toString(QFileInfo(root).fileName()));
        m.insert(QStringLiteral("lastOpenedAt"),
                 qint64(o.value(QStringLiteral("lastOpenedAt")).toDouble()));
        m.insert(QStringLiteral("available"),
                 QFileInfo(root).exists() && QFileInfo(root).isDir());
        items.append(m);
    }
    return items;
}

void WorkspaceStore::writeRecent(const QVariantList &items)
{
    QJsonArray arr;
    for (const QVariant &v : items) {
        const QVariantMap m = v.toMap();
        QJsonObject o;
        o.insert(QStringLiteral("root"), m.value(QStringLiteral("root")).toString());
        o.insert(QStringLiteral("displayName"),
                 m.value(QStringLiteral("displayName")).toString());
        o.insert(QStringLiteral("lastOpenedAt"),
                 double(m.value(QStringLiteral("lastOpenedAt")).toLongLong()));
        arr.append(o);
    }
    AppSettings::instance()->setWorkspaceRecentJson(
            QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)));
}

QVariantList WorkspaceStore::recentWorkspaces() const
{
    return parseRecent();
}

void WorkspaceStore::addRecentWorkspace(const QString &root)
{
    if (root.isEmpty())
        return;
    // 冒烟 / 自检会打开临时目录或仓库里的 docs，别把它们塞进用户的最近工作区。
    if (QCoreApplication::arguments().contains(QStringLiteral("--smoke")))
        return;
    const QString absolute = normalizeRoot(root);
    QVariantList items = parseRecent();
    // 去重（Windows 路径不区分大小写），选中项移到最前。
    for (int i = items.size() - 1; i >= 0; --i) {
        const QString p = items.at(i).toMap().value(QStringLiteral("root")).toString();
        if (p.compare(absolute, Qt::CaseInsensitive) == 0) {
            if (!QFileInfo(absolute).exists())
                items.removeAt(i);
            else
                break;
        }
    }
    QVariantMap entry;
    entry.insert(QStringLiteral("root"), absolute);
    entry.insert(QStringLiteral("displayName"), QFileInfo(absolute).fileName());
    entry.insert(QStringLiteral("lastOpenedAt"), QDateTime::currentMSecsSinceEpoch());
    entry.insert(QStringLiteral("available"), true);

    QVariantList next;
    next.append(entry);
    for (const QVariant &v : std::as_const(items)) {
        const QString p = v.toMap().value(QStringLiteral("root")).toString();
        if (p.compare(absolute, Qt::CaseInsensitive) != 0)
            next.append(v);
    }
    while (next.size() > kRecentWorkspaceLimit) {
        const QString evicted =
                next.takeLast().toMap().value(QStringLiteral("root")).toString();
        if (!evicted.isEmpty())
            QFile::remove(snapshotPath(evicted));
    }
    writeRecent(next);
    AppSettings::instance()->setWorkspaceLastRoot(absolute);
    emit recentWorkspacesChanged();
}

void WorkspaceStore::removeRecent(const QString &root)
{
    QVariantList items = parseRecent();
    QVariantList next;
    for (const QVariant &v : std::as_const(items)) {
        if (v.toMap().value(QStringLiteral("root")).toString().compare(root, Qt::CaseInsensitive)
            != 0)
            next.append(v);
    }
    writeRecent(next);
    QFile::remove(snapshotPath(root));
    emit recentWorkspacesChanged();
}

bool WorkspaceStore::restoreLast() const
{
    if (!AppSettings::instance()->workspaceRestoreLast())
        return false;
    const QString root = AppSettings::instance()->workspaceLastRoot();
    if (root.isEmpty())
        return false;
    const QFileInfo fi(root);
    return fi.exists() && fi.isDir();
}

QString WorkspaceStore::lastRoot() const
{
    return AppSettings::instance()->workspaceLastRoot();
}

} // namespace LiteMark