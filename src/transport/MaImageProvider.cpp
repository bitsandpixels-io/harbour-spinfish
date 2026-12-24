#include "transport/MaImageProvider.h"

#include "transport/IMaImageFetcher.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMutexLocker>
#include <QPointer>
#include <QRunnable>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUrlQuery>

#include <algorithm>
#include <fcntl.h>
#include <sys/stat.h>

namespace ma {

namespace {

constexpr qint64 kLruTouchIntervalSecs = 3600;

void touchFileMtimeIfStale(const QFileInfo &fi)
{
    const QDateTime mtime = fi.lastModified();
    if (mtime.isValid() && mtime.secsTo(QDateTime::currentDateTime()) < kLruTouchIntervalSecs) {
        return;
    }
    const QByteArray local = QFile::encodeName(fi.filePath());
    ::utimensat(AT_FDCWD, local.constData(), nullptr, 0);
}

QString stripSizeQueryForKey(const QString &raw)
{
    return raw.trimmed();
}

class LambdaRunnable : public QRunnable
{
public:
    explicit LambdaRunnable(std::function<void()> fn)
        : m_fn(std::move(fn))
    {
        setAutoDelete(true);
    }

    void run() override
    {
        if (m_fn) {
            m_fn();
        }
    }

private:
    std::function<void()> m_fn;
};

} // namespace

class MaImageResponse : public QQuickImageResponse
{
    Q_OBJECT

public:
    MaImageResponse(MaImageProvider *provider,
                    const std::shared_ptr<std::atomic<bool>> &alive,
                    const QString &id,
                    const QSize &requestedSize)
        : m_requestedSize(requestedSize)
    {
        if (!provider || !alive || !alive->load(std::memory_order_acquire)) {
            m_errorString = tr("Image provider unavailable");
            QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
            return;
        }

        const QString decodedId = QUrl::fromPercentEncoding(id.toUtf8());
        const QUrl resolvedUrl = provider->resolveArtworkUrl(decodedId, requestedSize);
        if (!resolvedUrl.isValid()) {
            m_errorString = tr("Invalid artwork URL");
            QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
            return;
        }

        // Check disk cache before bothering the network (and decode off the GUI thread).
        const QString cacheKey = resolvedUrl.toString(QUrl::FullyEncoded);
        const QString cachePath = provider->cacheFileForKey(cacheKey);
        const QByteArray cached = provider->readFromDiskCache(cachePath);
        if (!cached.isEmpty()) {
            QPointer<MaImageResponse> guard(this);
            QThreadPool::globalInstance()->start(new LambdaRunnable([guard, cached]() {
                if (!guard || guard->m_cancelled.load(std::memory_order_acquire)) {
                    return;
                }
                guard->decodeAndFinish(cached);
            }));
            return;
        }

        QPointer<MaImageResponse> guard(this);
        provider->fetchOrJoinArtwork(resolvedUrl, cachePath,
                                     [guard](const QByteArray &data, const QString &error) {
            if (!guard || guard->m_cancelled.load(std::memory_order_acquire)) {
                return;
            }
            if (!error.isEmpty() || data.isEmpty()) {
                guard->setErrorAndFinish(error.isEmpty()
                                             ? tr("Empty artwork response")
                                             : error);
                return;
            }
            guard->decodeAndFinish(data);
        });
    }

