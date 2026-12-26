#pragma once

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QSize>
#include <QUrl>
#include <qqmlintegration.h>

class QBuffer;
class QMovie;
class QNetworkAccessManager;

namespace LiteMark {

// 预览区的图片缓存。
//
// 本地图直接读盘，远程图（http/https）走网络下载。GIF 这类动图用 QMovie 逐帧播 ——
// QImage 只能拿到第一帧，动画就没了。
//
// 全局一份：多个标签页打开同一张图不用重复下载。
//
// 线程模型：VirtualPaintItem 的排版/绘制跑在渲染线程，会调用 frame() /
// naturalSize() / ready()。这三个函数只持锁读取已解码的 QImage 副本；
// 网络请求、读盘、QMovie 播放和缓存淘汰全部排队到对象所在线程（GUI 线程）执行。
class PreviewImageCache : public QObject
{
    Q_OBJECT

public:
    static PreviewImageCache *global();

    // 当前可画的那一帧（静态图 / 动图当前帧），按 targetPx（设备像素）缩小解码：
    // 预览里图片通常只显示几百像素宽，按原图 5000 多像素解码一张就要 64MB —— 按显示
    // 尺寸解码后同样一张只要几百 KB。targetPx 为空表示按原图尺寸解码；小图不会放大。
    // 还没下载完或加载失败时返回空图。第一次调用会排队发起加载。可在渲染线程调用。
    QImage frame(const QUrl &url, const QSize &targetPx = QSize());
    // 只取已经就绪的当前帧，不排队加载。可在渲染线程调用（主要给自检用）。
    QImage peek(const QUrl &url) const;
    // 登记当前视口里正在显示的图片（key = url.toString()）。缓存淘汰跳过这些条目 ——
    // 几张图加起来超过缓存上限时，不能把正在看的图挤掉再重下，否则会一直闪。
    // 渲染线程每帧排版绘制后调用。
    void setVisibleKeys(const QSet<QString> &keys);
    // 图片的自然尺寸；没加载出来时返回空。可在渲染线程调用。
    // 图片因缓存淘汰被清出后仍保留尺寸记录，行高不会塌回占位尺寸。
    QSize naturalSize(const QUrl &url);
    // 数据是否已经就绪（决定行高能不能定下来）。可在渲染线程调用。
    bool ready(const QUrl &url) const;

    // 墨水屏 / 省电模式：关掉动图逐帧播放，只留当前帧（或首帧）。
    // 重新打开时会把已经加载过的动图接着播起来（只在 GUI 线程调用）。
    void setAnimationsEnabled(bool on);
    bool animationsEnabled() const;

signals:
    // 有新图到位（尺寸确定了，行高要跟着改）
    void imageReady();
    // 动图换了帧 —— 只是画面变了，行高没变
    void frameTick();

private:
    PreviewImageCache();

    struct Entry {
        QImage image;         // 静态图 / 动图当前帧（已按显示尺寸解码）
        QSize natSize;        // 原图尺寸（算排版行高用，不能用解码后的 image.size()）
        QSize decodeTarget;   // 当前 image 解出来的目标尺寸；空 = 按原图尺寸解码
        QByteArray data;      // 远程动图原始字节（仅动图保留，静态图不占这份内存）
        QMovie *movie = nullptr;
        QBuffer *buffer = nullptr;
        bool failed = false;
        qint64 failedAt = 0;  // 上一次失败时刻（毫秒），用于重试退避
        bool animated = false;   // 这张图本身是动图（重新开启动画时要恢复）
        QString path;            // 本地动图的路径
    };

    // 渲染线程入口：只查表，不碰网络 / 文件 / QMovie。需要加载时排队。
    void requestAsync(const QUrl &url, const QSize &targetPx);
    // GUI 线程实际加载（调用时 key 已在 m_pending 里占位）。
    void requestNow(const QUrl &url, const QString &key);
    void recordFailure(const QString &key);
    void startMovie(const QString &key, const QByteArray &data, const QString &path,
                    const QSize &scaledTarget);
    void trim();

    mutable QMutex m_mutex;
    QHash<QString, Entry> m_entries;
    QSet<QString> m_pending;
    QHash<QString, QSize> m_wantedTargets; // 最近一次请求的解码目标尺寸（下载/解码期间尺寸又变了也能跟上）
    QList<QString> m_order;          // 使用顺序（LRU），用于淘汰
    QSet<QString> m_visible;         // 视口里正在显示的图片，淘汰时跳过
    QHash<QString, QSize> m_knownSizes; // 原图尺寸，条目淘汰后仍保留，避免行高回退
    QNetworkAccessManager *m_net = nullptr;
    bool m_animations = true;
};

} // namespace LiteMark
