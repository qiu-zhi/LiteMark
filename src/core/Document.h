#pragma once

#include <QObject>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QElapsedTimer>
#include <QUrl>
#include <qqmlintegration.h>

namespace LiteMark {

struct DecodedText;

// 一个打开的文档。文本真相在 C++，QML 的 TextArea 只是视图。
class Document : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString filePath READ filePath NOTIFY filePathChanged)
    // SAF 关联目标（content://）：非空表示该本地工作副本保存时还需写回此 URI。
    Q_PROPERTY(QString saveTargetUri READ saveTargetUri NOTIFY saveTargetUriChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY filePathChanged)
    Q_PROPERTY(QString folderPath READ folderPath NOTIFY filePathChanged)
    Q_PROPERTY(QString title READ title NOTIFY filePathChanged)
    Q_PROPERTY(QUrl baseUrl READ baseUrl NOTIFY filePathChanged)
    Q_PROPERTY(QString text READ text WRITE setText NOTIFY textChanged)
    // 文本版本号：每次正文真的变了（load / setText）就 +1。
    // 编辑面板靠它判断"文档和行模型是不是已经同步过"，不用拿两份全文去比 ——
    // 500MB 的文档比一次要 400ms，而且打开文件时会被比两次。
    Q_PROPERTY(qint64 textRevision READ textRevision NOTIFY textChanged)
    Q_PROPERTY(bool modified READ modified WRITE setModified NOTIFY modifiedChanged)
    // 磁盘上的文件被外部改过、还等着用户确认（重新加载 / 保留当前内容）。
    // 这段时间里自动保存必须停手：内存里装的还是旧正文，一落盘就把别人
    // 刚写进去的内容盖掉了，再点「重新加载」读回来的反而是自己写回去的旧内容。
    Q_PROPERTY(bool externalChangePending READ externalChangePending
               NOTIFY externalChangePendingChanged)
    Q_PROPERTY(bool untitled READ untitled NOTIFY filePathChanged)
    Q_PROPERTY(QString encoding READ encoding NOTIFY encodingChanged)
    Q_PROPERTY(int charCount READ charCount NOTIFY textChanged)
    Q_PROPERTY(int wordCount READ wordCount NOTIFY wordCountChanged)
    // 大文件模式：超过 LargeChars 后预览不再实时渲染、编辑器也不再挂语法高亮，
    // 否则打开/输入都会被几秒到几十秒的全量排版拖住。
    Q_PROPERTY(bool large READ isLarge NOTIFY textChanged)
    // 最近一次 load() 的耗时（毫秒）：读盘 + 解码 + 换行归一化。
    // 大文件打开慢时，用它和模型的 lastParseMs 把两段分开看。
    Q_PROPERTY(qint64 lastLoadMs READ lastLoadMs NOTIFY lastLoadMsChanged)
    // load() 结束的时刻（epoch 毫秒）：性能测试用它把"读完了"钉在时间轴上
    Q_PROPERTY(qint64 lastLoadAtMs READ lastLoadAtMs NOTIFY lastLoadMsChanged)

public:
    // 30 万字符（约 1MB 上下的中文文档）是实时预览开始明显拖慢输入的门槛。
    static constexpr int LargeChars = 300000;

    explicit Document(QObject *parent = nullptr);

    QString filePath() const { return m_filePath; }
    QString saveTargetUri() const { return m_saveTargetUri; }
    // 绑定/更新 SAF 目标（仅接受 content:// 或空串清除）；用于导入绑定及自检。
    void setSaveTargetUri(const QString &uri);
    QString fileName() const;
    QString folderPath() const;
    QString title() const;
    QUrl baseUrl() const;
    QString text() const { return m_text; }
    void setText(const QString &v);
    qint64 textRevision() const { return m_textRevision; }
    bool modified() const { return m_modified; }
    bool externalChangePending() const { return m_extPending; }
    // QML 会直接调用 doc.setModified(false)，因此必须是可调用方法。
    Q_INVOKABLE void setModified(bool v);
    // 用户选了「保留当前内容」（或关掉了提示框）：只是把"待确认"标记放掉，
    // 不碰正文。之后再被外部改动还会重新弹提示。
    Q_INVOKABLE void dismissExternalChange();
    bool untitled() const { return m_filePath.isEmpty(); }
    QString encoding() const { return m_encoding; }
    int charCount() const { return int(m_text.size()); }
    bool isLarge() const { return m_text.size() >= LargeChars; }
    int wordCount() const;

    bool load(const QString &path, QString *error = nullptr);
    // 重新读盘：外部改过文件、用户确认"重新加载"时用。
    // 不会覆盖未保存的修改 —— 调用方（QML）负责先问用户。
    Q_INVOKABLE bool reload();
    Q_INVOKABLE bool save();
    // 同步版本保留给自检和"保存后才能继续"的内部流程；
    // 界面上的另存 / 导出走下面的 *Async 版本 —— 重活在工作线程里做，
    // 超大文件不会冻住主界面。
    Q_INVOKABLE bool saveAs(const QUrl &url);
    Q_INVOKABLE bool exportPdf(const QUrl &url);
    // 仅保留给自检做 HTML 文案校验，界面不再提供 HTML 导出。
    bool exportHtml(const QUrl &url);
    Q_INVOKABLE bool exportDocx(const QUrl &url);
    Q_INVOKABLE void saveAsAsync(const QUrl &url);
    Q_INVOKABLE void exportPdfAsync(const QUrl &url);
    Q_INVOKABLE void exportDocxAsync(const QUrl &url);

    Q_INVOKABLE QString displayPath() const;

