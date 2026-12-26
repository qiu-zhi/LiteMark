#include <QDateTime>
#include "DirectoryScanner.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMetaObject>
#include <QSet>

#include <cstdio>

namespace LiteMark {

namespace {

bool isMarkdownName(const QString &name)
{
    const QString suffix = QFileInfo(name).suffix().toLower();
    return suffix == QLatin1String("md") || suffix == QLatin1String("markdown")
            || suffix == QLatin1String("mdown") || suffix == QLatin1String("mkd")
            || suffix == QLatin1String("mdwn");
}

bool isExcluded(const QString &name, const QStringList &excludes)
{
    if (name.startsWith(QLatin1Char('.')))
        return true;
    for (const QString &e : excludes) {
        if (name.compare(e, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

QVector<ScanEntry> readOneLevel(const QString &dirPath, const ScanOptions &opt, QStringList *errors)
{
    QVector<ScanEntry> out;
    const QFileInfo dirInfo(dirPath);
    if (!dirInfo.exists() || !dirInfo.isDir()) {
        if (errors)
            errors->append(QStringLiteral("%1: not a directory").arg(dirPath));
        return out;
    }
    if (!dirInfo.isReadable()) {
        if (errors)
            errors->append(QStringLiteral("%1: no permission").arg(dirPath));
        return out;
    }

    QDir dir(dirPath);
    const QFileInfoList entries = dir.entryInfoList(
            QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::NoSort);

    QVector<QFileInfo> dirs;
    QVector<QFileInfo> files;
    for (const QFileInfo &fi : entries) {
        if (fi.isDir()) {
            // 符号链接 / junction / reparse point 一律跳过，防止目录循环。
            if (fi.isSymLink() || fi.isJunction())
                continue;
            if (fi.isHidden() || isExcluded(fi.fileName(), opt.excludes))
                continue;
            dirs.append(fi);
        } else {
            if (fi.isHidden())
                continue;
            if (isMarkdownName(fi.fileName()))
                files.append(fi);
        }
    }
    const auto byName = [](const QFileInfo &a, const QFileInfo &b) {
        return a.fileName().localeAwareCompare(b.fileName()) < 0;
    };
    std::sort(dirs.begin(), dirs.end(), byName);
    std::sort(files.begin(), files.end(), byName);

    const int total = int(dirs.size() + files.size());
    int emitted = 0;
    for (const QFileInfo &fi : std::as_const(dirs)) {
        if (emitted >= opt.maxEntriesPerDir)
            break;
        ScanEntry e;
        e.parentPath = QFileInfo(dirPath).absoluteFilePath();
        e.path = fi.absoluteFilePath();
        e.name = fi.fileName();
        e.isDir = true;
        e.mtime = fi.lastModified().toMSecsSinceEpoch();
        e.isMarkdown = false;
        out.append(e);
        ++emitted;
    }
    for (const QFileInfo &fi : std::as_const(files)) {
        if (emitted >= opt.maxEntriesPerDir)
            break;
        ScanEntry e;
        e.parentPath = QFileInfo(dirPath).absoluteFilePath();
        e.path = fi.absoluteFilePath();
        e.name = fi.fileName();
        e.isDir = false;
        e.mtime = fi.lastModified().toMSecsSinceEpoch();
        e.isMarkdown = true;
        out.append(e);
        ++emitted;
    }
    if (total > opt.maxEntriesPerDir && errors)
        errors->append(QStringLiteral("%1: entries truncated (%2 > %3)")
                               .arg(dirPath)
                               .arg(total)
                               .arg(opt.maxEntriesPerDir));
    return out;
}

} // namespace

class DirectoryScanner::Worker : public QObject
{
    Q_OBJECT

public:
    explicit Worker(DirectoryScanner *owner)
        : QObject(nullptr)
        , m_owner(owner)
    {
    }

public slots:
    void doScan(const LiteMark::ScanRequest &req)
    {
        QElapsedTimer total;
        total.start();
        QElapsedTimer first;
        qint64 firstBatchMs = -1;
        int totalNodes = 0;
        QStringList errors;
        int status = ScanResult::Finished;

        const ScanOptions opt = req.options;
        const bool loadChildren = req.mode == ScanRequest::LoadChildren;
        QString currentPath = loadChildren
                ? (req.targetPath.isEmpty() ? req.rootPath : req.targetPath)
                : req.rootPath;

        auto emitBatch = [&](const QVector<ScanEntry> &entries) {
            ScanBatch batch;
            batch.generation = req.generation;
            batch.entries = entries;
            batch.scannedCount = totalNodes;
            batch.currentPath = currentPath;
            emit batchReady(batch);
            if (firstBatchMs < 0)
                firstBatchMs = first.elapsed();
        };

        auto isCancelled = [&](const LiteMark::ScanRequest &request) {
            return m_owner->m_cancelled.load(std::memory_order_relaxed)
                    || request.generation
                            != m_owner->m_activeGeneration.load(std::memory_order_relaxed);
        };

        auto scanOne = [&](const QString &path) -> bool {
            if (isCancelled(req)) {
                status = ScanResult::Cancelled;
                return false;
            }
            const QVector<ScanEntry> entries = readOneLevel(path, opt, &errors);
            if (!entries.isEmpty()) {
                constexpr int chunk = 300;
                for (int i = 0; i < entries.size(); i += chunk) {
                    if (isCancelled(req)) {
                        status = ScanResult::Cancelled;
                        return false;
                    }
                    emitBatch(entries.mid(i, chunk));
                    totalNodes += qMin(chunk, entries.size() - i);
                    emit progressed(req.generation, totalNodes, path);
                }
            }
            return true;
        };

        first.start();
        if (loadChildren) {
            scanOne(currentPath);
        } else {
            // BFS：显式全量扫描才走这里，强制可取消并受节点 / 深度预算约束。
            struct Item { QString path; int depth; };
            QVector<Item> queue;
            queue.append({ req.rootPath, 0 });
            int head = 0;
            while (head < queue.size()) {
                if (isCancelled(req)) {
                    status = ScanResult::Cancelled;
                    break;
                }
                const Item item = queue.at(head++);
                currentPath = item.path;
                const QVector<ScanEntry> entries = readOneLevel(item.path, opt, &errors);
                constexpr int chunk = 300;
                for (int i = 0; i < entries.size(); i += chunk) {
                    if (isCancelled(req)) {
                        status = ScanResult::Cancelled;
                        break;
                    }
                    emitBatch(entries.mid(i, chunk));
                    totalNodes += qMin(chunk, entries.size() - i);
                    emit progressed(req.generation, totalNodes, item.path);
                    if (totalNodes >= opt.maxNodes) {
                        status = ScanResult::LimitReached;
                        break;
                    }
                }
                if (status != ScanResult::Finished)
                    break;
                if (item.depth + 1 > opt.maxDepth) {
                    status = ScanResult::LimitReached;
                    continue;
                }
                for (const ScanEntry &e : entries) {
                    if (e.isDir)
                        queue.append({ e.path, item.depth + 1 });
                }
                if (totalNodes >= opt.maxNodes) {
                    status = ScanResult::LimitReached;
                    break;
                }
            }
        }

        ScanResult result;
        result.generation = req.generation;
        result.rootPath = req.rootPath;
        result.targetPath = req.targetPath;
        result.status = status;
        result.totalNodes = totalNodes;
        result.errors = errors;
        result.firstBatchMs = firstBatchMs < 0 ? 0 : firstBatchMs;
        result.totalMs = total.elapsed();
        emit scanFinished(result);

        std::fprintf(stderr,
                     "tree: root=%s firstBatchMs=%lld totalMs=%lld nodes=%d mode=%s "
                     "cancelled=%d errors=%d target=%s\n",
                     qPrintable(req.rootPath), static_cast<long long>(result.firstBatchMs),
                     static_cast<long long>(result.totalMs), totalNodes,
                     loadChildren ? "children" : "full", status == ScanResult::Cancelled ? 1 : 0,
                     int(errors.size()), qPrintable(req.targetPath));
    }

signals:
    void batchReady(const LiteMark::ScanBatch &batch);
    void scanFinished(const LiteMark::ScanResult &result);
    void progressed(qint64 generation, int scanned, const QString &currentPath);

private:
    DirectoryScanner *m_owner = nullptr;
};

DirectoryScanner::DirectoryScanner(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<LiteMark::ScanRequest>("LiteMark::ScanRequest");
    qRegisterMetaType<LiteMark::ScanBatch>("LiteMark::ScanBatch");
    qRegisterMetaType<LiteMark::ScanResult>("LiteMark::ScanResult");

    m_worker = new Worker(this);
    m_worker->moveToThread(&m_thread);
    m_thread.setObjectName(QStringLiteral("DirectoryScanner"));
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &Worker::batchReady, this, &DirectoryScanner::batchReady,
            Qt::QueuedConnection);
    connect(m_worker, &Worker::scanFinished, this, &DirectoryScanner::scanFinished,
            Qt::QueuedConnection);
    connect(m_worker, &Worker::progressed, this, &DirectoryScanner::progressed,
            Qt::QueuedConnection);
    m_thread.start(QThread::LowPriority);
}

DirectoryScanner::~DirectoryScanner()
{
    cancel();
    m_thread.quit();
    if (!m_thread.wait(5000)) {
        // 仍在跑时不能直接析构 QThread（Qt 会 abort）；兜底强制终止并等待。
        m_thread.requestInterruption();
        m_thread.terminate();
        m_thread.wait();
    }
}

void DirectoryScanner::startScan(const ScanRequest &request)
{
    m_cancelled.store(false, std::memory_order_relaxed);
    // 代次写在入队时：即使旧请求还排在队列里，worker 启动时也能发现
    // 自己已经过期并立刻退出，不会把旧结果写进新工作区。
    m_activeGeneration.store(request.generation, std::memory_order_relaxed);
    QMetaObject::invokeMethod(m_worker, "doScan", Qt::QueuedConnection,
                              Q_ARG(LiteMark::ScanRequest, request));
}

void DirectoryScanner::cancel()
{
    m_cancelled.store(true, std::memory_order_relaxed);
}

} // namespace LiteMark

#include "DirectoryScanner.moc"