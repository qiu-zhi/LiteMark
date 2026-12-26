#include "PreviewImageCache.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QMetaObject>
#include <QMovie>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPair>
#include <QVector>

#include <memory>

namespace LiteMark {

namespace {
// 缓存上限：按张数和总字节数双重限制。超过就按 LRU（最近使用顺序）淘汰。
// 被淘汰的图如果再次进入视口会重新加载，不会无限重下 —— 排版只查原图尺寸
// （naturalSize），不会因为全文重排把所有图都触发一遍下载；图片按显示尺寸缩小
// 解码（frame 的 targetPx），一张图只占它显示大小的内存。失败条目也会进 m_order
// 参与淘汰，且失败后有一段退避时间（见 kRetryMs）。
constexpr int kMaxEntries = 96;
constexpr qint64 kMaxBytes = 64 * 1024 * 1024;
constexpr qint64 kMaxRemoteBytes = 64 * 1024 * 1024; // 单张远程图压缩字节上限（防 4GB 响应 OOM）
constexpr qint64 kRetryMs = 10000;

// 图片源白名单：仅允许 http/https 与真正的本机文件。
// 拒绝 file://evil-host/share 非本地主机以及 //server / \\server 形式的 UNC 路径 ——
// 否则 Markdown 里一行图片语法就会让 Windows 去连远端 SMB，泄露用户 NTLM 凭据哈希。
bool isAllowedImageSource(const QUrl &url)
{
    if (!url.isValid() || url.isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https"))
        return !url.host().isEmpty();
    if (scheme.isEmpty() || scheme == QLatin1String("file")) {
        if (scheme == QLatin1String("file") && !url.host().isEmpty()
                && url.host().compare(QLatin1String("localhost"), Qt::CaseInsensitive) != 0)
            return false;
        const QString p = (scheme == QLatin1String("file")) ? url.toLocalFile()
                                                            : url.toString();
        if (p.isEmpty() || p.startsWith(QLatin1String("\\\\"))
                || p.startsWith(QLatin1String("//")))
            return false;
        return true;
    }
    return false;
}

// 按显示目标算实际解码尺寸（设备像素）：
// - 目标为空：按原图尺寸解码；
// - 显示尺寸已经不小于原图（小图被拉大显示）：按原图解码，不放大；
// - 其余按 128px 向上取整（等比），拖着窗口改大小时尺寸跨过 128px 才重解一次，
//   不会每变几像素就重下一遍。预览里图片通常只显示几百像素宽，按显示尺寸解码
//   后一张 5000 多像素的 64MB 原图只剩几百 KB，整篇都是图的文章也放得下。
QSize effectiveDecodeSize(const QSize &nat, const QSize &want)
{
    if (!want.isValid() || want.isEmpty())
        return {};
    if (nat.isValid() && !nat.isEmpty()
            && (want.width() >= nat.width() || want.height() >= nat.height()))
        return nat;
    const int w = qMax(1, want.width());
    const int bw = ((w + 127) / 128) * 128;
    const qreal k = qreal(bw) / qreal(w);
    const QSize b(bw, qMax(1, int(qRound(want.height() * k))));
    if (nat.isValid() && !nat.isEmpty()
            && (b.width() > nat.width() || b.height() > nat.height()))
        return nat;
    return b;
}
} // namespace

PreviewImageCache *PreviewImageCache::global()
{
    static PreviewImageCache *inst = new PreviewImageCache;
    return inst;
}

PreviewImageCache::PreviewImageCache()
    : QObject(nullptr)
{
}

QImage PreviewImageCache::frame(const QUrl &url, const QSize &targetPx)
{
    if (!isAllowedImageSource(url))
        return {};
    const QString key = url.toString();
    QImage out;
    bool needRequest = false;
    {
        QMutexLocker lk(&m_mutex);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        auto it = m_entries.constFind(key);
        const QSize nat = (it != m_entries.constEnd() && it->natSize.isValid())
                ? it->natSize : m_knownSizes.value(key);
        const QSize effective = effectiveDecodeSize(nat, targetPx);
        if (it == m_entries.constEnd()) {
            needRequest = true;
        } else if (!it->image.isNull()) {
            out = it->image;
            // 正在画的图（含动图每帧）算最近使用：淘汰按 LRU 走，
            // 否则边看边下别的图时，视口里的动图会因为“加载得最早”被反复淘汰、重下。
            m_order.removeAll(key);
            m_order.append(key);
            // 显示尺寸变了（窗口宽度 / 字号 / 屏幕缩放）：旧图先顶着画，同时按新尺寸重解。
            if (it->decodeTarget != effective
                    && (!it->failed || now - it->failedAt > kRetryMs))
                needRequest = true;
        } else if (!it->failed) {
            needRequest = true;
        } else if (now - it->failedAt > kRetryMs) {
            needRequest = true;
        }
    }
    if (needRequest)
        requestAsync(url, targetPx);
    return out;
}

QImage PreviewImageCache::peek(const QUrl &url) const
{
    if (!url.isValid() || url.isEmpty())
        return {};
    QMutexLocker lk(&m_mutex);
    auto it = m_entries.constFind(url.toString());
    if (it == m_entries.constEnd())
        return {};
    return it->image;
}

void PreviewImageCache::setVisibleKeys(const QSet<QString> &keys)
{
    QMutexLocker lk(&m_mutex);
    if (m_visible != keys)
        m_visible = keys;
}

QSize PreviewImageCache::naturalSize(const QUrl &url)
{
    if (!url.isValid() || url.isEmpty())
        return {};
    QMutexLocker lk(&m_mutex);
    const QString key = url.toString();
    auto it = m_entries.constFind(key);
    // 不能用 image.size()：那是按显示尺寸缩小解码后的尺寸，拿它算行高会越来越小。
    if (it != m_entries.constEnd() && it->natSize.isValid() && !it->natSize.isEmpty())
        return it->natSize;
    return m_knownSizes.value(key);
}

bool PreviewImageCache::ready(const QUrl &url) const
{
    if (!url.isValid() || url.isEmpty())
        return false;
    QMutexLocker lk(&m_mutex);
    auto it = m_entries.constFind(url.toString());
    return it != m_entries.constEnd() && !it->image.isNull();
}

void PreviewImageCache::requestAsync(const QUrl &url, const QSize &targetPx)
{
    if (!isAllowedImageSource(url))
        return;
    const QString key = url.toString();
    {
        QMutexLocker lk(&m_mutex);
        if (m_wantedTargets.size() > 2048)
            m_wantedTargets.clear();
        m_wantedTargets.insert(key, targetPx);
        if (m_pending.contains(key))
            return;
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        auto it = m_entries.constFind(key);
        const QSize nat = (it != m_entries.constEnd() && it->natSize.isValid())
                ? it->natSize : m_knownSizes.value(key);
        const QSize effective = effectiveDecodeSize(nat, targetPx);
        if (it != m_entries.constEnd()) {
            if (!it->image.isNull()) {
                if (it->decodeTarget == effective)
                    return;   // 已经是这个尺寸，不用重解
                if (it->failed && now - it->failedAt < kRetryMs)
                    return;
            } else if (it->failed && now - it->failedAt < kRetryMs) {
                return;
            }
        }
        m_pending.insert(key);
    }
    // 读盘 / 下载 / QMovie 必须在 GUI 线程操作；渲染线程只排队。
    QMetaObject::invokeMethod(
            this, [this, url, key] { requestNow(url, key); }, Qt::QueuedConnection);
}

void PreviewImageCache::recordFailure(const QString &key)
{
    bool haveImage = false;
    {
        QMutexLocker lk(&m_mutex);
        m_pending.remove(key);
        auto it = m_entries.find(key);
        if (it != m_entries.end() && !it->image.isNull()) {
            // 已有可用图（可能是旧尺寸的）：失败不清掉，但记下失败时刻做退避，
            // 否则渲染线程每帧看到尺寸不匹配都会重新排队，失败一次就死循环。
            it->failed = true;
            it->failedAt = QDateTime::currentMSecsSinceEpoch();
            haveImage = true;
        } else {
            Entry &e = m_entries[key];
            e.failed = true;
            e.failedAt = QDateTime::currentMSecsSinceEpoch();
            m_order.removeAll(key);
            m_order.append(key);
        }
    }
    if (!haveImage)
        trim();
}

void PreviewImageCache::requestNow(const QUrl &url, const QString &key)
{
    if (!isAllowedImageSource(url)) {
        recordFailure(key); // 同时释放 m_pending，避免卡死后续请求
        return;
    }
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https")) {
        // 远程：下载原始字节，静态图和动图都能从字节里解出来；严格限流防大响应撑爆内存。
        if (!m_net)
            m_net = new QNetworkAccessManager(this);
        QNetworkRequest request{ url };
        QString version = QCoreApplication::applicationVersion();
        if (version.isEmpty())
            version = QStringLiteral("0.1.0");
        request.setHeader(QNetworkRequest::UserAgentHeader,
                          QStringLiteral("LiteMark/") + version);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                             QNetworkRequest::NoLessSafeRedirectPolicy);
        QNetworkReply *reply = m_net->get(request);
        auto buf = std::make_shared<QByteArray>();
        auto tooBig = std::make_shared<bool>(false);
        connect(reply, &QNetworkReply::metaDataChanged, reply, [reply, tooBig] {
            const QVariant cl = reply->header(QNetworkRequest::ContentLengthHeader);
            if (cl.isValid() && cl.toLongLong() > kMaxRemoteBytes) {
                *tooBig = true;
                reply->abort();
            }
        });
        connect(reply, &QNetworkReply::readyRead, reply, [reply, buf, tooBig] {
            while (reply->bytesAvailable() > 0) {
                const QByteArray chunk =
                        reply->read(qMin<qint64>(1024 * 1024, reply->bytesAvailable()));
                if (chunk.isEmpty())
                    break;
                if (buf->size() + chunk.size() > kMaxRemoteBytes) {
                    *tooBig = true;
                    reply->abort();
                    return;
                }
                buf->append(chunk);
            }
        });
        connect(reply, &QNetworkReply::finished, this, [this, key, reply, buf, tooBig] {
            const QString finalScheme = reply->url().scheme().toLower();
            if (reply->error() == QNetworkReply::NoError && !*tooBig
                    && (finalScheme == QLatin1String("http")
                        || finalScheme == QLatin1String("https"))) {
                const QByteArray data = *buf;
                QSize want;
                {
                    QMutexLocker lk(&m_mutex);
                    want = m_wantedTargets.value(key);
                }
                // 只读文件头拿原图尺寸 / 是否动图，再按显示目标尺寸解码，不把整张大图
                // 按原分辨率解出来（5000 多像素的 JPEG 解一张 64MB，显示只要几百 KB）。
                QBuffer probe;
                probe.setData(data);
                probe.open(QIODevice::ReadOnly);
                QImageReader header(&probe);
                const bool headerOk = header.canRead();
                QSize nat;
                bool animated = false;
                if (headerOk) {
                    nat = header.size();
                    animated = header.supportsAnimation() && header.imageCount() > 1;
                }
                QSize target = headerOk ? effectiveDecodeSize(nat, want) : QSize();
                QImage img;
                if (headerOk) {
                    probe.seek(0);
                    QImageReader reader(&probe);
                    if (target.isValid() && !target.isEmpty() && target != nat)
                        reader.setScaledSize(target);
                    img = reader.read();
                }
                if (img.isNull()) {
                    // 个别格式 QImageReader 读不出来时兜底：按原尺寸解出来再自己缩到目标尺寸
                    img.loadFromData(data);
                    if (!img.isNull()) {
                        if (!nat.isValid() || nat.isEmpty())
                            nat = img.size();
                        target = effectiveDecodeSize(nat, want);
                        if (target.isValid() && !target.isEmpty() && target != img.size())
                            img = img.scaled(target, Qt::IgnoreAspectRatio,
                                             Qt::SmoothTransformation);
                    }
                }
                if (!img.isNull()) {
                    if (!nat.isValid() || nat.isEmpty())
                        nat = img.size();
                    {
                        QMutexLocker lk(&m_mutex);
                        m_pending.remove(key);
                        Entry &e = m_entries[key];
                        e.image = img;
                        e.natSize = nat;
                        e.decodeTarget = target;
                        e.failed = false;
                        e.failedAt = 0;
                        e.animated = animated;
                        e.data = animated ? data : QByteArray();
                        if (m_knownSizes.size() > 2048)
                            m_knownSizes.clear();
                        m_knownSizes.insert(key, nat);
                        m_order.removeAll(key);
                        m_order.append(key);
                    }
                    if (animated)
                        startMovie(key, data, QString(), target);
                    trim();
                    emit imageReady();
                } else {
                    recordFailure(key);
                }
            } else {
                recordFailure(key);
            }
            reply->deleteLater();
        });
        return;
    }

