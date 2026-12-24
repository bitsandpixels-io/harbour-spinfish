#pragma once

#include <QHash>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QQuickAsyncImageProvider>
#include <QString>
#include <QUrl>

#include <atomic>
#include <functional>
#include <memory>

namespace ma {

class IMaImageFetcher;

/**
 * @brief Non-blocking artwork provider ("image://ma/<encoded-spec>?size=256")
 *        with a 100 MB disk LRU cache and file:// export for Amber.Mpris.
 */
class MaImageProvider : public QQuickAsyncImageProvider
{
public:
    static constexpr qint64 kMaxCacheBytes = 100LL * 1024LL * 1024LL;
    static constexpr qint64 kEvictTargetBytes = 85LL * 1024LL * 1024LL;

    explicit MaImageProvider(IMaImageFetcher *fetcher);
    ~MaImageProvider() override;

    /** @brief Marks provider dead and wipes token before QQmlEngine destroys it. */
    void invalidate();

    /** @brief Updates server base URL and auth token used to resolve relative /imageproxy paths. */
    void setServerConfig(const QUrl &serverBaseUrl, const QString &accessToken);

    /** @brief Entry point invoked by QML Image elements on image://ma/<id>. */
    QQuickImageResponse *requestImageResponse(const QString &id,
                                              const QSize &requestedSize) override;

    /** @brief Returns a local file:// URL if cached on disk (and bumps mtime for LRU). */
    QString cachedFilePath(const QString &imageKey) const;

    /** @brief Downloads & caches artwork asynchronously so MPRIS/lockscreen can read a file:// URL. */
    void prefetchArtwork(const QString &imageKey, const std::function<void(const QString &fileUrl)> &onReady);
    qint64 cacheUsageBytes() const;
    void clearCache();

    /** @brief Resolves a relative MA imageproxy path or external URL into a fetchable QUrl. */
    QUrl resolveArtworkUrl(const QString &imageKey, const QSize &requestedSize) const;
    QString cacheFileForKey(const QString &canonicalKey) const;

private:
    friend class MaImageResponse;
    using FetchWaiter = std::function<void(const QByteArray &data, const QString &error)>;

    void fetchOrJoinArtwork(const QUrl &resolvedUrl,
                            const QString &cachePath,
                            FetchWaiter waiter);
    QByteArray readFromDiskCache(const QString &cachePath) const;
    void writeToDiskCache(const QString &cachePath, const QByteArray &bytes);
    void evictIfNeededLocked();

    IMaImageFetcher *m_fetcher = nullptr;
    std::shared_ptr<std::atomic<bool>> m_alive;
    mutable QMutex m_mutex;
    QUrl m_serverBaseUrl;
    QString m_accessToken;
    QString m_cacheDir;
    QHash<QString, QList<FetchWaiter>> m_inFlightFetches;
};

} // namespace ma
