#pragma once

#include <QColor>
#include <QHash>
#include <QObject>
#include <QSettings>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

namespace LiteMark {

// 轻墨的用户设置。持久化到 AppData/settings.ini。
// 注意：单例实例由 create() 交给 QML，构造函数必须是 private——
// 否则 QML 可能另外 new 一个，出现"写到一个对象、读的却是另一个"。
class AppSettings : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    // ---- 外观 ----

    Q_PROPERTY(QString accent READ accent WRITE setAccent NOTIFY accentChanged)
    Q_PROPERTY(QString uiFont READ uiFont CONSTANT)
    // 调试用：滚动条 HUD（LITEMARK_SCROLL_HUD=1 启动即开，Ctrl+Shift+F12 可切换）。
    // 不落盘，纯会话开关。
    Q_PROPERTY(bool scrollHud READ scrollHud WRITE setScrollHud NOTIFY scrollHudChanged)

    // ---- 字体 ----
    // 正文统一字体（编辑 + 预览共用）。空字符串 = 系统默认：
    // 编辑栏退回等宽字体、预览退回界面字体，保持老版本的观感。
    Q_PROPERTY(QString textFontFamily READ textFontFamily WRITE setTextFontFamily
               NOTIFY textFontChanged)
    // 从文件导入的字体（绝对路径），启动时重新注册，重启后仍然可用
    Q_PROPERTY(QStringList importedFonts READ importedFonts NOTIFY importedFontsChanged)

    // ---- 编辑器 ----
    Q_PROPERTY(QString editorFont READ editorFont NOTIFY textFontChanged)
    Q_PROPERTY(int editorFontPixelSize READ editorFontPixelSize WRITE setEditorFontPixelSize
               NOTIFY editorFontChanged)
    Q_PROPERTY(bool editorWrap READ editorWrap WRITE setEditorWrap NOTIFY editorWrapChanged)
    // 行号槽 / 行间分隔线：都属于"看得清但别吵"的显示项
    Q_PROPERTY(bool editorLineNumbers READ editorLineNumbers WRITE setEditorLineNumbers
               NOTIFY editorLineNumbersChanged)
    // 双栏滚动联动：开 = 两侧按小数行号互推；关 = 两侧各自独立滚动（默认关）。
    Q_PROPERTY(bool syncScroll READ syncScroll WRITE setSyncScroll NOTIFY syncScrollChanged)
    // 整个主页面的背景色：空字符串表示固定的默认浅色；否则是 "#RRGGBB"。
    // **不分编辑区 / 预览区**（用户 2026-12-02 定的："背景颜色是统一改的，
    // 不分区，直接针对整个主页面"）。文字 / 行线 / 代码底一并跟着反转。
    Q_PROPERTY(QString pageBg READ pageBg WRITE setPageBg NOTIFY pageBgChanged)
    // 底色偏暗？文字色据此自动反转，不用再让用户单独配一遍。
    Q_PROPERTY(bool pageBgDark READ pageBgDark NOTIFY pageBgChanged)

