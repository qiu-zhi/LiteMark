#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QVector>
#include <atomic>
#include <qqmlintegration.h>

namespace LiteMark {

struct ScanOptions
{
    int maxDepth = 32;
    int maxNodes = 200000;
    int maxEntriesPerDir = 50000;
    int timeoutMs = 5000;
    bool followSymlinks = false;
    QStringList excludes;
};

struct ScanRequest
{
    enum Mode {
        LoadChildren = 0,
        FullScan = 1,
    };
    quint64 generation = 0;
    QString rootPath;
    QString targetPath;
    int mode = LoadChildren;
    ScanOptions options;
};

struct ScanEntry
{
    QString parentPath;
    QString path;
    QString name;
    bool isDir = false;
    qint64 mtime = 0;
    bool isMarkdown = false;
};

struct ScanBatch
{
    quint64 generation = 0;
    QVector<ScanEntry> entries;
    int scannedCount = 0;
    QString currentPath;
};

struct ScanResult
{
    enum Status {
        Finished = 0,
        Cancelled = 1,
        LimitReached = 2,
        Failed = 3,
    };
    quint64 generation = 0;
    QString rootPath;
    QString targetPath;
    int status = Finished;
    int totalNodes = 0;
    QStringList errors;
    qint64 firstBatchMs = 0;
    qint64 totalMs = 0;
};

// 后台目录扫描器：专用线程 + 单线程顺序枚举，所有结果通过值信号回主线程。
// LoadChildren 只读目标目录一层（懒加载主路径）；FullScan 为显式全量扫描预留。
class DirectoryScanner : public QObject
{
    Q_OBJECT

public:
    explicit DirectoryScanner(QObject *parent = nullptr);
    ~DirectoryScanner() override;

    void startScan(const ScanRequest &request);
    void cancel();

signals:
    void batchReady(const LiteMark::ScanBatch &batch);
    void scanFinished(const LiteMark::ScanResult &result);
    void progressed(qint64 generation, int scanned, const QString &currentPath);

private:
    class Worker;

    Worker *m_worker = nullptr;
    QThread m_thread;
    std::atomic_bool m_cancelled{false};
    std::atomic<quint64> m_activeGeneration{0};
};

} // namespace LiteMark

Q_DECLARE_METATYPE(LiteMark::ScanRequest)
Q_DECLARE_METATYPE(LiteMark::ScanBatch)
Q_DECLARE_METATYPE(LiteMark::ScanResult)