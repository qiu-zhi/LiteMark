#pragma once

#include "md/MarkdownRenderer.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QThread>
#include <QUrl>
#include <QVector>
#include <atomic>
#include <functional>
#include <qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

namespace LiteMark {

class Document;

// 一次"另存为 / 导出"任务的数据快照。所有字段都在**主线程**填好：
// 主题、设置、正文都只能在主线程读，工作线程只碰这份值拷贝，不访问
// Document / AppSettings —— 所以任务跑着的时候文档继续编辑也不会串。
struct FileTaskRequest
{
    // 与 FileTaskRunner 的 kind 数值一致：0 另存为 / 1 PDF / 2 DOCX
    int kind = 0;
    QString path;
    QString text;
    // 保存时恢复原文件的换行风格；导出固定 "\n"。
    QString lineEnding = QStringLiteral("\n");
    QString title;
    QUrl baseUrl;
    RenderTheme theme;
    // 起跑时的文本版本号：完成时文档已经被改过就不清"未保存"标记。
    qint64 startRevision = 0;
    bool bom = false;
    // Android SAF：path 此时是本地临时 / 应用内工作副本，写完后整份拷到
    // copyToUrl（content://）。removeLocalAfterCopy 用于导出：临时文件拷完即删。
    QString copyToUrl;
    bool removeLocalAfterCopy = false;
    // PDF 导出子进程要重新注册导入字体（字体不进系统库，子进程里默认没有），
    // 否则主题字体回退成系统默认。只在主线程读 AppSettings 填好。
    QStringList fontFiles;
};

struct FileTaskResult
{
    int kind = 0;
    bool ok = false;
    bool canceled = false;
    QString path;
    QString error;
    qint64 startRevision = 0;
};

// 文件任务执行器：另存为 / 导出 PDF / 导出 DOCX 的编码、渲染、写盘全部
// 丢到专用线程，主线程只收进度并按需画弹窗，超大文件也不会把界面冻住。
// 同一时刻只跑一个任务（调用方用弹窗挡住其余入口）。
// 单例实例由 create() 交给 QML，构造函数必须是 private —— 否则 QML 会另外
// new 一个，弹窗绑的是空对象，"任务在跑"的信号永远到不了界面（同 AppSettings）。
class FileTaskRunner : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(bool canceling READ canceling NOTIFY cancelingChanged)
    // 弹窗文案：标题 / 输出文件名 / 当前阶段
    Q_PROPERTY(QString title READ title NOTIFY stateChanged)
    Q_PROPERTY(QString detail READ detail NOTIFY stateChanged)
    Q_PROPERTY(QString stage READ stage NOTIFY stateChanged)
    // < 0 = 算不出进度（不确定模式进度条）；0~1 = 真实进度
    Q_PROPERTY(qreal progress READ progress NOTIFY progressChanged)

public:
    ~FileTaskRunner() override;

    static FileTaskRunner *instance();
    static FileTaskRunner *create(QQmlEngine *qml, QJSEngine *js);

    // 启动时清掉上次异常退出（进程被杀 / 崩溃 / 断电）残留的导出临时目录。
    // 正常取消由 QTemporaryDir 析构删除，这里只兜底超过 24 小时的旧目录。
    static void cleanupStaleTempDirs();

    bool running() const { return m_running; }
    bool canceling() const { return m_canceling; }
    QString title() const { return m_title; }
    QString detail() const { return m_detail; }
    QString stage() const { return m_stage; }
    qreal progress() const { return m_progress; }

    // 由 Document 的 *Async 入口调用；跑着的时候直接忽略（弹窗已挡住入口）。
    void run(const FileTaskRequest &request, Document *doc);
    Q_INVOKABLE void cancel();

signals:
    void runningChanged();
    void cancelingChanged();
    void stateChanged();
    void progressChanged();
    // 另存为完成：Document 用它更新路径 / 监视 / 脏标记；QML 用它续上
    // "关闭前先保存"的挂起流程。取消时 ok=false、canceled=true。
    void saveAsFinished(bool ok, bool canceled, LiteMark::Document *doc,
                        const QString &path, qint64 startRevision, const QString &error);
    // 导出完成：QML 只拿来弹提示。kind: 1 PDF / 2 DOCX
    void exportFinished(int kind, bool ok, bool canceled, const QString &path,
                        const QString &error);

private:
    explicit FileTaskRunner(QObject *parent = nullptr);

    class Worker;
    friend class Worker;

    void start(const FileTaskRequest &request, Document *doc);
    void onWorkerProgress(qreal value, const QString &stage);
    void onWorkerDone(const FileTaskResult &result);

    Worker *m_worker = nullptr;
    QThread m_thread;
    QPointer<Document> m_doc;
    std::atomic_bool m_cancelled{false};
    bool m_running = false;
    bool m_canceling = false;
    int m_kind = 0;
    QString m_title;
    QString m_detail;
    QString m_stage;
    qreal m_progress = -1;
};

// 把整篇 Markdown 切成逐块排版的片段（目标：每块 ≤ softCap 字符）。
// 只切顶层空行：围栏代码块 / 表格 / setext 标题永远不会被拆散；
// 单个块超过 softCap*4 时在行边界硬切，围栏里切会补收尾 / 重开栅栏。
// 每块单独交给 md4c，语义与整篇解析一致（列表 / 引用在空行处断开只有段间距差异）。
QVector<QString> splitMarkdownForExport(const QString &text, int softCap = 1 << 20,
                                        int hardCap = 0);

// 与 splitMarkdownForExport 完全相同的分块规则，但逐块回调、不把整篇复制成一堆
// QString（500MB 文档能省下约 1GB 常驻内存）。onChunk 返回 false 时提前停止，
// 此时函数返回 false；完整遍历返回 true。回调里的字符串只在调用期间有效。
bool forEachMarkdownExportChunk(const QString &text, int softCap, int hardCap,
                                const std::function<bool(const QString &)> &onChunk);

// 隐藏命令行模式 `--pdf-export <job.json>`：由主进程用 QProcess 把自己再启动
// 一份来执行。PDF 的整篇排版 + 打印（QTextDocument::print）在 Qt 里是一整段
// 不可中断的同步调用，放在线程里点取消只能干等它跑完；放进子进程后，
// 取消 = kill，操作系统保证它立刻结束。任务产物只写临时目录，最后由父进程
// 原子拷回目标路径 —— 任何时刻取消都不会在用户目录留下半截文件。
int runPdfExportJob(const QString &jobPath);

// 隐藏命令行模式 `--docx-export <job.json>`：Word 导出同样放到子进程里执行，
// 支持进度回传与取消（kill），大文档分块排版 + 流式写入 zip。
int runDocxExportJob(const QString &jobPath);

} // namespace LiteMark

Q_DECLARE_METATYPE(LiteMark::FileTaskRequest)
Q_DECLARE_METATYPE(LiteMark::FileTaskResult)
