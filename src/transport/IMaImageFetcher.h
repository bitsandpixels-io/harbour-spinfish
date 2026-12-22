#pragma once

#include <QByteArray>
#include <QString>
#include <QUrl>

#include <functional>

namespace ma {

/**
 * @brief Abstract async HTTP image fetcher used by MaImageProvider.
 *
 * Implementations must be safe to call from QQuickAsyncImageProvider
 * worker threads.
 */
class IMaImageFetcher
{
public:
    using ImageCallback = std::function<void(const QByteArray &data, const QString &error)>;

    virtual ~IMaImageFetcher() = default;

    virtual void fetchImage(const QUrl &url,
                            const QString &authToken,
                            const QUrl &serverBaseUrl,
                            ImageCallback callback) = 0;
};

} // namespace ma
