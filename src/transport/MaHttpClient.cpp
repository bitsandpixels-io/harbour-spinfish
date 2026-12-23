#include "transport/MaHttpClient.h"

#include "AppVersion.h"
#include "app/SettingsStore.h"
#include "transport/TlsUtils.h"
#include "transport/WebRtcSession.h"
#include "transport/WebRtcUtils.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QThread>

namespace ma {

namespace {
constexpr auto kUserAgent = "harbour-music-assistant/" APP_VERSION;
} // namespace

MaHttpClient::MaHttpClient(SettingsStore *settings, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_nam(new QNetworkAccessManager(this))
{
}

MaHttpClient::~MaHttpClient() = default;

void MaHttpClient::setWebRtcSession(WebRtcSession *session)
{
    m_webrtcSession = session;
}

void MaHttpClient::login(const QUrl &baseUrl,
                         const QString &username,
                         const QString &password,
                         LoginCallback callback)
{
    if (!baseUrl.isValid()) {
        callback(QString(), tr("Invalid server URL"));
        return;
    }

    QUrl loginUrl = baseUrl;
    QString path = loginUrl.path();
    while (path.endsWith(QLatin1Char('/'))) {
        path.chop(1);
    }
    loginUrl.setPath(path + QStringLiteral("/auth/login"));

    // Disable redirects on login/artwork requests so a rogue 302 can never bounce
    // credentials or our Bearer token off-origin.
    QNetworkRequest req(loginUrl);
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("User-Agent", kUserAgent);
    req.setAttribute(QNetworkRequest::FollowRedirectsAttribute, false);

    QJsonObject credentials;
    credentials.insert(QStringLiteral("username"), username);
    credentials.insert(QStringLiteral("password"), password);

    QJsonObject body;
    body.insert(QStringLiteral("provider_id"), QStringLiteral("builtin"));
    body.insert(QStringLiteral("credentials"), credentials);
    body.insert(QStringLiteral("device_name"), QStringLiteral("harbour-music-assistant"));
    const QByteArray payload = QJsonDocument(body).toJson(QJsonDocument::Compact);

    QNetworkReply *reply = m_nam->post(req, payload);
    QPointer<MaHttpClient> guard(this);

    auto sslRejected = std::make_shared<bool>(false);
    connect(reply, &QNetworkReply::sslErrors, this,
            [guard, reply, sslRejected](const QList<QSslError> &errors) {
        if (!guard) {
            return;
        }
        if (!guard->handleSslErrors(reply, errors, true)) {
            *sslRejected = true;
            reply->abort();
        }
    });

    connect(reply, &QNetworkReply::finished, this, [reply, callback, sslRejected]() {
        const QByteArray responseData = reply->readAll();
        const QNetworkReply::NetworkError netErr = reply->error();
        const QString errStr = reply->errorString();
        const int statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();

        if (*sslRejected) {
            callback(QString(), tr("TLS certificate is not trusted"));
            return;
        }
        if (netErr != QNetworkReply::NoError && responseData.isEmpty()) {
            callback(QString(), errStr);
            return;
        }

        QJsonParseError parseErr;
        const QJsonDocument doc = QJsonDocument::fromJson(responseData, &parseErr);
        if (parseErr.error == QJsonParseError::NoError && doc.isObject()) {
            const QJsonObject obj = doc.object();
            QString token = obj.value(QStringLiteral("access_token")).toString();
            if (token.isEmpty()) {
                token = obj.value(QStringLiteral("token")).toString();
            }
            if (!token.isEmpty()) {
                callback(token, QString());
                return;
            }
            const QString detail = obj.value(QStringLiteral("detail")).toString();
            if (!detail.isEmpty()) {
                callback(QString(), detail);
                return;
            }
            const QString errorMsg = obj.value(QStringLiteral("error")).toString();
            if (!errorMsg.isEmpty()) {
                callback(QString(), errorMsg);
                return;
            }
            const QString message = obj.value(QStringLiteral("message")).toString();
            if (!message.isEmpty()) {
                callback(QString(), message);
                return;
            }
        }

        if (statusCode == 401 || statusCode == 403) {
            callback(QString(), tr("Invalid username or password"));
            return;
        }
        if (netErr != QNetworkReply::NoError) {
            callback(QString(), errStr);
            return;
        }
        callback(QString(), tr("Login response did not contain an access token"));
    });
}

void MaHttpClient::fetchImage(const QUrl &url,
                              const QString &authToken,
                              const QUrl &serverBaseUrl,
                              ImageCallback callback)
{
    quint64 id = 0;
    {
        QMutexLocker locker(&m_mutex);
        id = m_nextRequestId++;
        m_pendingImageCallbacks.insert(id, std::move(callback));
    }

    // QQuickAsyncImageProvider calls fetchImage() from QML's image loader threads,
    // while QNetworkAccessManager strictly belongs to MaHttpClient's thread. Hop over cleanly.
    if (QThread::currentThread() == thread()) {
        startImageFetch(id, url, authToken, serverBaseUrl);
    } else {
        QMetaObject::invokeMethod(this,
                                  "startImageFetch",
                                  Qt::QueuedConnection,
                                  Q_ARG(quint64, id),
                                  Q_ARG(QUrl, url),
                                  Q_ARG(QString, authToken),
                                  Q_ARG(QUrl, serverBaseUrl));
    }
}

void MaHttpClient::startImageFetch(quint64 requestId,
                                   const QUrl &url,
                                   const QString &authToken,
                                   const QUrl &serverBaseUrl)
{
    ImageCallback callback;
    {
        QMutexLocker locker(&m_mutex);
        callback = m_pendingImageCallbacks.take(requestId);
    }
    if (!callback) {
        return;
    }

    if (!url.isValid()) {
        callback(QByteArray(), tr("Invalid artwork URL"));
        return;
    }

    if (WebRtcUtils::isWebRtcUrl(url)) {
        if (!m_webrtcSession) {
            callback(QByteArray(), tr("WebRTC session is not available"));
            return;
        }
        QString pathWithQuery = url.path(QUrl::FullyEncoded);
        if (pathWithQuery.isEmpty()) {
            pathWithQuery = QStringLiteral("/");
        }
        if (url.hasQuery()) {
            pathWithQuery.append(QLatin1Char('?'));
            pathWithQuery.append(url.query(QUrl::FullyEncoded));
        }
        QMap<QString, QString> headers;
        if (!authToken.isEmpty()) {
            headers.insert(QStringLiteral("Authorization"),
                           QStringLiteral("Bearer ") + authToken);
        }
        m_webrtcSession->sendHttpRequest(
            QStringLiteral("GET"),
            pathWithQuery,
            headers,
            [callback](int statusCode,
                       const QMap<QString, QString> &,
                       const QByteArray &body,
                       const QString &error) {
                if (!error.isEmpty()) {
                    callback(QByteArray(), error);
                    return;
                }
                if (statusCode < 200 || statusCode >= 300) {
                    callback(QByteArray(),
                             tr("HTTP proxy returned status %1").arg(statusCode));
                    return;
                }
                if (body.isEmpty()) {
                    callback(QByteArray(), tr("Empty image response"));
                    return;
                }
                callback(body, QString());
            });
        return;
    }

    QNetworkRequest req(url);
    req.setRawHeader("User-Agent", kUserAgent);
    req.setAttribute(QNetworkRequest::FollowRedirectsAttribute, false);

    // Only attach the MA access token to our own server; third-party CDNs
    // (Spotify/Tidal/etc.) shouldn't get a free copy of our Bearer token.
    if (!authToken.isEmpty() && isSameServerOrigin(url, serverBaseUrl)) {
        req.setRawHeader("Authorization", QByteArray("Bearer ") + authToken.toUtf8());
    }

    QNetworkReply *reply = m_nam->get(req);
    QPointer<MaHttpClient> guard(this);
    auto buffer = std::make_shared<QByteArray>();
    auto sizeExceeded = std::make_shared<bool>(false);

    connect(reply, &QNetworkReply::sslErrors, this,
            [guard, reply](const QList<QSslError> &errors) {
        if (!guard) {
            return;
        }
        if (!guard->handleSslErrors(reply, errors, false)) {
            reply->abort();
        }
    });

    connect(reply, &QNetworkReply::metaDataChanged, this, [reply, sizeExceeded]() {
        const QVariant lenVar = reply->header(QNetworkRequest::ContentLengthHeader);
        if (lenVar.isValid() && lenVar.toLongLong() > kMaxArtworkBytes) {
            *sizeExceeded = true;
            reply->abort();
        }
    });

    connect(reply, &QNetworkReply::readyRead, this, [reply, buffer, sizeExceeded]() {
        if (*sizeExceeded) {
            return;
        }
        const qint64 avail = reply->bytesAvailable();
        if (avail <= 0) {
            return;
        }
        if (static_cast<qint64>(buffer->size()) + avail > kMaxArtworkBytes) {
            *sizeExceeded = true;
            buffer->clear();
            reply->abort();
            return;
        }
        buffer->append(reply->readAll());
    });

    connect(reply, &QNetworkReply::finished, this, [reply, callback, buffer, sizeExceeded]() {
        if (!*sizeExceeded && reply->bytesAvailable() > 0) {
            if (static_cast<qint64>(buffer->size()) + reply->bytesAvailable() > kMaxArtworkBytes) {
                *sizeExceeded = true;
                buffer->clear();
            } else {
                buffer->append(reply->readAll());
            }
        }
        const QNetworkReply::NetworkError netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (*sizeExceeded) {
            callback(QByteArray(), tr("Artwork exceeds maximum allowed size"));
            return;
        }
        if (netErr != QNetworkReply::NoError) {
            callback(QByteArray(), errStr);
            return;
        }
        if (buffer->isEmpty()) {
            callback(QByteArray(), tr("Empty image response"));
            return;
        }
        callback(*buffer, QString());
    });
}

bool MaHttpClient::handleSslErrors(QNetworkReply *reply,
                                   const QList<QSslError> &errors,
                                   bool emitPrompt)
{
    const QUrl url = reply->url();
    const QString hostPort = TlsUtils::hostPortKey(url);
    const QSslCertificate cert = TlsUtils::extractPeerCertificate(
        errors, reply->sslConfiguration().peerCertificate());
    const QString fingerprint = TlsUtils::sha256Fingerprint(cert);

    if (m_settings && !fingerprint.isEmpty()
        && m_settings->trustedCertFingerprint(hostPort) == fingerprint) {
        reply->ignoreSslErrors(errors);
        return true;
    }

    if (emitPrompt) {
        emit tlsCertificateUntrusted(hostPort,
                                     fingerprint,
                                     TlsUtils::formatCertSubject(cert),
                                     TlsUtils::summarizeSslErrors(errors));
    }
    return false;
}

bool MaHttpClient::isSameServerOrigin(const QUrl &candidate, const QUrl &serverBaseUrl)
{
    if (!candidate.isValid() || !serverBaseUrl.isValid()) {
        return false;
    }
    if (candidate.scheme().compare(serverBaseUrl.scheme(), Qt::CaseInsensitive) != 0) {
        return false;
    }
    if (candidate.host().compare(serverBaseUrl.host(), Qt::CaseInsensitive) != 0) {
        return false;
    }
    return TlsUtils::hostPortKey(candidate) == TlsUtils::hostPortKey(serverBaseUrl);
}

} // namespace ma