signals:
    void filePathChanged();
    void saveTargetUriChanged();
    void textChanged();
    void modifiedChanged();
    void externalChangePendingChanged();
    void encodingChanged();
    void wordCountChanged();
    void saved();
    void saveFailed(const QString &message);
    void lastLoadMsChanged();
    // 磁盘上的文件被外部程序改过了（编辑器自己保存不会触发）。
    // QML 拿到后弹「文件已在磁盘上更改，重新加载？」；确认了才 reload()。
    void externallyChanged();

public:
    qint64 lastLoadMs() const { return m_lastLoadMs; }
    qint64 lastLoadAtMs() const { return m_lastLoadAtMs; }

private:
    bool writeTo(const QString &path, QString *error);
    void applyDecodedText(const DecodedText &decoded);
    void setFilePathInternal(const QString &path);
    // FileTaskRunner 的另存为完成回调：成功才更新路径 / 监视 / 脏标记。
    void handleSaveAsFinished(bool ok, bool canceled, Document *doc, const QString &path,
                              qint64 startRevision, const QString &error);
    // 外部改动监视：QFileSystemWatcher 只报"变了"，去抖后再比对 mtime/size。
    // 自己保存时先记下新的 mtime，避免把自己的写入当成外部改动。
    void watchCurrentFile();
    void handleFileChanged(const QString &path);
    void handleDirectoryChanged(const QString &dir);
    void noteOwnWrite();
    void setExtPending(bool v);
    void invalidateWordCount();
    // 分片统计：每次只扫一小段，剩下的交给定时器，避免 500MB 文档一口气
    // 卡住 GUI 400ms（状态栏的 wordCount 绑定是在首帧之前求值的）。
    void stepWordCount();
    void resetWordCountScan();
    int computeWordCount() const;

    QString m_filePath;
    // SAF content:// 持久目标 URI；空表示普通本地文件。保存时先写 m_filePath
    // 本地副本，再写回该 URI；写回失败不清 modified，保证不丢稿。
    QString m_saveTargetUri;
    // 异步另存为进行中的目标 URI（SaveAs 完成回调参数里只有本地 path）。
    QString m_pendingSaveAsTargetUrl;
    QString m_text;
    qint64 m_textRevision = 0;
    bool m_modified = false;
    bool m_suppressDirty = false;
    // 字数统计是 O(n)，不能每敲一个字就全量扫一遍：文本变化后延迟合并计算。
    // 大文件还进一步**分片**扫（每次 64K 字符），否则一次扫完会把首帧卡住。
    QTimer m_wordCountTimer;
    mutable int m_wordCount = 0;
    mutable bool m_wordCountDirty = true;
    // 分片扫描的游标与中间结果
    int m_wcPos = 0;
    int m_wcWords = 0;
    bool m_wcInWord = false;
    bool m_wcScanning = false;
    QString m_encoding = QStringLiteral("UTF-8");
    // 原文件的换行风格：QML TextArea 会把 CRLF 归一化为 LF，保存时按此恢复。
    QString m_lineEnding = QStringLiteral("\n");
    bool m_bom = false;
    qint64 m_lastLoadMs = 0;
    qint64 m_lastLoadAtMs = 0;
    // 外部改动监视。watchFile 只在"知道文件路径"时挂上；去抖定时器合并
    // 编辑器保存 / 别的程序一次写多下的连续通知。
    QFileSystemWatcher m_watcher;
    QTimer m_extChangeTimer;
    // 最近一次"我们知道"的磁盘状态（自己的保存 / 加载之后记下），用来区分
    // 自己的写入和外部改动。
    qint64 m_knownMtimeMs = 0;
    qint64 m_knownSize = -1;
    // 已弹过提示、用户还没确认（避免去抖后连续弹好几次）
    bool m_extPending = false;
};

} // namespace LiteMark
