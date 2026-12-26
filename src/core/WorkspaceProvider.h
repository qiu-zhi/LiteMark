#pragma once

#include "DirectoryScanner.h"

#include <QObject>
#include <memory>

namespace LiteMark {

// 工作区文件系统抽象：目录树模型只依赖这个接口，不直接依赖 QFileInfo /
// QFileSystemWatcher。桌面实现包住现有的 DirectoryScanner，Android 侧以后用
// SAF（DocumentsContract / ContentResolver）实现同一组信号。
class WorkspaceProvider : public QObject
{
    Q_OBJECT

public:
    explicit WorkspaceProvider(QObject *parent = nullptr)
        : QObject(parent)
    {
    }
    ~WorkspaceProvider() override = default;

    virtual void startScan(const ScanRequest &request) = 0;
    virtual void cancel() = 0;

signals:
    void batchReady(const LiteMark::ScanBatch &batch);
    void scanFinished(const LiteMark::ScanResult &result);
    void progressed(qint64 generation, int scanned, const QString &currentPath);
};

// 桌面实现：真实文件路径 + 现有后台扫描器。
class DirectoryWorkspaceProvider : public WorkspaceProvider
{
    Q_OBJECT

public:
    explicit DirectoryWorkspaceProvider(QObject *parent = nullptr);

    void startScan(const ScanRequest &request) override;
    void cancel() override;

private:
    DirectoryScanner m_scanner;
};

std::unique_ptr<WorkspaceProvider> createWorkspaceProvider(QObject *parent = nullptr);

} // namespace LiteMark