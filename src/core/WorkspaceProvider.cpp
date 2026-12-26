#include "WorkspaceProvider.h"

namespace LiteMark {

DirectoryWorkspaceProvider::DirectoryWorkspaceProvider(QObject *parent)
    : WorkspaceProvider(parent)
{
    connect(&m_scanner, &DirectoryScanner::batchReady,
            this, &WorkspaceProvider::batchReady);
    connect(&m_scanner, &DirectoryScanner::scanFinished,
            this, &WorkspaceProvider::scanFinished);
    connect(&m_scanner, &DirectoryScanner::progressed,
            this, &WorkspaceProvider::progressed);
}

void DirectoryWorkspaceProvider::startScan(const ScanRequest &request)
{
    m_scanner.startScan(request);
}

void DirectoryWorkspaceProvider::cancel()
{
    m_scanner.cancel();
}

std::unique_ptr<WorkspaceProvider> createWorkspaceProvider(QObject *parent)
{
    return std::make_unique<DirectoryWorkspaceProvider>(parent);
}

} // namespace LiteMark