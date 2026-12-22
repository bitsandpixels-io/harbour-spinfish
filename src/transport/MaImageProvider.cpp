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
#include <QSaveFile>
#include <QStandardPaths>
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

} // namespace

class MaImageResponse : public QQuickImageResponse
{
    Q_OBJECT

public:
    MaImageResponse(MaImageProvider *provider,
                    IMaImageFetcher *fetcher,
                    const QString &id,
                    const QSize &requestedSize)
        : m_requestedSize(requestedSize)
    {
        const QString decodedId = QUrl::fromPercentEncoding(id.toUtf8());
        const QUrl resolvedUrl = provider->resolveArtworkUrl(decodedId, requestedSize);
        if (!resolvedUrl.isValid()) {
            m_errorString = QStringLiteral("Invalid artwork URL");
            QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
            return;
        }

        const QString cacheKey = resolvedUrl.toString(QUrl::FullyEncoded);
        const QString cachePath = provider->cacheFileForKey(cacheKey);
        const QByteArray cached = provider->readFromDiskCache(cachePath);
        if (!cached.isEmpty()) {
            decodeAndFinish(cached);
            return;
        }

        if (!fetcher) {
            m_errorString = QStringLiteral("Image fetcher unavailable");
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
                            [guard, provider, cachePath](const QByteArray &data, const QString &error) {
            if (!guard || guard->m_cancelled) {
                return;
            }
            if (!error.isEmpty() || data.isEmpty()) {
                guard->m_errorString = error.isEmpty()
                                           ? QStringLiteral("Empty artwork response")
                                           : error;
                emit guard->finished();
                return;
            }
            provider->writeToDiskCache(cachePath, data);
            guard->decodeAndFinish(data);
        });
    }

    QQuickTextureFactory *textureFactory() const override
    {
        if (m_image.isNull()) {
            return nullptr;
        }
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    QString errorString() const override
    {
        return m_errorString;
    }

public slots:
    void cancel() override
    {
        m_cancelled = true;
    }

private:
    void decodeAndFinish(const QByteArray &bytes)
    {
        QImage img;
        if (!img.loadFromData(bytes)) {
            m_errorString = QStringLiteral("Failed to decode artwork image");
            QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
            return;
        }
        if (m_requestedSize.isValid() && m_requestedSize.width() > 0 && m_requestedSize.height() > 0
            && (img.width() > m_requestedSize.width() || img.height() > m_requestedSize.height())) {
            img = img.scaled(m_requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        m_image = img;
        QMetaObject::invokeMethod(this, "finished", Qt::QueuedConnection);
    }

    QSize m_requestedSize;
    QImage m_image;
    QString m_errorString;
    bool m_cancelled = false;
};

MaImageProvider::MaImageProvider(IMaImageFetcher *fetcher)
    : m_fetcher(fetcher)
{
    const QString baseCache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    m_cacheDir = baseCache + QStringLiteral("/artwork");
    QDir().mkpath(m_cacheDir);
}

MaImageProvider::~MaImageProvider() = default;

void MaImageProvider::setServerConfig(const QUrl &serverBaseUrl, const QString &accessToken)
{
    QMutexLocker locker(&m_mutex);
    m_serverBaseUrl = serverBaseUrl;
    m_accessToken = accessToken;
}

QQuickImageResponse *MaImageProvider::requestImageResponse(const QString &id,
                                                           const QSize &requestedSize)
{
    return new MaImageResponse(this, m_fetcher, id, requestedSize);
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
    QMutexLocker locker(&m_mutex);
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
    if (!m_fetcher) {
        return;
    }
    const QUrl url = resolveArtworkUrl(imageKey, QSize());
    if (!url.isValid()) {
        return;
    }
    const QString cachePath = cacheFileForKey(url.toString(QUrl::FullyEncoded));

    QUrl baseUrl;
    QString token;
    {
        QMutexLocker locker(&m_mutex);
        baseUrl = m_serverBaseUrl;
        token = m_accessToken;
    }

    m_fetcher->fetchImage(url, token, baseUrl,
                          [this, cachePath, onReady](const QByteArray &data, const QString &error) {
        if (!error.isEmpty() || data.isEmpty()) {
            return;
        }
        writeToDiskCache(cachePath, data);
        if (onReady) {
            onReady(QUrl::fromLocalFile(cachePath).toString());
        }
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
    QMutexLocker locker(&m_mutex);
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