    // ---- 背景层（三段式：背景 / 遮罩 / 文字）----
    // 背景只提供纹理与氛围（纯色 / 图片 / 动图 / 粒子）。
    // **贴图背景的文字对比由遮罩层决定；纯色底的文字极性由底色明暗决定。**
    // bgKind: ""（无，默认浅色）| "color" | "image" | "gif" | "particles"
    // "video" 为旧配置兼容值，当前没有 UI 入口。
    Q_PROPERTY(QString bgKind READ bgKind WRITE setBgKind NOTIFY bgKindChanged)
    // 粒子背景的具体效果：constellation / meteorDust / starfield / seasonRain
    Q_PROPERTY(QString bgParticle READ bgParticle WRITE setBgParticle NOTIFY bgParticleChanged)
    // 背景资源路径（image/gif 用；绝对路径或 file:// URL）
    Q_PROPERTY(QString bgSource READ bgSource WRITE setBgSource NOTIFY bgSourceChanged)
    // 按背景类型记住最近一次使用的资源：切回图片时直接复用，不再强制弹文件选择。
    Q_PROPERTY(QString bgImageSource READ bgImageSource WRITE setBgImageSource
               NOTIFY bgImageSourceChanged)
    // 历史视频资源字段：当前无视频渲染入口，保留用于旧配置迁移
    Q_PROPERTY(QString bgVideoSource READ bgVideoSource WRITE setBgVideoSource
               NOTIFY bgVideoSourceChanged)
    // 背景图片历史（最近使用倒序的 file:// URL），供设置面板缩略条快速切换。
    Q_PROPERTY(QStringList bgHistory READ bgHistory NOTIFY bgHistoryChanged)
    // 遮罩明暗："light" 浅色遮罩 / "dark" 或空 = 深色遮罩（默认，浅色文字）
    Q_PROPERTY(QString bgMask READ bgMask WRITE setBgMask NOTIFY bgMaskChanged)
    // 遮罩不透明度 0~100（0 = 完全透出底图，100 = 完全盖住）。默认 88，兼顾可读性与氛围。
    Q_PROPERTY(int bgMaskOpacity READ bgMaskOpacity WRITE setBgMaskOpacity NOTIFY bgMaskOpacityChanged)
    // 内容区（正文版心）额外的不透明度 0~100：底图花哨时把正文区再压一层，保证可读。
    Q_PROPERTY(int bgContentOpacity READ bgContentOpacity WRITE setBgContentOpacity
               NOTIFY bgContentOpacityChanged)
    // 文字对比（真正的极性）：贴图背景看遮罩，纯色底看底色明暗。
    // 所有颜色分支都读这一个。
    Q_PROPERTY(bool effectiveDark READ effectiveDark NOTIFY effectiveDarkChanged)

    // ---- 预览 ----
    Q_PROPERTY(QString previewFont READ previewFont NOTIFY textFontChanged)
    Q_PROPERTY(int previewFontPixelSize READ previewFontPixelSize WRITE setPreviewFontPixelSize
               NOTIFY previewFontChanged)
    Q_PROPERTY(int previewMaxWidth READ previewMaxWidth WRITE setPreviewMaxWidth
               NOTIFY previewMaxWidthChanged)
    // 正文行距（百分比，100~240，默认 170）。代码块按它的 73% 走，比正文紧。
    // 墨水屏一行装不了几个字时行距太松会更"跳行"，所以做成可调。
    Q_PROPERTY(int previewLineSpacing READ previewLineSpacing WRITE setPreviewLineSpacing
               NOTIFY previewLineSpacingChanged)
    // 预览左右页边距（像素，0 = 自动：44~96 之间随宽度浮动）。窄屏上自动值可能
    // 把版心挤掉一大截，给一个显式值（如 16）就能贴边。
    Q_PROPERTY(int previewSideMargin READ previewSideMargin WRITE setPreviewSideMargin
               NOTIFY previewSideMarginChanged)
    // 正文上下留白（像素）：顶部 / 底部，所有视图模式（编辑、分栏、预览、极简）共用一份。
    // 以前是写死的 10 / 60，极简模式还额外加到 64 / 72 —— 平板上"顶部一大块空白"。
    Q_PROPERTY(int pagePadTop READ pagePadTop WRITE setPagePadTop NOTIFY pagePadChanged)
    Q_PROPERTY(int pagePadBottom READ pagePadBottom WRITE setPagePadBottom
               NOTIFY pagePadChanged)
    // 预览是否把图片行渲染成图片（关掉后按原始 Markdown 语句显示）
    Q_PROPERTY(bool previewShowImages READ previewShowImages WRITE setPreviewShowImages
               NOTIFY previewShowImagesChanged)
    // 预览是否把 mermaid 代码段渲染成图表（默认开启；关掉后按普通代码块显示）
    Q_PROPERTY(bool previewShowMermaid READ previewShowMermaid WRITE setPreviewShowMermaid
               NOTIFY previewShowMermaidChanged)
    // 纯预览页面是否允许直接编辑正文（默认关闭；打开后点击预览文字就地编辑并回写源码）
    Q_PROPERTY(bool previewAllowEdit READ previewAllowEdit WRITE setPreviewAllowEdit
               NOTIFY previewAllowEditChanged)
    // 「预览即精简」：进预览（viewMode=2）就自动收掉工具栏 / 标签条 / 状态条，
    // 只留正文；退预览就恢复。原来"阅读模式"是工具栏上一个独立按钮，
    // 2026-12-12 用户定：融进设置，按钮去掉（少一个按钮，也少一种模式概念）。
    Q_PROPERTY(bool previewMinimal READ previewMinimal WRITE setPreviewMinimal
               NOTIFY previewMinimalChanged)
    // 虚拟翻页按钮：阅读页 / 纯预览右下角两个悬浮按钮（上翻页 / 下翻页）。
    // 墨水屏上滚动翻页整屏重刷太卡，点按直接按屏翻。落盘（preview/virtualPageButtons）。
    Q_PROPERTY(bool virtualPageButtons READ virtualPageButtons WRITE setVirtualPageButtons
               NOTIFY virtualPageButtonsChanged)

