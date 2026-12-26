#pragma once

#include "Document.h"

#include <QAbstractListModel>
#include <QVector>
#include <qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

namespace LiteMark {

// 打开的文档集合（标签页）。currentIndex 由 QML 标签栏驱动。
class DocumentModel : public QAbstractListModel
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Documents)
    QML_SINGLETON

    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY currentIndexChanged)
    Q_PROPERTY(Document *currentDocument READ currentDocument NOTIFY currentIndexChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        DocumentRole = Qt::UserRole + 1,
        TitleRole,
        ModifiedRole,
        FilePathRole,
    };
    Q_ENUM(Roles)

    static DocumentModel *instance();
    static DocumentModel *create(QQmlEngine *qml, QJSEngine *js);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int currentIndex() const { return m_currentIndex; }
    void setCurrentIndex(int index);
    Document *currentDocument() const;
    int count() const { return int(m_docs.size()); }

    Q_INVOKABLE Document *openPath(const QString &path);
    Q_INVOKABLE Document *newDocument();
    Q_INVOKABLE Document *documentAt(int row) const;
    Q_INVOKABLE int indexOf(Document *doc) const;
    Q_INVOKABLE void closeAt(int row);
    Q_INVOKABLE void closeAll();

signals:
    void currentIndexChanged();
    void countChanged();
    void openFailed(const QString &path, const QString &reason);

private:
    explicit DocumentModel(QObject *parent = nullptr);
    void refreshRow(int row);

    QVector<Document *> m_docs;
    int m_currentIndex = -1;
};

} // namespace LiteMark