    // 本地：直接读盘
    QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
    if (path.startsWith(QLatin1String("file:///")))
        path = QUrl(path).toLocalFile();
    if (!QFileInfo::exists(path)) {
        recordFailure(key);
        return;
    }

    QImageReader probe(path);
    if (!probe.canRead()) {
        recordFailure(key);
        return;
    }
    QSize want;
    {
        QMutexLocker lk(&m_mutex);
        want = m_wantedTargets.value(key);
    }
    const QSize nat = probe.size();
    const bool animated = probe.supportsAnimation() && probe.imageCount() > 1;
    const QSize target = effectiveDecodeSize(nat, want);
    QImageReader reader(path);
    if (target.isValid() && !target.isEmpty() && target != nat)
        reader.setScaledSize(target);
    QImage img = reader.read();
    if (img.isNull()) {
        recordFailure(key);
        return;
    }
    const QSize realNat = (nat.isValid() && !nat.isEmpty()) ? nat : img.size();
    {
        QMutexLocker lk(&m_mutex);
        m_pending.remove(key);
        Entry &e = m_entries[key];
        e.image = img;
        e.natSize = realNat;
        e.decodeTarget = target;
        e.failed = false;
        e.failedAt = 0;
        e.animated = animated;
        if (animated) {
            e.path = path;
            e.data.clear();
        } else {
            e.path.clear();
            e.data.clear();
        }
        if (m_knownSizes.size() > 2048)
            m_knownSizes.clear();
        m_knownSizes.insert(key, realNat);
        m_order.removeAll(key);
        m_order.append(key);
    }
    if (animated)
        startMovie(key, QByteArray(), path, target);
    trim();
    emit imageReady();
}