    // ---- 行为 ----
    Q_PROPERTY(int autoSaveSeconds READ autoSaveSeconds WRITE setAutoSaveSeconds
               NOTIFY autoSaveSecondsChanged)
    Q_PROPERTY(int recentLimit READ recentLimit WRITE setRecentLimit NOTIFY recentLimitChanged)
    Q_PROPERTY(bool sidebarVisible READ sidebarVisible WRITE setSidebarVisible
               NOTIFY sidebarVisibleChanged)
    // 左侧栏宽度（像素）。默认 248；拖动分隔条时写回，重启后保持。
    // 上下限在 setter 里夹住，别指望 QML 端一定给合法值。
    Q_PROPERTY(int sidebarWidth READ sidebarWidth WRITE setSidebarWidth
               NOTIFY sidebarWidthChanged)
    Q_PROPERTY(int viewMode READ viewMode WRITE setViewMode NOTIFY viewModeChanged)
    Q_PROPERTY(qreal splitRatio READ splitRatio WRITE setSplitRatio NOTIFY splitRatioChanged)

    // ---- 工作区 ----
    // 启动时恢复上次工作区（默认开）：根目录、展开状态、滚动位置
    // （不自动打开上次选中的文件，见 2026-12-04 决定）。
    Q_PROPERTY(bool workspaceRestoreLast READ workspaceRestoreLast WRITE setWorkspaceRestoreLast
               NOTIFY workspaceRestoreLastChanged)
    // 全量扫描节点预算 / 递归深度上限（只有显式全量扫描才用得到）。
    Q_PROPERTY(int workspaceMaxNodes READ workspaceMaxNodes WRITE setWorkspaceMaxNodes
               NOTIFY workspaceMaxNodesChanged)
    Q_PROPERTY(int workspaceMaxDepth READ workspaceMaxDepth WRITE setWorkspaceMaxDepth
               NOTIFY workspaceMaxDepthChanged)
    // 用户追加的排除目录名（与内置名单合并，大小写不敏感）。
    Q_PROPERTY(QStringList workspaceExcludes READ workspaceExcludes WRITE setWorkspaceExcludes
               NOTIFY workspaceExcludesChanged)

    // ---- 窗口 ----
    Q_PROPERTY(int windowWidth READ windowWidth WRITE setWindowWidth NOTIFY windowGeometryChanged)
    Q_PROPERTY(int windowHeight READ windowHeight WRITE setWindowHeight NOTIFY windowGeometryChanged)
    Q_PROPERTY(int windowX READ windowX WRITE setWindowX NOTIFY windowGeometryChanged)
    Q_PROPERTY(int windowY READ windowY WRITE setWindowY NOTIFY windowGeometryChanged)
    // 最大化是独立于几何的状态：最大化时窗口的 x/y/w/h 等于整屏，
    // 把它当普通几何存下来，下次启动就会一开窗就是"永远还原不掉"的满屏。
    Q_PROPERTY(bool windowMaximized READ windowMaximized WRITE setWindowMaximized
               NOTIFY windowGeometryChanged)

    // ---- 阅读模式 ----
    // 只在「独立预览」下成立的卡片形态：窗口钉在最上层，背景半透明，
    // 只留预览和右上角一个退出按钮。
    // readingMode 是**会话状态**（不落盘）：重启后回到普通窗口，
    // 免得用户上次偶然停在阅读模式里，下次一开窗就是一张钉在顶上的卡片。
    Q_PROPERTY(bool readingMode READ readingMode WRITE setReadingMode NOTIFY readingModeChanged)
    // 背景透明度 0~100（默认 100 = 不透明，下限 20）。
    // 这是**整个界面**的透明度：工具栏 / 侧栏 / 编辑与预览纸面一起变淡，桌面从应用背后透上来，
    // 文字颜色不动。落盘，设置面板「外观」组里可调。
    Q_PROPERTY(int bgOpacity READ bgOpacity WRITE setBgOpacity NOTIFY bgOpacityChanged)

