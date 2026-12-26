#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>
#include <optional>

class QGuiApplication;

namespace LiteMark::Dev {

// 冒烟（--smoke）：按 LITEMARK_* 环境变量安装场景钩子。保留在独立文件里，
// 不污染主程序的入口与界面启动路径。
void installSmokeHooks(QGuiApplication &app, QObject *root, const QStringList &paths,
                       const std::function<void(const QString &)> &openPath,
                       const QString &smokeOut);

int runSelfTest();
int runLineProbe(QGuiApplication &app, const QStringList &paths, const QString &smokeOut);
int runDualProbe(QGuiApplication &app, const QStringList &paths, const QString &smokeOut);

// 按环境变量选择的数据层 / 任务自检；未命中任何开关返回 std::nullopt。
std::optional<int> runEnvDataSelfTests();

int runImportedFontTest();
int runUpdateTest();
int runMermaidTest();
int runMermaidPerfTest();
int runRaceTest(const QString &path);
int runDualBench(const QString &path);
int runEditSelfTest(const QString &path);
int runEditRepro(const QString &path, int line);
int runEditFuzz();
int runContextMenuTest();
int runCsdnSyntaxTest();
int runTableSyntaxTest();
int runCopyGateTest();
int runBgHistoryTest();
int runTreeLazyTest();
int runTreeBigTest();
int runWorkspaceSearchTest();
int runTreeCancelTest();
int runTreeWatchTest();
int runWorkspaceRestoreTest();
int runFileTaskSelfTest();
int runPdfBench(const QString &path);
int runPdfChunkSelfTest();
void runPerfLoad(QObject *root, const QString &path, qint64 processStartMs);

} // namespace LiteMark::Dev
