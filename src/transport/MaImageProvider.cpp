#include "transport/MaImageProvider.h"

#include "transport/IMaImageFetcher.h"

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

void touchFileMtime(const QString &path)
{
    const QByteArray local = QFile::encodeName(path);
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
                    IMaImageFetcher *fetcher,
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

        if (!fetcher) {
            m_errorString = tr("Image fetcher unavailable");
            QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
            return;
        }

        QUrl baseUrl;
        QString token;
        {
            QMutexLocker locker(&provider->m_mutex);
            baseUrl = provider->m_serverBaseUrl;
            token = provider->m_accessToken;
        }

        QPointer<MaImageResponse> guard(this);
        fetcher->fetchImage(resolvedUrl, token, baseUrl,
                            [guard, provider, alive, cachePath](const QByteArray &data, const QString &error) {
            if (!guard || guard->m_cancelled.load(std::memory_order_acquire)) {
                return;
            }
            if (!error.isEmpty() || data.isEmpty()) {
                guard->setErrorAndFinish(error.isEmpty()
                                             ? tr("Empty artwork response")
                                             : error);
                return;
            }
            QThreadPool::globalInstance()->start(new LambdaRunnable([guard, provider, alive, cachePath, data]() {
                if (alive && alive->load(std::memory_order_acquire)) {
                    provider->writeToDiskCache(cachePath, data);
                }
                if (!guard || guard->m_cancelled.load(std::memory_order_acquire)) {
                    return;
                }
                guard->decodeAndFinish(data);
            }));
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
    QMutexLocker locker(&m_mutex);
    m_fetcher = nullptr;
    m_accessToken.fill(QChar(0));
    m_accessToken.clear();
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
    IMaImageFetcher *fetcher = nullptr;
    {
        QMutexLocker locker(&m_mutex);
        fetcher = m_fetcher;
    }
    return new MaImageResponse(this, m_alive, fetcher, id, requestedSize);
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
    if (QFileInfo::exists(path)) {
        touchFileMtime(path);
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

    IMaImageFetcher *fetcher = nullptr;
    QUrl baseUrl;
    QString token;
    {
        QMutexLocker locker(&m_mutex);
        fetcher = m_fetcher;
        baseUrl = m_serverBaseUrl;
        token = m_accessToken;
    }
    if (!fetcher) {
        return;
    }
    const QUrl url = resolveArtworkUrl(imageKey, QSize());
    if (!url.isValid()) {
        return;
    }
    const QString cachePath = cacheFileForKey(url.toString(QUrl::FullyEncoded));
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;

    fetcher->fetchImage(url, token, baseUrl,
                          [this, alive, cachePath, onReady](const QByteArray &data, const QString &error) {
        if (!alive || !alive->load(std::memory_order_acquire) || !error.isEmpty() || data.isEmpty()) {
            return;
        }
        QThreadPool::globalInstance()->start(new LambdaRunnable([this, alive, cachePath, data, onReady]() {
            if (!alive || !alive->load(std::memory_order_acquire)) {
                return;
            }
            writeToDiskCache(cachePath, data);
            if (onReady) {
                onReady(QUrl::fromLocalFile(cachePath).toString());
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
    QFile file(cachePath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return QByteArray();
    }
    const QByteArray bytes = file.readAll();
    file.close();
    if (!bytes.isEmpty()) {
        touchFileMtime(cachePath);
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