    // ---- 墨水屏 ----
    // 关掉全部动画 / 透明特效：背景只留纯色或静态图片，粒子背景不可用，
    // 光标不闪、预览 GIF 只显示首帧。桌面端禁止进入阅读模式；移动端阅读模式
    // 只是精简 chrome 的形态，仍允许。落盘（ui/einkMode）。
    Q_PROPERTY(bool einkMode READ einkMode WRITE setEinkMode NOTIFY einkModeChanged)

    // ---- 语言 ----
    // 界面语言："zh_CN"（默认，简体中文）| "zh_TW"（繁體中文）| "en"（English）。
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)

public:
    static AppSettings *instance();
    static AppSettings *create(QQmlEngine *qml, QJSEngine *js);


    QString accent() const { return m_accent; }
    QString uiFont() const;
    bool scrollHud() const { return m_scrollHud; }
    void setScrollHud(bool on);

    QString textFontFamily() const { return m_textFontFamily; }
    QStringList importedFonts() const { return m_importedFonts; }
    QString editorFont() const;
    int editorFontPixelSize() const { return m_editorFontPixelSize; }
    bool editorWrap() const { return m_editorWrap; }
    bool editorLineNumbers() const { return m_editorLineNumbers; }
    bool syncScroll() const { return m_syncScroll; }
    void setSyncScroll(bool on);
    // 编辑区底色：空字符串表示默认浅色；否则是 "#RRGGBB"。
    // 整个主页面共用同一个底色。
    QString pageBg() const { return m_pageBg; }
    bool pageBgDark() const;

    QString bgKind() const { return m_bgKind; }
    QString bgParticle() const { return m_bgParticle; }
    QString bgSource() const { return m_bgSource; }
    QString bgImageSource() const { return m_bgImageSource; }
    QString bgVideoSource() const { return m_bgVideoSource; }
    QStringList bgHistory() const { return m_bgHistory; }
    QString bgMask() const { return m_bgMask; }
    int bgMaskOpacity() const { return m_bgMaskOpacity; }
    int bgContentOpacity() const { return m_bgContentOpacity; }

    bool effectiveDark() const;

    QString previewFont() const;
    int previewFontPixelSize() const { return m_previewFontPixelSize; }
    int previewMaxWidth() const { return m_previewMaxWidth; }
    int previewLineSpacing() const { return m_previewLineSpacing; }
    int previewSideMargin() const { return m_previewSideMargin; }
    int pagePadTop() const { return m_pagePadTop; }
    int pagePadBottom() const { return m_pagePadBottom; }
    bool previewShowImages() const { return m_previewShowImages; }
    bool previewShowMermaid() const { return m_previewShowMermaid; }
    bool previewAllowEdit() const { return m_previewAllowEdit; }
    bool previewMinimal() const { return m_previewMinimal; }
    bool virtualPageButtons() const { return m_virtualPageButtons; }

    int autoSaveSeconds() const { return m_autoSaveSeconds; }
    int recentLimit() const { return m_recentLimit; }
    bool sidebarVisible() const { return m_sidebarVisible; }
    int sidebarWidth() const { return m_sidebarWidth; }
    int viewMode() const { return m_viewMode; }
    qreal splitRatio() const { return m_splitRatio; }
    bool workspaceRestoreLast() const { return m_workspaceRestoreLast; }
    int workspaceMaxNodes() const { return m_workspaceMaxNodes; }
    int workspaceMaxDepth() const { return m_workspaceMaxDepth; }
    QStringList workspaceExcludes() const { return m_workspaceExcludes; }
    // WorkspaceStore 与设置共用同一个 QSettings 实例，避免后 sync 的旧缓存覆盖新键。
    QString workspaceLastRoot() const { return m_workspaceLastRoot; }
    QString workspaceRecentJson() const { return m_workspaceRecentJson; }

    int windowWidth() const { return m_windowWidth; }
    int windowHeight() const { return m_windowHeight; }
    int windowX() const { return m_windowX; }
    int windowY() const { return m_windowY; }
    bool windowMaximized() const { return m_windowMaximized; }

    bool readingMode() const { return m_readingMode; }
    int bgOpacity() const { return m_bgOpacity; }
    bool einkMode() const { return m_einkMode; }
    QString language() const { return m_language; }

    QColor accentColor(bool dark) const;


    void setAccent(const QString &v);
    void setTextFontFamily(const QString &v);
    void setEditorFontPixelSize(int v);
    void setEditorWrap(bool v);
    void setEditorLineNumbers(bool v);
    void setPageBg(const QString &v);
    void setBgKind(const QString &v);
    void setBgParticle(const QString &v);
    void setBgSource(const QString &v);
    void setBgImageSource(const QString &v);
    void setBgVideoSource(const QString &v);
    Q_INVOKABLE void addBgHistory(const QString &url);
    Q_INVOKABLE void removeBgHistory(const QString &url);
    void setBgMask(const QString &v);
    void setBgMaskOpacity(int v);
    void setBgContentOpacity(int v);

    void setPreviewFontPixelSize(int v);
    void setPreviewMaxWidth(int v);
    void setPreviewLineSpacing(int v);
    void setPreviewSideMargin(int v);
    void setPagePadTop(int v);
    void setPagePadBottom(int v);
    void setPreviewShowImages(bool v);
    void setPreviewShowMermaid(bool v);
    void setPreviewAllowEdit(bool v);
    void setPreviewMinimal(bool v);
    void setVirtualPageButtons(bool v);
    void setAutoSaveSeconds(int v);
    void setRecentLimit(int v);
    void setSidebarVisible(bool v);
    void setSidebarWidth(int v);
    void setViewMode(int v);
    void setSplitRatio(qreal v);
    void setWorkspaceRestoreLast(bool v);
    void setWorkspaceMaxNodes(int v);
    void setWorkspaceMaxDepth(int v);
    void setWorkspaceExcludes(const QStringList &v);
    void setWorkspaceLastRoot(const QString &v);
    void setWorkspaceRecentJson(const QString &v);
    void setWindowWidth(int v);
    void setWindowHeight(int v);
    void setWindowX(int v);
    void setWindowY(int v);
    void setWindowMaximized(bool v);

    void setReadingMode(bool v);
    void setBgOpacity(int v);
    void setEinkMode(bool v);
    void setLanguage(const QString &v);

    Q_INVOKABLE QString dataPath() const;
    // 配置文件真实路径（进程内缓存一次，避免运行中因写探测结果变化在便携目录与 AppData 间漂移）。
    static QString settingsPath();
    Q_INVOKABLE void saveWindowGeometry(int x, int y, int w, int h);
    // 系统已安装 + 已导入的字体族名（给字体选择器用）
    Q_INVOKABLE QStringList fontFamilies() const;
    // 把外部字体文件复制进 exe 同级 fonts 目录并记录族名，返回字体族名；
    // 失败（格式不支持 / 复制失败 / Qt 不认）返回空串。
    // 只有被选为正文字体的那个导入字体才会真正注册到 QFontDatabase。
    Q_INVOKABLE QString importFont(const QUrl &url);
    // 当前选中的字体系其导入文件时，返回该文件路径（PDF 导出子进程用）；
    // 否则为空。始终最多一个文件——未选中的导入字体不占内存。
    QStringList activeImportedFontFiles() const;
    // 把外部背景图片/动图/视频复制进 exe 同级 backgrounds 目录，
    // 返回托管后的 file:// URL；失败或非本地文件返回空串。
    Q_INVOKABLE QString importBackground(const QUrl &url);

    // 最近文件与设置共用同一个 QSettings 实例：各开一个 QSettings 写同一个
    // ini 时，后 sync 的实例会用自己的旧缓存覆盖对方刚写的键。
    QStringList recentFiles() const;
    void setRecentFiles(const QStringList &paths);