void PreviewImageCache::startMovie(const QString &key, const QByteArray &data,
                                   const QString &path, const QSize &scaledTarget)
{
    QMovie *oldMovie = nullptr;
    QBuffer *oldBuf = nullptr;
    {
        QMutexLocker lk(&m_mutex);
        auto existing = m_entries.find(key);
        if (existing == m_entries.end())
            return;   // 条目已被淘汰
        if (existing->movie) {
            if (existing->movie->scaledSize() == scaledTarget)
                return;   // 已经在按这个尺寸播
            // 显示尺寸变了：停掉旧 movie，按新尺寸重建
            oldMovie = existing->movie;
            oldBuf = existing->buffer;
            existing->movie = nullptr;
            existing->buffer = nullptr;
        }
    }
    if (oldMovie) {
        oldMovie->stop();
        oldMovie->setDevice(nullptr);
        oldMovie->deleteLater();
    }
    if (oldBuf) {
        oldBuf->close();
        oldBuf->deleteLater();
    }

    QMovie *movie = new QMovie(this);
    QBuffer *buf = nullptr;
    if (!data.isEmpty()) {
        buf = new QBuffer(this);
        buf->setData(data);
        if (!buf->open(QIODevice::ReadOnly)) {
            delete buf;
            delete movie;
            return;
        }
        movie->setDevice(buf);
    } else {
        movie->setFileName(path);
    }
    // 和静态图一样按显示尺寸解码：GIF 帧也缩到显示大小，不再按原图尺寸占内存。
    if (scaledTarget.isValid() && !scaledTarget.isEmpty())
        movie->setScaledSize(scaledTarget);
    // CacheNone：按需解码，一张几十帧的 GIF 不会把内存吃满
    movie->setCacheMode(QMovie::CacheNone);
    connect(movie, &QMovie::frameChanged, this, [this, key, movie] {
        bool changed = false;
        {
            QMutexLocker lk(&m_mutex);
            auto it = m_entries.find(key);
            if (it != m_entries.end() && it->movie == movie) {
                const QImage cur = movie->currentImage();
                if (!cur.isNull()) {
                    it->image = cur;
                    changed = true;
                }
            }
        }
        if (changed)
            emit frameTick();
    });
    connect(movie, &QMovie::finished, this, [this, key, movie] {
        bool changed = false;
        {
            QMutexLocker lk(&m_mutex);
            auto it = m_entries.find(key);
            // 动画被关掉 / 缓存淘汰 / 被新 movie 替换时，旧信号的 movie 对不上，直接忽略。
            if (it != m_entries.end() && it->movie == movie) {
                const QImage cur = movie->currentImage();
                if (!cur.isNull()) {
                    it->image = cur;
                    changed = true;
                }
            }
        }
        if (changed)
            emit frameTick();
    });

    bool play = false;
    {
        QMutexLocker lk(&m_mutex);
        auto it = m_entries.find(key);
        if (it == m_entries.end() || it->movie) {
            // 条目在创建过程中被淘汰 / 已有 movie：清理刚建的资源
            lk.unlock();
            movie->setDevice(nullptr);
            delete movie;
            if (buf)
                delete buf;
            return;
        }
        it->movie = movie;
        it->buffer = buf;
        it->animated = true;
        if (!path.isEmpty())
            it->path = path;
        play = m_animations;
    }
    // 墨水屏模式：只留首帧，不启动逐帧播放（QMovie 创建了但不跑）。
    if (play)
        movie->start();
}

