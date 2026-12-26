#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

namespace LiteMark {

struct WorkspaceSnapshot
{
    int version = 1;
    QString root;
    QStringList expandedPaths;
    QString selectedPath;
    int scrollTop = 0;
    qint64 savedAt = 0;
    qint64 rootMtime = 0;
};

class WorkspaceStore : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(QVariantList recentWorkspaces READ recentWorkspaces NOTIFY recentWorkspacesChanged)

public:
    static WorkspaceStore *instance();
    static WorkspaceStore *create(QQmlEngine *qml, QJSEngine *js);

    QVariantList recentWorkspaces() const;

    WorkspaceSnapshot loadSnapshot(const QString &root) const;
    bool saveSnapshot(const QString &root, const WorkspaceSnapshot &snap);
    Q_INVOKABLE void addRecentWorkspace(const QString &root);
    Q_INVOKABLE void removeRecent(const QString &root);
    Q_INVOKABLE bool restoreLast() const;
    Q_INVOKABLE QString lastRoot() const;

signals:
    void recentWorkspacesChanged();

private:
    explicit WorkspaceStore(QObject *parent = nullptr);
    QString snapshotPath(const QString &root) const;
    QVariantList parseRecent() const;
    void writeRecent(const QVariantList &items);

    static WorkspaceStore *g_store;
};

} // namespace LiteMark