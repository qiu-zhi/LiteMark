#include "DocumentModel.h"

#include "FileUtils.h"
#include "app/I18n.h"
#include "RecentFilesModel.h"

#include <QFileInfo>
#include <QJSEngine>
#include <QQmlEngine>

namespace LiteMark {

namespace {
DocumentModel *g_docs = nullptr;
}

DocumentModel *DocumentModel::instance()
{
    if (!g_docs)
        g_docs = new DocumentModel;
    return g_docs;
}

DocumentModel *DocumentModel::create(QQmlEngine *, QJSEngine *)
{
    auto *m = instance();
    QQmlEngine::setObjectOwnership(m, QQmlEngine::CppOwnership);
    return m;
}

DocumentModel::DocumentModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int DocumentModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_docs.size());
}

QVariant DocumentModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_docs.size())
        return {};
    Document *doc = m_docs.at(index.row());
    switch (role) {
    case DocumentRole:
        return QVariant::fromValue(static_cast<QObject *>(doc));
    case TitleRole:
        return doc->title();
    case ModifiedRole:
        return doc->modified();
    case FilePathRole:
        return doc->filePath();
    default:
        return {};
    }
}

QHash<int, QByteArray> DocumentModel::roleNames() const
{
    return {
        { DocumentRole, "document" },
        { TitleRole, "title" },
        { ModifiedRole, "modified" },
        { FilePathRole, "filePath" },
    };
}

void DocumentModel::setCurrentIndex(int index)
{
    if (m_docs.isEmpty()) {
        index = -1;
    } else {
        index = qBound(0, index, int(m_docs.size()) - 1);
    }
    if (m_currentIndex == index)
        return;
    m_currentIndex = index;
    emit currentIndexChanged();
}

Document *DocumentModel::currentDocument() const
{
    if (m_currentIndex < 0 || m_currentIndex >= m_docs.size())
        return nullptr;
    return m_docs.at(m_currentIndex);
}

void DocumentModel::refreshRow(int row)
{
    if (row < 0 || row >= m_docs.size())
        return;
    const QModelIndex idx = index(row, 0);
    emit dataChanged(idx, idx, { TitleRole, ModifiedRole, FilePathRole });
}

Document *DocumentModel::openPath(const QString &path)
{
    if (path.isEmpty())
        return nullptr;
    const QFileInfo fi(path);
    const QString canonical = fi.canonicalFilePath();
    const QString absolute = canonical.isEmpty() ? fi.absoluteFilePath() : canonical;

    for (int i = 0; i < m_docs.size(); ++i) {
        Document *doc = m_docs.at(i);
        if (!doc->filePath().isEmpty()
            && samePath(QFileInfo(doc->filePath()).absoluteFilePath(), absolute)) {
            setCurrentIndex(i);
            return doc;
        }
    }

    if (!fi.exists() || fi.isDir()) {
        emit openFailed(absolute, I18n::translate(QStringLiteral("文件不存在")));
        return nullptr;
    }

    auto *doc = new Document(this);
    QString error;
    if (!doc->load(absolute, &error)) {
        emit openFailed(absolute, error);
        doc->deleteLater();
        return nullptr;
    }

    connect(doc, &Document::modifiedChanged, this, [this, doc] {
        refreshRow(indexOf(doc));
    });
    connect(doc, &Document::filePathChanged, this, [this, doc] {
        refreshRow(indexOf(doc));
    });

    const int row = int(m_docs.size());
    beginInsertRows(QModelIndex(), row, row);
    m_docs.append(doc);
    endInsertRows();
    emit countChanged();
    setCurrentIndex(row);
    RecentFilesModel::instance()->add(absolute);
    return doc;
}

Document *DocumentModel::newDocument()
{
    auto *doc = new Document(this);
    connect(doc, &Document::modifiedChanged, this, [this, doc] {
        refreshRow(indexOf(doc));
    });
    connect(doc, &Document::filePathChanged, this, [this, doc] {
        refreshRow(indexOf(doc));
        if (!doc->filePath().isEmpty())
            RecentFilesModel::instance()->add(doc->filePath());
    });

    const int row = int(m_docs.size());
    beginInsertRows(QModelIndex(), row, row);
    m_docs.append(doc);
    endInsertRows();
    emit countChanged();
    setCurrentIndex(row);
    return doc;
}

Document *DocumentModel::documentAt(int row) const
{
    if (row < 0 || row >= m_docs.size())
        return nullptr;
    return m_docs.at(row);
}

int DocumentModel::indexOf(Document *doc) const
{
    return int(m_docs.indexOf(doc));
}

void DocumentModel::closeAt(int row)
{
    if (row < 0 || row >= m_docs.size())
        return;
    const int oldCurrent = m_currentIndex;
    Document *doc = m_docs.at(row);
    beginRemoveRows(QModelIndex(), row, row);
    m_docs.removeAt(row);
    endRemoveRows();
    doc->deleteLater();
    emit countChanged();

    if (m_docs.isEmpty()) {
        m_currentIndex = -1;
        emit currentIndexChanged();
    } else if (row < oldCurrent) {
        m_currentIndex = oldCurrent - 1;
        emit currentIndexChanged();
    } else if (row == oldCurrent) {
        m_currentIndex = qMin(row, int(m_docs.size()) - 1);
        emit currentIndexChanged();
    }
}

void DocumentModel::closeAll()
{
    if (m_docs.isEmpty())
        return;
    beginResetModel();
    const auto docs = m_docs;
    m_docs.clear();
    endResetModel();
    for (Document *doc : docs)
        doc->deleteLater();
    m_currentIndex = -1;
    emit currentIndexChanged();
    emit countChanged();
}

} // namespace LiteMark