void PreviewImageCache::setAnimationsEnabled(bool on)
{
    {
        QMutexLocker lk(&m_mutex);
        if (m_animations == on)
            return;
        m_animations = on;
    }
    if (!on) {
        // 关掉：把当前帧固化成静态图，停掉 QMovie（墨水屏上逐帧刷新很贵）。
        QVector<QPair<QMovie *, QBuffer *>> dead;
        {
            QMutexLocker lk(&m_mutex);
            for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
                Entry &e = it.value();
                if (!e.movie)
                    continue;
                const QImage cur = e.movie->currentImage();
                if (!cur.isNull())
                    e.image = cur;
                dead.append(qMakePair(e.movie, e.buffer));
                e.movie = nullptr;
                e.buffer = nullptr;
            }
        }
        // stop/deleteLater 可能触发信号，放到锁外做。
        for (const auto &p : dead) {
            if (p.first) {
                p.first->stop();
                p.first->deleteLater();
            }
            if (p.second) {
                p.second->close();
                p.second->deleteLater();
            }
        }
        emit frameTick();
        emit imageReady();
        return;
    }
    // 重新打开：把之前加载过的动图按原来的解码尺寸接着播起来。
    struct StartItem {
        QString key;
        QByteArray data;
        QString path;
        QSize target;
    };
    QVector<StartItem> toStart;
    {
        QMutexLocker lk(&m_mutex);
        for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
            const Entry &e = it.value();
            if (!e.animated || e.movie)
                continue;
            if (!e.data.isEmpty() || !e.path.isEmpty())
                toStart.append(StartItem{ it.key(), e.data, e.path, e.decodeTarget });
        }
    }
    for (const StartItem &item : toStart)
        startMovie(item.key, item.data, item.path, item.target);
    emit frameTick();
}