signals:

    void accentChanged();
    void scrollHudChanged();
    void textFontChanged();
    void importedFontsChanged();
    void editorFontChanged();
    void editorWrapChanged();
    void editorLineNumbersChanged();
    void syncScrollChanged();
    void pageBgChanged();
    void bgKindChanged();
    void bgParticleChanged();
    void bgSourceChanged();
    void bgImageSourceChanged();
    void bgVideoSourceChanged();
    void bgHistoryChanged();
    void bgMaskChanged();
    void bgMaskOpacityChanged();
    void bgContentOpacityChanged();

    void effectiveDarkChanged();
    void previewFontChanged();
    void previewMaxWidthChanged();
    void previewLineSpacingChanged();
    void previewSideMarginChanged();
    void pagePadChanged();
    void previewShowImagesChanged();
    void previewShowMermaidChanged();
    void previewAllowEditChanged();
    void previewMinimalChanged();
    void virtualPageButtonsChanged();
    void autoSaveSecondsChanged();
    void recentLimitChanged();
    void sidebarVisibleChanged();
    void sidebarWidthChanged();
    void viewModeChanged();
    void splitRatioChanged();
    void workspaceRestoreLastChanged();
    void workspaceMaxNodesChanged();
    void workspaceMaxDepthChanged();
    void workspaceExcludesChanged();
    void windowGeometryChanged();
    void readingModeChanged();
    void bgOpacityChanged();
    void einkModeChanged();
    void languageChanged();

