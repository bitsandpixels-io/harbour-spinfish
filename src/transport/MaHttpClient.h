#pragma once

#include "transport/IMaImageFetcher.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QSslError>
#include <QString>
#include <QUrl>

#include <functional>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

namespace ma {

class SettingsStore;
class WebRtcSession;

/**
 * @brief HTTP client for Music Assistant login (/auth/login) and artwork fetching.
 *
 * Implements IMaImageFetcher in a thread-safe manner so MaImageProvider can
 * invoke image fetches from QML worker threads while QNetworkAccessManager
 * stays pinned to MaHttpClient's affinity thread.
 */
class MaHttpClient : public QObject, public IMaImageFetcher
{
    Q_OBJECT

public:
    static constexpr qint64 kMaxArtworkBytes = 16LL * 1024LL * 1024LL;

    using LoginCallback = std::function<void(const QString &accessToken, const QString &error)>;

    explicit MaHttpClient(SettingsStore *settings, QObject *parent = nullptr);
    ~MaHttpClient() override;

    /** @brief Attaches the shared WebRTC session used for proxying webrtc:// artwork fetches. */
    void setWebRtcSession(WebRtcSession *session);

    /** @brief Authenticates via POST <baseUrl>/auth/login and returns an MA access token. */
    void login(const QUrl &baseUrl,
               const QString &username,
               const QString &password,
               LoginCallback callback);

    /** @brief Fetches artwork bytes safely from any thread (bounces onto MaHttpClient's QThread). */
    void fetchImage(const QUrl &url,
                    const QString &authToken,
                    const QUrl &serverBaseUrl,
                    ImageCallback callback) override;

    /** @brief True when candidate matches the MA server's scheme, host, and port (safe to send Bearer token). */
    static bool isSameServerOrigin(const QUrl &candidate, const QUrl &serverBaseUrl);

signals:
    void tlsCertificateUntrusted(const QString &hostPort,
                                 const QString &sha256Fingerprint,
                                 const QString &subjectInfo,
                                 const QString &errorSummary);

private slots:
    void startImageFetch(quint64 requestId,
                         const QUrl &url,
                         const QString &authToken,
                         const QUrl &serverBaseUrl);

private:
    bool handleSslErrors(QNetworkReply *reply, const QList<QSslError> &errors, bool emitPrompt);

    SettingsStore *m_settings = nullptr;
    WebRtcSession *m_webrtcSession = nullptr;
    std::unique_ptr<QNetworkAccessManager> m_nam;
    QMutex m_mutex;
    quint64 m_nextRequestId = 1;
    QHash<quint64, ImageCallback> m_pendingImageCallbacks;
};

} // namespace ma