void PreviewImageCache::trim()
{
    QVector<QPair<QMovie *, QBuffer *>> dead;
    {
        QMutexLocker lk(&m_mutex);
        auto totalBytes = [&]() -> qint64 {
            qint64 sum = 0;
            for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it)
                sum += it->image.sizeInBytes() + it->data.size();
            return sum;
        };
        auto overLimit = [&] {
            return m_entries.size() > kMaxEntries
                   || (m_entries.size() > 1 && totalBytes() > kMaxBytes);
        };
        // 按 LRU 从最久没用的挑；视口里正在显示的图跳过（挪到队尾继续找下一个）——
        // 两张原图各 5000 多像素、解码后都超过 64MB 上限时，如果互相把对方挤掉再重下，
        // 画面就会在"图片 / 占位"之间来回闪。都不可淘汰时宁可暂时超一点上限。
        const int scanLimit = m_order.size();
        for (int tried = 0; tried < scanLimit && !m_order.isEmpty() && overLimit(); ++tried) {
            const QString old = m_order.takeFirst();
            auto it = m_entries.find(old);
            if (it == m_entries.end())
                continue;
            if (m_visible.contains(old)) {
                m_order.append(old);
                continue;
            }
            if (it->movie || it->buffer)
                dead.append(qMakePair(it->movie, it->buffer));
            m_entries.erase(it);
        }
    }
    for (const auto &p : dead) {
        if (p.first) {
            p.first->stop();
            p.first->deleteLater();
        }
        if (p.second) {
            p.second->close();
            p.second->deleteLater();
        }
    }
}

bool PreviewImageCache::animationsEnabled() const
{
    QMutexLocker lk(&m_mutex);
    return m_animations;
}

} // namespace LiteMark