private:
    explicit AppSettings(QObject *parent = nullptr);
    // 导入字体按需注册：只有当前选中的正文字体对应的那个文件驻留在
    // QFontDatabase 里；切换字体时先卸载上一个再注册下一个。
    void loadImportedFontMeta();
    void persistImportedFontMeta();
    QString importedPathForFamily(const QString &family) const;
    void syncActiveImportedFont();


    template<typename T>
    void persist(const char *key, const T &value)
    {
        m_settings.setValue(QLatin1String(key), value);
        // 拖动滑杆时 setter 会连续触发几十次；每次都 sync() 就是几十次磁盘写。
        // 先写进内存，再合并成一次落盘。
        m_syncTimer.start();
    }

    QSettings m_settings;
    QTimer m_syncTimer;

    QString m_accent = QStringLiteral("mint");
    // 调试 HUD 开关（会话级，不落盘）
    bool m_scrollHud = false;
    // 编辑 + 预览共用的正文字体；空 = 系统默认（编辑等宽 / 预览界面字体）
    QString m_textFontFamily;
    QStringList m_importedFonts;
    // 导入字体路径 → 族名列表（一个 ttc/字体文件可含多个族）。
    // 持久化在 fonts/importedMeta；导入字体没选中时不注册，靠它把名字列出来。
    QHash<QString, QStringList> m_importedFontFamilies;
    // 当前唯一注册在 QFontDatabase 里的导入字体（空 / -1 = 没注册导入字体）。
    QString m_activeImportedFontPath;
    int m_activeImportedFontId = -1;
    int m_editorFontPixelSize = 14;
    bool m_editorWrap = true;
    bool m_editorLineNumbers = true;
    // 双栏滚动联动（默认关：两侧各滚各的）
    bool m_syncScroll = false;
    QString m_pageBg;
    // 背景层（三段式：背景 / 遮罩 / 文字）
    QString m_bgKind;
    QString m_bgParticle = QStringLiteral("constellation");
    QString m_bgSource;
    QString m_bgImageSource;
    QString m_bgVideoSource;
    QStringList m_bgHistory;
    QString m_bgMask;
    int m_bgMaskOpacity = 88;
    int m_bgContentOpacity = 0;

    int m_previewFontPixelSize = 15;
    int m_previewMaxWidth = 0;
    int m_previewLineSpacing = 170;
    int m_previewSideMargin = 0;
    int m_pagePadTop = 8;
    int m_pagePadBottom = 24;
    bool m_previewShowImages = true;
    bool m_previewShowMermaid = true;
    bool m_previewAllowEdit = false;
    bool m_previewMinimal = false;
    bool m_virtualPageButtons = false;
    int m_autoSaveSeconds = 0;
    int m_recentLimit = 30;
    bool m_sidebarVisible = true;
    int m_sidebarWidth = 248;
    int m_viewMode = 1;
    qreal m_splitRatio = 0.5;
    bool m_workspaceRestoreLast = true;
    QString m_workspaceLastRoot;
    QString m_workspaceRecentJson;
    int m_workspaceMaxNodes = 200000;
    int m_workspaceMaxDepth = 32;
    QStringList m_workspaceExcludes;
    int m_windowWidth = 1280;
    int m_windowHeight = 820;
    int m_windowX = -1;
    int m_windowY = -1;
    bool m_windowMaximized = false;
    // 阅读模式：会话开关（不落盘）+ 卡片底色不透明度（落盘）
    bool m_readingMode = false;
    int m_bgOpacity = 100;
    // 墨水屏模式（落盘）：禁动画 / 禁透明 / 背景只留纯色或静态图片
    bool m_einkMode = false;
    QString m_language = QStringLiteral("zh_CN");
};

} // namespace LiteMark