    QQuickTextureFactory *textureFactory() const override
    {
        QMutexLocker locker(&m_resultMutex);
        if (m_image.isNull()) {
            return nullptr;
        }
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    QString errorString() const override
    {
        QMutexLocker locker(&m_resultMutex);
        return m_errorString;
    }

public slots:
    void cancel() override
    {
        m_cancelled.store(true, std::memory_order_release);
    }

private:
    void setErrorAndFinish(const QString &error)
    {
        {
            QMutexLocker locker(&m_resultMutex);
            m_errorString = error;
        }
        QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
    }

    void decodeAndFinish(const QByteArray &bytes)
    {
        if (m_cancelled.load(std::memory_order_acquire)) {
            return;
        }
        QImage img;
        if (!img.loadFromData(bytes)) {
            setErrorAndFinish(tr("Failed to decode artwork image"));
            return;
        }
        if (m_requestedSize.isValid() && m_requestedSize.width() > 0 && m_requestedSize.height() > 0
            && (img.width() > m_requestedSize.width() || img.height() > m_requestedSize.height())) {
            img = img.scaled(m_requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        if (m_cancelled.load(std::memory_order_acquire)) {
            return;
        }
        {
            QMutexLocker locker(&m_resultMutex);
            m_image = img;
        }
        QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
    }

    QSize m_requestedSize;
    mutable QMutex m_resultMutex;
    QImage m_image;
    QString m_errorString;
    std::atomic<bool> m_cancelled{false};
};

MaImageProvider::MaImageProvider(IMaImageFetcher *fetcher)
    : m_fetcher(fetcher)
    , m_alive(std::make_shared<std::atomic<bool>>(true))
{
    const QString baseCache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    m_cacheDir = baseCache + QStringLiteral("/artwork");
    QDir().mkpath(m_cacheDir);
}

MaImageProvider::~MaImageProvider()
{
    invalidate();
}

void MaImageProvider::invalidate()
{
    if (m_alive) {
        m_alive->store(false, std::memory_order_release);
    }
    QList<FetchWaiter> cancelledWaiters;
    {
        QMutexLocker locker(&m_mutex);
        m_fetcher = nullptr;
        m_accessToken.fill(QChar(0));
        m_accessToken.clear();
        for (auto it = m_inFlightFetches.begin(); it != m_inFlightFetches.end(); ++it) {
            cancelledWaiters.append(it.value());
        }
        m_inFlightFetches.clear();
    }
    for (const FetchWaiter &w : cancelledWaiters) {
        if (w) {
            w(QByteArray(), QCoreApplication::translate("ma::MaImageProvider", "Image provider shut down"));
        }
    }
}

void MaImageProvider::setServerConfig(const QUrl &serverBaseUrl, const QString &accessToken)
{
    QMutexLocker locker(&m_mutex);
    m_serverBaseUrl = serverBaseUrl;
    m_accessToken = accessToken;
}

QQuickImageResponse *MaImageProvider::requestImageResponse(const QString &id,
                                                           const QSize &requestedSize)
{
    return new MaImageResponse(this, m_alive, id, requestedSize);
}

QUrl MaImageProvider::resolveArtworkUrl(const QString &imageKey, const QSize &requestedSize) const
{
    const QString trimmed = stripSizeQueryForKey(imageKey);
    if (trimmed.isEmpty()) {
        return QUrl();
    }

    QUrl baseUrl;
    {
        QMutexLocker locker(&m_mutex);
        baseUrl = m_serverBaseUrl;
    }

    QUrl url(trimmed);
    if (trimmed.startsWith(QLatin1Char('/'))) {
        if (!baseUrl.isValid()) {
            return QUrl();
        }
        url = baseUrl.resolved(QUrl(trimmed));
    } else if (url.scheme().isEmpty() && baseUrl.isValid()) {
        url = baseUrl.resolved(QUrl(QStringLiteral("/") + trimmed));
    }

    if (!url.isValid() || !url.userInfo().isEmpty()) {
        return QUrl();
    }

    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("http")
        && scheme != QLatin1String("https")
        && scheme != QLatin1String("webrtc")) {
        return QUrl();
    }
    if (url.host().isEmpty()) {
        return QUrl();
    }

    if (requestedSize.isValid() && requestedSize.width() > 0) {
        QUrlQuery query(url);
        if (!query.hasQueryItem(QStringLiteral("size"))
            && url.path().contains(QLatin1String("imageproxy"))) {
            query.addQueryItem(QStringLiteral("size"),
                               QString::number(qMax(requestedSize.width(), requestedSize.height())));
            url.setQuery(query);
        }
    }

    return url;
}

QString MaImageProvider::cacheFileForKey(const QString &canonicalKey) const
{
    const QByteArray sha = QCryptographicHash::hash(
        canonicalKey.toUtf8(), QCryptographicHash::Sha256).toHex();
    return m_cacheDir + QLatin1Char('/') + QString::fromLatin1(sha) + QStringLiteral(".img");
}

QString MaImageProvider::cachedFilePath(const QString &imageKey) const
{
    const QUrl url = resolveArtworkUrl(imageKey, QSize());
    if (!url.isValid()) {
        return QString();
    }
    const QString path = cacheFileForKey(url.toString(QUrl::FullyEncoded));
    const QFileInfo fi(path);
    if (fi.exists()) {
        touchFileMtimeIfStale(fi);
        return QUrl::fromLocalFile(path).toString();
    }
    return QString();
}

void MaImageProvider::prefetchArtwork(const QString &imageKey,
                                      const std::function<void(const QString &fileUrl)> &onReady)
{
    const QString existing = cachedFilePath(imageKey);
    if (!existing.isEmpty()) {
        if (onReady) {
            onReady(existing);
        }
        return;
    }

    const QUrl url = resolveArtworkUrl(imageKey, QSize());
    if (!url.isValid()) {
        return;
    }
    const QString cachePath = cacheFileForKey(url.toString(QUrl::FullyEncoded));
    fetchOrJoinArtwork(url, cachePath, [cachePath, onReady](const QByteArray &data, const QString &error) {
        if (!error.isEmpty() || data.isEmpty()) {
            return;
        }
        if (onReady) {
            onReady(QUrl::fromLocalFile(cachePath).toString());
        }
    });
}

void MaImageProvider::fetchOrJoinArtwork(const QUrl &resolvedUrl,
                                         const QString &cachePath,
                                         FetchWaiter waiter)
{
    const QString key = resolvedUrl.toString(QUrl::FullyEncoded);
    IMaImageFetcher *fetcher = nullptr;
    QUrl baseUrl;
    QString token;
    std::shared_ptr<std::atomic<bool>> alive;
    {
        QMutexLocker locker(&m_mutex);
        if (m_inFlightFetches.contains(key)) {
            m_inFlightFetches[key].append(std::move(waiter));
            return;
        }
        fetcher = m_fetcher;
        if (!fetcher) {
            locker.unlock();
            if (waiter) {
                waiter(QByteArray(), QCoreApplication::translate("ma::MaImageProvider", "Image fetcher unavailable"));
            }
            return;
        }
        baseUrl = m_serverBaseUrl;
        token = m_accessToken;
        alive = m_alive;
        m_inFlightFetches.insert(key, QList<FetchWaiter>{std::move(waiter)});
    }

    fetcher->fetchImage(resolvedUrl, token, baseUrl,
                        [this, alive, key, cachePath](const QByteArray &data, const QString &error) {
        if (!alive || !alive->load(std::memory_order_acquire)) {
            return;
        }
        if (!error.isEmpty() || data.isEmpty()) {
            QList<FetchWaiter> waiters;
            {
                QMutexLocker locker(&m_mutex);
                waiters = m_inFlightFetches.take(key);
            }
            const QString err = error.isEmpty()
                                    ? QCoreApplication::translate("ma::MaImageProvider", "Empty artwork response")
                                    : error;
            for (const FetchWaiter &w : waiters) {
                if (w) {
                    w(QByteArray(), err);
                }
            }
            return;
        }
        QThreadPool::globalInstance()->start(new LambdaRunnable([this, alive, key, cachePath, data]() {
            if (!alive || !alive->load(std::memory_order_acquire)) {
                return;
            }
            writeToDiskCache(cachePath, data);
            QList<FetchWaiter> waiters;
            {
                QMutexLocker locker(&m_mutex);
                waiters = m_inFlightFetches.take(key);
            }
            for (const FetchWaiter &w : waiters) {
                if (w) {
                    w(data, QString());
                }
            }
        }));
    });
}

qint64 MaImageProvider::cacheUsageBytes() const
{
    QMutexLocker locker(&m_mutex);
    QDir dir(m_cacheDir);
    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    qint64 total = 0;
    for (const QFileInfo &fi : entries) {
        total += fi.size();
    }
    return total;
}

void MaImageProvider::clearCache()
{
    QMutexLocker locker(&m_mutex);
    QDir dir(m_cacheDir);
    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo &fi : entries) {
        QFile::remove(fi.absoluteFilePath());
    }
}

QByteArray MaImageProvider::readFromDiskCache(const QString &cachePath) const
{
    const QFileInfo fi(cachePath);
    if (!fi.exists()) {
        return QByteArray();
    }
    QFile file(cachePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    const QByteArray bytes = file.readAll();
    file.close();
    if (!bytes.isEmpty()) {
        touchFileMtimeIfStale(fi);
    }
    return bytes;
}

void MaImageProvider::writeToDiskCache(const QString &cachePath, const QByteArray &bytes)
{
    if (bytes.isEmpty()) {
        return;
    }
    QMutexLocker locker(&m_mutex);
    QDir().mkpath(m_cacheDir);
    QSaveFile out(cachePath);
    if (out.open(QIODevice::WriteOnly)) {
        out.write(bytes);
        out.commit();
    }
    evictIfNeededLocked();
}

void MaImageProvider::evictIfNeededLocked()
{
    QDir dir(m_cacheDir);
    QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    qint64 total = 0;
    for (const QFileInfo &fi : entries) {
        total += fi.size();
    }
    if (total <= kMaxCacheBytes) {
        return;
    }

    // Use mtime as our poor-man's LRU timestamp; touchFileMtime() bumps it on read hits.
    std::sort(entries.begin(), entries.end(), [](const QFileInfo &a, const QFileInfo &b) {
        return a.lastModified() < b.lastModified();
    });

    for (const QFileInfo &fi : entries) {
        if (total <= kEvictTargetBytes) {
            break;
        }
        const qint64 sz = fi.size();
        if (QFile::remove(fi.absoluteFilePath())) {
            total -= sz;
        }
    }
}

} // namespace ma

#include "MaImageProvider.moc"
