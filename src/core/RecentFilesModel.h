#pragma once

#include <QAbstractListModel>
#include <QStringList>
#include <qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

namespace LiteMark {

// 最近打开的文件（已去重、按最近使用排序），持久化在 settings.ini。
class RecentFilesModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        PathRole = Qt::UserRole + 1,
        TitleRole,
        FolderRole,
        ExistsRole,
    };
    Q_ENUM(Roles)

    static RecentFilesModel *instance();
    static RecentFilesModel *create(QQmlEngine *qml, QJSEngine *js);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int count() const { return m_paths.size(); }

    Q_INVOKABLE void add(const QString &path);
    Q_INVOKABLE void removeAt(int row);
    Q_INVOKABLE void clear();

signals:
    void countChanged();

private:
    explicit RecentFilesModel(QObject *parent = nullptr);
    void load();
    void save();
    void applyList(const QStringList &paths);

    QStringList m_paths;
};

} // namespace LiteMark
