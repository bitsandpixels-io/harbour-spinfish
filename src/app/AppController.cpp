#include "app/AppController.h"

#include "AppVersion.h"
#include "app/DebugLog.h"
#include "app/SecretStore.h"
#include "app/SettingsStore.h"
#include "ma/MaClient.h"
#include "ma/MaModels.h"
#include "ma/PlayerListModel.h"
#include "ma/QueueListModel.h"
#include "platform/BluetoothMonitor.h"
#include "platform/KeepAliveManager.h"
#include "platform/MprisAdapter.h"
#include "sendspin/SendspinPlayer.h"
#include "transport/DirectWsTransport.h"
#include "transport/MaHttpClient.h"
#include "transport/MaImageProvider.h"
#include "transport/MaTransportRouter.h"
#include "transport/MdnsDiscovery.h"
#include "transport/WebRtcSession.h"
#include "transport/WebRtcUtils.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QHostAddress>
#include <QJsonObject>
#include <QNetworkConfigurationManager>
#include <QPointer>
#include <QRunnable>
#include <QStringList>
#include <QThreadPool>
#include <QUrl>

namespace ma {

namespace {

class CacheSizeRunnable : public QRunnable
{
public:
    explicit CacheSizeRunnable(std::function<void()> fn)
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

void scrubQString(QString &s)
{
    // Scrub sensitive strings in-place before freeing; QString::clear() alone
    // can leave plaintext passwords sitting in heap memory until reused.
    s.fill(QChar(0));
    s.clear();
}

} // namespace

AppController::AppController(QObject *parent)
    : QObject(parent)
    , m_netConfig(new QNetworkConfigurationManager(this))
    , m_settings(new SettingsStore(this))
    , m_secrets(new SecretStore(this))
    , m_discovery(new MdnsDiscovery(this))
    , m_httpClient(new MaHttpClient(m_settings.get(), this))
    , m_wsTransport(new DirectWsTransport(m_settings.get(), this))
    , m_webrtcSession(new WebRtcSession(m_settings.get(), this))
    , m_transportRouter(new MaTransportRouter(m_wsTransport.get(), m_webrtcSession.get(), this))
    , m_maClient(new MaClient(m_transportRouter.get(), this))
    , m_playerModel(new PlayerListModel(m_maClient.get(), m_settings.get(), this))
    , m_queueModel(new QueueListModel(m_maClient.get(), m_playerModel.get(), this))
    , m_keepAlive(new KeepAliveManager(this))
    , m_sendspinPlayer(new SendspinPlayer(m_settings.get(), m_secrets.get(), this))
    , m_mprisAdapter(new MprisAdapter(m_playerModel.get(), m_maClient.get(), m_sendspinPlayer.get(), this))
    , m_bluetoothMonitor(new BluetoothMonitor(m_settings.get(), m_sendspinPlayer.get(), this))
{
    DebugLog::setJournalLoggingEnabled(m_settings->journalLoggingEnabled());

    // Give both HTTP and Sendspin access to the shared WebRTC PeerConnection
    // so remote artwork and audio ride along without opening extra connections.
    m_httpClient->setWebRtcSession(m_webrtcSession.get());
    m_sendspinPlayer->setWebRtcSession(m_webrtcSession.get());

    connect(m_playerModel.get(), &PlayerListModel::commandError,
            this, &AppController::actionNotification);
    connect(m_mprisAdapter.get(), &MprisAdapter::commandError,
            this, &AppController::actionNotification);
    connect(m_sendspinPlayer.get(), &SendspinPlayer::errorOccurred,
            this, &AppController::actionNotification);
    connect(m_sendspinPlayer.get(), &SendspinPlayer::playerRegistered,
            this, [this]() {
        if (!m_destroying && m_maClient && m_playerModel
            && m_maClient->state() == MaClient::ClientState::Ready
            && m_playerModel->localPlayerId().isEmpty()) {
            m_playerModel->refresh();
        }
    });
    connect(m_netConfig.get(), &QNetworkConfigurationManager::onlineStateChanged,
            m_wsTransport.get(), &DirectWsTransport::onOnlineStateChanged);
    connect(m_netConfig.get(), &QNetworkConfigurationManager::onlineStateChanged,
            m_webrtcSession.get(), &WebRtcSession::onOnlineStateChanged);
    connect(m_netConfig.get(), &QNetworkConfigurationManager::onlineStateChanged,
            m_sendspinPlayer.get(), &SendspinPlayer::onOnlineStateChanged);
    connect(m_sendspinPlayer.get(), &SendspinPlayer::playbackStateChanged,
            this, [this]() {
        if (!m_destroying && m_keepAlive && m_sendspinPlayer) {
            m_keepAlive->setActive(m_sendspinPlayer->playing());
        }
    });
    connect(m_sendspinPlayer.get(), &SendspinPlayer::interruptedBySystem,
            m_mprisAdapter.get(), &MprisAdapter::handlePause);
    // Keep Sendspin local volume aligned with whatever the user sees in the UI.
    connect(m_sendspinPlayer.get(), &SendspinPlayer::localVolumeSyncRequested,
            this, [this](int volumePercent) {
        if (m_destroying || !m_playerModel || !m_maClient) {
            return;
        }
        const QString localId = m_playerModel->localPlayerId();
        if (!localId.isEmpty()
            && m_maClient->state() == MaClient::ClientState::Ready
            && m_playerModel->volumeForPlayer(localId) != volumePercent) {
            m_playerModel->setVolume(localId, volumePercent);
        }
    });
    connect(m_bluetoothMonitor.get(), &BluetoothMonitor::autoPauseRequested,
            this, [this]() {
        if (!m_destroying && m_mprisAdapter
            && m_mprisAdapter->playbackStatus() == MprisAdapter::Playing) {
            m_mprisAdapter->handlePause();
        }
    });
    connect(m_maClient.get(), &MaClient::stateChanged,
            this, &AppController::onClientStateChanged);
    connect(m_maClient.get(), &MaClient::serverInfoChanged,
            this, &AppController::serverInfoChanged);
    connect(m_maClient.get(), &MaClient::authenticated,
            this, &AppController::onAuthenticated);
    connect(m_maClient.get(), &MaClient::authenticationFailed,
            this, &AppController::onAuthenticationFailed);
    connect(m_maClient.get(), &MaClient::schemaTooOld,
            this, &AppController::onSchemaTooOld);

    connect(m_transportRouter.get(), &IMaTransport::tlsCertificateUntrusted,
            this, &AppController::onUntrustedTls);
    connect(m_sendspinPlayer.get(), &SendspinPlayer::tlsCertificateUntrusted,
            this, &AppController::onUntrustedTls);
    connect(m_httpClient.get(), &MaHttpClient::tlsCertificateUntrusted,
            this, &AppController::onUntrustedTls);

    if (auto *guiApp = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(guiApp, &QGuiApplication::applicationStateChanged,
                this, [this](Qt::ApplicationState state) {
            const bool active = (state == Qt::ApplicationActive);
            if (m_playerModel) {
                m_playerModel->setUiActive(active);
            }
            if (m_sendspinPlayer) {
                m_sendspinPlayer->setAppActive(active);
            }
            if (active) {
                if (m_wsTransport) {
                    m_wsTransport->onAppActivated();
                }
                if (m_webrtcSession) {
                    m_webrtcSession->onAppActivated();
                }
            }
        });
    }
}

AppController::~AppController()
{
    m_destroying = true;
    clearPendingSecrets();
    if (m_sendspinPlayer) {
        m_sendspinPlayer->disconnectSession();
    }
    if (m_keepAlive) {
        m_keepAlive->setActive(false);
    }
    if (m_maClient) {
        m_maClient->disconnectFromServer();
    }
}

void AppController::setImageProvider(MaImageProvider *provider)
{
    m_imageProvider = provider;
    m_mprisAdapter->setImageProvider(provider);
    if (provider) {
        refreshArtworkCacheBytes();
    }
}

MaHttpClient *AppController::httpClient() const
{
    return m_httpClient.get();
}

MaClient *AppController::maClient() const
{
    return m_maClient.get();
}

PlayerListModel *AppController::playerModel() const
{
    return m_playerModel.get();
}

QueueListModel *AppController::queueModel() const
{
    return m_queueModel.get();
}

MprisAdapter *AppController::mprisAdapter() const
{
    return m_mprisAdapter.get();
}

SendspinPlayer *AppController::sendspinPlayer() const
{
    return m_sendspinPlayer.get();
}

BluetoothMonitor *AppController::bluetoothMonitor() const
{
    return m_bluetoothMonitor.get();
}

QString AppController::sendspinClientName() const
{
    return m_settings->clientName();
}

void AppController::setSendspinClientName(const QString &name)
{
    if (m_settings->clientName() != name.trimmed()) {
        m_settings->setClientName(name);
        emit sendspinSettingsChanged();
    }
}

QString AppController::sendspinMode() const
{
    return m_settings->sendspinMode();
}

void AppController::setSendspinMode(const QString &mode)
{
    if (m_settings->sendspinMode() != mode) {
        m_settings->setSendspinMode(mode);
        emit sendspinSettingsChanged();
    }
}

QString AppController::preferredCodec() const
{
    return m_settings->preferredCodec();
}

void AppController::setPreferredCodec(const QString &codec)
{
    if (m_settings->preferredCodec() != codec) {
        m_settings->setPreferredCodec(codec);
        emit sendspinSettingsChanged();
    }
}

bool AppController::allow24BitAudio() const
{
    return m_settings->allow24BitAudio();
}

void AppController::setAllow24BitAudio(bool allow)
{
    if (m_settings->allow24BitAudio() != allow) {
        m_settings->setAllow24BitAudio(allow);
        emit sendspinSettingsChanged();
    }
}

int AppController::bufferMs() const
{
    return m_settings->bufferMs();
}

void AppController::setBufferMs(int ms)
{
    const int clamped = qBound(80, ms, 2000);
    if (m_settings->bufferMs() != clamped) {
        m_settings->setBufferMs(clamped);
        if (m_sendspinPlayer) {
            m_sendspinPlayer->updateBufferTargetMs(clamped);
        }
        emit sendspinSettingsChanged();
    }
}

SettingsStore *AppController::settingsStore() const
{
    return m_settings.get();
}

SecretStore *AppController::secretStore() const
{
    return m_secrets.get();
}

MdnsDiscovery *AppController::discovery() const
{
    return m_discovery.get();
}

bool AppController::busy() const
{
    return m_busy;
}

bool AppController::connected() const
{
    return m_connected;
}

QString AppController::serverUrl() const
{
    return m_serverUrl;
}

QString AppController::signalingUrl() const
{
    return m_settings->signalingUrl();
}

void AppController::setSignalingUrl(const QString &url)
{
    const QString trimmed = url.trimmed();
    const QString effective = trimmed.isEmpty()
                                  ? QString::fromLatin1(WebRtcSession::kDefaultSignalingUrl)
                                  : trimmed;
    if (m_settings->signalingUrl() != effective) {
        m_settings->setSignalingUrl(effective);
        emit signalingUrlChanged();
    }
}

QString AppController::serverVersion() const
{
    return m_maClient->serverVersion();
}

int AppController::schemaVersion() const
{
    return m_maClient->schemaVersion();
}

QString AppController::serverId() const
{
    return m_maClient->serverId();
}

QString AppController::statusText() const
{
    return m_statusText;
}

QString AppController::errorMessage() const
{
    return m_errorMessage;
}

QString AppController::pendingTlsHostPort() const
{
    return m_pendingTlsHostPort;
}

QString AppController::pendingTlsFingerprint() const
{
    return m_pendingTlsFingerprint;
}

QString AppController::pendingTlsSubject() const
{
    return m_pendingTlsSubject;
}

QString AppController::pendingTlsErrorSummary() const
{
    return m_pendingTlsErrorSummary;
}

QUrl AppController::normalizeServerUrl(const QString &rawUrl)
{
    QString trimmed = rawUrl.trimmed();
    if (trimmed.isEmpty()) {
        return QUrl();
    }
    // Check Remote ID / webrtc:// before assuming http://, otherwise a bare
    // 26-char Remote ID would turn into http://<remoteId> and puzzle everyone.
    if (WebRtcUtils::isWebRtcUrlString(trimmed)) {
        return WebRtcUtils::makeWebRtcUrl(trimmed);
    }
    const QString asRemoteId = WebRtcUtils::normalizeRemoteId(trimmed);
    if (!asRemoteId.isEmpty()) {
        return WebRtcUtils::makeWebRtcUrl(asRemoteId);
    }
    if (!trimmed.contains(QStringLiteral("://"))) {
        trimmed.prepend(QStringLiteral("http://"));
    }
    QUrl url(trimmed);
    // Reject embedded user:pass@ credentials so they never leak into logs or QSettings.
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty()) {
        return QUrl();
    }
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("ws")) {
        url.setScheme(QStringLiteral("http"));
    } else if (scheme == QLatin1String("wss")) {
        url.setScheme(QStringLiteral("https"));
    } else if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return QUrl();
    }
    return url;
}

bool AppController::isCleartextRemoteUrl(const QString &rawUrl) const
{
    const QUrl url = normalizeServerUrl(rawUrl);
    if (!url.isValid() || url.scheme().toLower() != QLatin1String("http")) {
        return false;
    }
    const QString host = url.host().trimmed().toLower();
    if (host == QLatin1String("localhost") || host.endsWith(QLatin1String(".local"))) {
        return false;
    }
    const QHostAddress addr(host);
    if (addr.isNull()) {
        // Non-local domain name over plain HTTP
        return true;
    }
    if (addr.isLoopback()) {
        return false;
    }
    if (addr.protocol() == QAbstractSocket::IPv4Protocol) {
        const quint32 ip = addr.toIPv4Address();
        if ((ip & 0xFF000000U) == 0x0A000000U) return false; // 10.0.0.0/8
        if ((ip & 0xFFF00000U) == 0xAC100000U) return false; // 172.16.0.0/12
        if ((ip & 0xFFFF0000U) == 0xC0A80000U) return false; // 192.168.0.0/16
        if ((ip & 0xFFFF0000U) == 0xA9FE0000U) return false; // 169.254.0.0/16
        return true;
    }
    if (addr.protocol() == QAbstractSocket::IPv6Protocol) {
        const Q_IPV6ADDR b = addr.toIPv6Address();
        if ((b[0] & 0xFE) == 0xFC) return false; // fc00::/7 ULA
        if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) return false; // fe80::/10 link-local
        return true;
    }
    return true;
}

bool AppController::isValidRemoteId(const QString &raw) const
{
    return !WebRtcUtils::normalizeRemoteId(raw).isEmpty();
}

QString AppController::makeWebRtcUrl(const QString &remoteId) const
{
    return WebRtcUtils::makeWebRtcUrl(remoteId).toString();
}

bool AppController::isWebRtcUrl(const QString &rawUrl) const
{
    return WebRtcUtils::isWebRtcUrl(normalizeServerUrl(rawUrl));
}

void AppController::initialize()
{
    if (m_initialized) {
        return;
    }
    m_initialized = true;
    m_serverUrl = m_settings->serverUrl();
    emit serverInfoChanged();

    qCDebug(lcSpinfishApp) << "Initializing AppController, savedUrlPresent="
                           << !m_serverUrl.isEmpty();

    m_discovery->startDiscovery();
    setBusy(true);
    setStatusText(tr("Checking saved credentials..."));

    QPointer<AppController> guard(this);
    m_secrets->loadCredentials([guard](const QString &savedUrl,
                                       const QString &savedToken,
                                       const QString &error) {
        if (!guard) {
            return;
        }
        if (!error.isEmpty()) {
            guard->setErrorMessage(error);
            emit guard->actionNotification(error);
        }
        const QString effectiveUrl = !savedUrl.isEmpty() ? savedUrl : guard->m_settings->serverUrl();
        if (!effectiveUrl.isEmpty()) {
            guard->m_serverUrl = effectiveUrl;
            emit guard->serverInfoChanged();
        }
        if (!effectiveUrl.isEmpty() && !savedToken.isEmpty()) {
            const QUrl baseUrl = normalizeServerUrl(effectiveUrl);
            if (baseUrl.isValid()) {
                guard->startWsConnection(baseUrl, savedToken, false);
                return;
            }
        }
        guard->setBusy(false);
        guard->setStatusText(QString());
    });
}

void AppController::connectWithCredentials(const QString &rawUrl,
                                           const QString &username,
                                           const QString &password)
{
    const QUrl baseUrl = normalizeServerUrl(rawUrl);
    if (!baseUrl.isValid()) {
        setErrorMessage(tr("Please enter a valid http(s) server URL."));
        return;
    }
    if (username.trimmed().isEmpty() || password.isEmpty()) {
        setErrorMessage(tr("Please enter both username and password."));
        return;
    }

    m_serverUrl = baseUrl.toString();
    emit serverInfoChanged();
    setErrorMessage(QString());
    setBusy(true);
    setStatusText(tr("Signing in..."));
    qCDebug(lcSpinfishApp) << "Connecting with credentials to" << baseUrl.scheme() << baseUrl.host() << baseUrl.port();

    m_pendingRetryMode = PendingRetryMode::PasswordLogin;
    m_pendingRetryUrl = baseUrl;
    m_pendingRetryUser = username.trimmed();
    m_pendingRetryPassword = password;
    scrubQString(m_pendingRetryToken);

    if (WebRtcUtils::isWebRtcUrl(baseUrl)) {
        // WebRTC connections have no direct HTTP origin for POST /auth/login, and
        // gateway.py's http-proxy-request doesn't forward POST bodies—so we log in
        // directly over the ma-api DataChannel via the "auth/login" RPC command.
        m_persistPendingToken = true;
        m_settings->setServerUrl(baseUrl.toString());
        if (m_imageProvider) {
            m_imageProvider->setServerConfig(baseUrl, QString());
        }
        setStatusText(tr("Connecting via WebRTC to %1...").arg(baseUrl.host()));
        m_maClient->connectAndLogin(baseUrl, m_pendingRetryUser, password);
        return;
    }

    QPointer<AppController> guard(this);
    m_httpClient->login(baseUrl, m_pendingRetryUser, password,
                        [guard, baseUrl](const QString &token, const QString &error) {
        if (!guard) {
            return;
        }
        if (!error.isEmpty()) {
            // Keep pending secrets around if we paused for a TLS trust prompt so
            // trustPendingCertificate() can seamlessly retry without re-typing passwords.
            if (guard->m_pendingTlsHostPort.isEmpty()) {
                guard->clearPendingSecrets();
            }
            guard->setBusy(false);
            guard->setStatusText(QString());
            guard->setErrorMessage(error);
            return;
        }
        guard->clearPendingSecrets();
        guard->startWsConnection(baseUrl, token, true);
    });
}

void AppController::connectWithToken(const QString &rawUrl, const QString &token)
{
    const QUrl baseUrl = normalizeServerUrl(rawUrl);
    if (!baseUrl.isValid()) {
        setErrorMessage(tr("Please enter a valid http(s) server URL."));
        return;
    }
    const QString trimmedToken = token.trimmed();
    if (trimmedToken.isEmpty()) {
        setErrorMessage(tr("Please enter an access token."));
        return;
    }

    m_serverUrl = baseUrl.toString();
    emit serverInfoChanged();
    setErrorMessage(QString());
    setBusy(true);
    setStatusText(tr("Connecting..."));
    qCDebug(lcSpinfishApp) << "Connecting with token to" << baseUrl.scheme() << baseUrl.host() << baseUrl.port();

    m_pendingRetryMode = PendingRetryMode::TokenConnect;
    m_pendingRetryUrl = baseUrl;
    m_pendingRetryToken = trimmedToken;
    m_pendingRetryUser.clear();
    scrubQString(m_pendingRetryPassword);

    startWsConnection(baseUrl, trimmedToken, true);
}

void AppController::startWsConnection(const QUrl &baseUrl, const QString &token, bool persistOnSuccess)
{
    m_persistPendingToken = persistOnSuccess;
    m_settings->setServerUrl(baseUrl.toString());
    if (m_imageProvider) {
        m_imageProvider->setServerConfig(baseUrl, token);
    }
    setBusy(true);
    setErrorMessage(QString());
    setStatusText(tr("Connecting to %1...").arg(baseUrl.host()));
    m_maClient->connectAndAuthenticate(baseUrl, token);
}

void AppController::trustPendingCertificate()
{
    const QString acceptedHostPort = m_pendingTlsHostPort;
    if (!acceptedHostPort.isEmpty() && !m_pendingTlsFingerprint.isEmpty()) {
        m_settings->setTrustedCertFingerprint(acceptedHostPort, m_pendingTlsFingerprint);
    }
    const PendingRetryMode mode = m_pendingRetryMode;
    const QUrl url = m_pendingRetryUrl;
    const QString user = m_pendingRetryUser;
    const QString password = m_pendingRetryPassword;
    const QString token = m_pendingRetryToken;

    m_pendingTlsHostPort.clear();
    m_pendingTlsFingerprint.clear();
    m_pendingTlsSubject.clear();
    m_pendingTlsErrorSummary.clear();
    emit pendingTlsChanged();

    if (mode == PendingRetryMode::PasswordLogin) {
        connectWithCredentials(url.toString(), user, password);
    } else if (mode == PendingRetryMode::TokenConnect) {
        connectWithToken(url.toString(), token);
    } else if (m_connected && m_sendspinPlayer) {
        m_sendspinPlayer->reconnect();
    }

    advanceTlsPromptQueue();
}

void AppController::rejectPendingCertificate()
{
    clearPendingSecrets();
    m_tlsQueue.clear();
    m_pendingTlsHostPort.clear();
    m_pendingTlsFingerprint.clear();
    m_pendingTlsSubject.clear();
    m_pendingTlsErrorSummary.clear();
    emit pendingTlsChanged();

    setBusy(false);
    setStatusText(QString());
    setErrorMessage(tr("TLS certificate rejected."));
}

void AppController::disconnectAndLogout()
{
    clearPendingSecrets();
    m_tlsQueue.clear();
    m_pendingTlsHostPort.clear();
    m_pendingTlsFingerprint.clear();
    m_pendingTlsSubject.clear();
    m_pendingTlsErrorSummary.clear();
    emit pendingTlsChanged();

    m_sendspinPlayer->disconnectSession();
    m_keepAlive->setActive(false);
    m_maClient->disconnectFromServer();
    m_playerModel->clear();
    if (m_imageProvider) {
        m_imageProvider->setServerConfig(QUrl(), QString());
    }
    QPointer<AppController> guard(this);
    m_secrets->clearCredentials([guard](bool ok, const QString &err) {
        if (!guard) {
            return;
        }
        if (!ok && !err.isEmpty()) {
            emit guard->actionNotification(
                tr("Failed to clear saved credentials: %1").arg(err));
        }
    });
    if (m_connected) {
        m_connected = false;
        emit connectedChanged();
    }
    setBusy(false);
    setStatusText(QString());
    setErrorMessage(QString());
    qCInfo(lcSpinfishApp) << "Disconnected and logged out";

    m_discovery->startDiscovery();
}

QString AppController::artworkImageSource(const QString &imageKey) const
{
    if (imageKey.trimmed().isEmpty()) {
        return QString();
    }
    return QStringLiteral("image://ma/") + QString::fromUtf8(QUrl::toPercentEncoding(imageKey.trimmed()));
}

QString AppController::cachedArtworkFileUrl(const QString &imageKey) const
{
    return m_imageProvider ? m_imageProvider->cachedFilePath(imageKey) : QString();
}

qint64 AppController::artworkCacheBytes() const
{
    return m_cachedArtworkBytes;
}

void AppController::refreshArtworkCacheBytes()
{
    if (!m_imageProvider) {
        return;
    }
    MaImageProvider *provider = m_imageProvider;
    QPointer<AppController> guard(this);
    QThreadPool::globalInstance()->start(new CacheSizeRunnable([guard, provider]() {
        if (!guard || guard->m_imageProvider != provider) {
            return;
        }
        const qint64 bytes = provider->cacheUsageBytes();
        QMetaObject::invokeMethod(guard,
                                  "onArtworkCacheBytesComputed",
                                  Qt::QueuedConnection,
                                  Q_ARG(qint64, bytes));
    }));
}

void AppController::onArtworkCacheBytesComputed(qint64 bytes)
{
    if (m_cachedArtworkBytes == bytes) {
        return;
    }
    m_cachedArtworkBytes = bytes;
    emit artworkCacheBytesChanged();
}

void AppController::clearArtworkCache()
{
    if (m_imageProvider) {
        m_imageProvider->clearCache();
        if (m_cachedArtworkBytes != 0) {
            m_cachedArtworkBytes = 0;
            emit artworkCacheBytesChanged();
        }
    }
}

void AppController::clearTrustedCertificates()
{
    m_settings->clearAllTrustedCerts();
    qCInfo(lcSpinfishApp) << "Trusted TLS certificates cleared";
    emit actionNotification(tr("Trusted TLS certificates cleared."));
}

void AppController::clearStoredSecrets()
{
    qCInfo(lcSpinfishApp) << "Clearing all previously stored secrets";
    clearPendingSecrets();
    m_tlsQueue.clear();
    m_pendingTlsHostPort.clear();
    m_pendingTlsFingerprint.clear();
    m_pendingTlsSubject.clear();
    m_pendingTlsErrorSummary.clear();
    emit pendingTlsChanged();

    m_sendspinPlayer->disconnectSession();
    m_sendspinPlayer->clearDirectKeyState();
    m_keepAlive->setActive(false);
    m_maClient->disconnectFromServer();
    m_playerModel->clear();
    if (m_imageProvider) {
        m_imageProvider->setServerConfig(QUrl(), QString());
    }

    m_settings->setServerUrl(QString());
    if (!m_serverUrl.isEmpty()) {
        m_serverUrl.clear();
        emit serverInfoChanged();
    }

    if (m_connected) {
        m_connected = false;
        emit connectedChanged();
    }
    setBusy(false);
    setStatusText(QString());
    setErrorMessage(QString());

    QPointer<AppController> guard(this);
    m_secrets->clearAllSecrets([guard](bool ok, const QString &err) {
        if (!guard) {
            return;
        }
        if (ok) {
            emit guard->actionNotification(tr("Stored secrets cleared."));
        } else {
            emit guard->actionNotification(
                tr("Failed to clear stored secrets: %1").arg(err));
        }
    });
    m_discovery->startDiscovery();
}

bool AppController::journalLoggingEnabled() const
{
    return DebugLog::isJournalLoggingEnabled();
}

void AppController::setJournalLoggingEnabled(bool enabled)
{
    const bool current = DebugLog::isJournalLoggingEnabled();
    if (m_settings->journalLoggingEnabled() != enabled) {
        m_settings->setJournalLoggingEnabled(enabled);
    }
    if (current != enabled) {
        DebugLog::setJournalLoggingEnabled(enabled);
        emit journalLoggingEnabledChanged();
    }
}

QVariantMap AppController::diagnostics() const
{
    return m_diagnostics;
}

void AppController::refreshDiagnostics()
{
    QVariantMap diag;

    const bool online = m_netConfig ? m_netConfig->isOnline() : true;
    const bool isWebRtc = m_transportRouter && m_transportRouter->isWebRtcActive();
    const QString apiState = m_maClient ? m_maClient->stateLabel() : QStringLiteral("Unknown");
    const int lastRpcMs = m_maClient ? m_maClient->lastRpcLatencyMs() : -1;
    const int avgRpcMs = m_maClient ? m_maClient->avgRpcLatencyMs() : -1;
    const quint64 rpcTimeouts = m_maClient ? m_maClient->totalCommandTimeouts() : 0;
    const quint64 rpcErrors = m_maClient ? m_maClient->totalCommandErrors() : 0;

    QString transportType = QStringLiteral("Disconnected");
    if (m_maClient && m_maClient->state() != MaClient::ClientState::Disconnected) {
        if (isWebRtc) {
            transportType = QStringLiteral("WebRTC");
        } else {
            const QString scheme = m_maClient->serverBaseUrl().scheme().toLower();
            transportType = (scheme == QLatin1String("https") || scheme == QLatin1String("wss"))
                                ? QStringLiteral("WSS (TLS)")
                                : QStringLiteral("WS (Direct)");
        }
    }

    QString lastError = m_errorMessage;
    if (lastError.isEmpty() && m_maClient && !m_maClient->lastError().isEmpty()) {
        lastError = m_maClient->lastError();
    }
    if (lastError.isEmpty() && !isWebRtc && m_wsTransport && !m_wsTransport->lastErrorString().isEmpty()) {
        lastError = m_wsTransport->lastErrorString();
    }

    diag.insert(QStringLiteral("online"), online);
    diag.insert(QStringLiteral("connected"), m_connected);
    diag.insert(QStringLiteral("transportType"), transportType);
    diag.insert(QStringLiteral("serverUrl"), m_serverUrl);
    diag.insert(QStringLiteral("serverVersion"), serverVersion());
    diag.insert(QStringLiteral("schemaVersion"), schemaVersion());
    diag.insert(QStringLiteral("serverId"), serverId());
    diag.insert(QStringLiteral("apiState"), apiState);
    diag.insert(QStringLiteral("lastRpcLatencyMs"), lastRpcMs);
    diag.insert(QStringLiteral("avgRpcLatencyMs"), avgRpcMs);
    diag.insert(QStringLiteral("pendingRpcCalls"), m_maClient ? m_maClient->pendingCallCount() : 0);
    diag.insert(QStringLiteral("totalRpcCalls"), static_cast<qulonglong>(m_maClient ? m_maClient->totalCommandsSent() : 0));
    diag.insert(QStringLiteral("rpcTimeouts"), static_cast<qulonglong>(rpcTimeouts));
    diag.insert(QStringLiteral("rpcErrors"), static_cast<qulonglong>(rpcErrors));
    diag.insert(QStringLiteral("wsReconnects"), m_wsTransport ? m_wsTransport->reconnectCount() : 0);
    diag.insert(QStringLiteral("lastError"), lastError);

    const QVariantMap webrtc = m_webrtcSession ? m_webrtcSession->diagnosticsInfo() : QVariantMap();
    diag.insert(QStringLiteral("webrtcActive"), webrtc.value(QStringLiteral("active"), false));
    diag.insert(QStringLiteral("remoteId"), webrtc.value(QStringLiteral("remoteId")).toString());
    diag.insert(QStringLiteral("signalingUrl"), webrtc.value(QStringLiteral("signalingUrl")).toString());
    diag.insert(QStringLiteral("signalingState"), webrtc.value(QStringLiteral("signalingState"), QStringLiteral("Disconnected")));
    diag.insert(QStringLiteral("peerState"), webrtc.value(QStringLiteral("peerState"), QStringLiteral("None")));
    diag.insert(QStringLiteral("iceState"), webrtc.value(QStringLiteral("iceState"), QStringLiteral("None")));
    diag.insert(QStringLiteral("gatheringState"), webrtc.value(QStringLiteral("gatheringState"), QStringLiteral("None")));
    diag.insert(QStringLiteral("candidatePair"), webrtc.value(QStringLiteral("candidatePair")).toString());
    diag.insert(QStringLiteral("webrtcRttMs"), webrtc.value(QStringLiteral("rttMs"), -1));
    diag.insert(QStringLiteral("webrtcBytesSent"), webrtc.value(QStringLiteral("bytesSent"), 0));
    diag.insert(QStringLiteral("webrtcBytesReceived"), webrtc.value(QStringLiteral("bytesReceived"), 0));
    diag.insert(QStringLiteral("apiChannelOpen"), webrtc.value(QStringLiteral("apiChannelOpen"), false));
    diag.insert(QStringLiteral("httpProxyChannelOpen"), webrtc.value(QStringLiteral("httpProxyChannelOpen"), false));
    diag.insert(QStringLiteral("sendspinChannelOpen"), webrtc.value(QStringLiteral("sendspinChannelOpen"), false));
    diag.insert(QStringLiteral("webrtcReconnects"), webrtc.value(QStringLiteral("reconnectCount"), 0));
    if (lastError.isEmpty() && !webrtc.value(QStringLiteral("lastError")).toString().isEmpty()) {
        diag.insert(QStringLiteral("lastError"), webrtc.value(QStringLiteral("lastError")).toString());
    }

    const QVariantMap sp = m_sendspinPlayer ? m_sendspinPlayer->diagnosticsInfo() : QVariantMap();
    const bool spEnabled = sp.value(QStringLiteral("enabled"), false).toBool();
    const bool spConnected = sp.value(QStringLiteral("connected"), false).toBool();
    const bool clockSynced = sp.value(QStringLiteral("clockSynchronized"), false).toBool();
    const int clockRttMs = sp.value(QStringLiteral("clockRttMs"), 0).toInt();
    const int bufferedMs = sp.value(QStringLiteral("bufferedMs"), 0).toInt();
    const double jitterDriftMs = sp.value(QStringLiteral("jitterDriftMs"), 0.0).toDouble();
    const qulonglong underruns = sp.value(QStringLiteral("underruns"), 0).toULongLong();
    const qulonglong hardResyncs = sp.value(QStringLiteral("hardResyncs"), 0).toULongLong();

    diag.insert(QStringLiteral("sendspinEnabled"), spEnabled);
    diag.insert(QStringLiteral("sendspinConnected"), spConnected);
    diag.insert(QStringLiteral("sendspinPlaying"), sp.value(QStringLiteral("playing"), false));
    diag.insert(QStringLiteral("streamActive"), sp.value(QStringLiteral("streamActive"), false));
    diag.insert(QStringLiteral("sendspinStatus"), sp.value(QStringLiteral("statusText")).toString());
    diag.insert(QStringLiteral("sendspinMode"), sp.value(QStringLiteral("modeLabel")).toString());
    diag.insert(QStringLiteral("sendspinEndpoint"), sp.value(QStringLiteral("endpointUrl")).toString());
    diag.insert(QStringLiteral("codecBadge"), sp.value(QStringLiteral("codecBadge")).toString());
    diag.insert(QStringLiteral("headerFormat"), sp.value(QStringLiteral("headerFormat")).toString());
    diag.insert(QStringLiteral("sendspinReconnects"), sp.value(QStringLiteral("reconnectCount"), 0));
    diag.insert(QStringLiteral("unansweredPings"), sp.value(QStringLiteral("unansweredPings"), 0));

    diag.insert(QStringLiteral("clockSynchronized"), clockSynced);
    diag.insert(QStringLiteral("clockSource"), sp.value(QStringLiteral("clockSource")).toString());
    diag.insert(QStringLiteral("clockRttMs"), clockRttMs);
    diag.insert(QStringLiteral("clockMinRttMs"), sp.value(QStringLiteral("clockMinRttMs"), 0));
    diag.insert(QStringLiteral("clockMedianRttMs"), sp.value(QStringLiteral("clockMedianRttMs"), 0));
    diag.insert(QStringLiteral("clockOffsetMs"), sp.value(QStringLiteral("clockOffsetMs"), 0));
    diag.insert(QStringLiteral("clockDriftPpm"), sp.value(QStringLiteral("clockDriftPpm"), 0.0));
    diag.insert(QStringLiteral("clockSamples"), sp.value(QStringLiteral("clockSamples"), 0));
    diag.insert(QStringLiteral("clockRejectedSamples"), sp.value(QStringLiteral("clockRejectedSamples"), 0));

    diag.insert(QStringLiteral("bufferedMs"), bufferedMs);
    diag.insert(QStringLiteral("targetBufferMs"), sp.value(QStringLiteral("targetBufferMs"), 250));
    diag.insert(QStringLiteral("btSyncOffsetMs"), sp.value(QStringLiteral("btSyncOffsetMs"), 0));
    diag.insert(QStringLiteral("totalPlayoutDelayMs"), sp.value(QStringLiteral("totalPlayoutDelayMs"), 250));
    diag.insert(QStringLiteral("bufferFillPercent"), sp.value(QStringLiteral("bufferFillPercent"), 0));
    diag.insert(QStringLiteral("bufferedBytes"), sp.value(QStringLiteral("bufferedBytes"), 0));
    diag.insert(QStringLiteral("bufferCapacityBytes"), sp.value(QStringLiteral("bufferCapacityBytes"), 0));
    diag.insert(QStringLiteral("jitterDriftMs"), jitterDriftMs);
    diag.insert(QStringLiteral("underruns"), underruns);
    diag.insert(QStringLiteral("slipCorrections"), sp.value(QStringLiteral("slipCorrections"), 0));
    diag.insert(QStringLiteral("hardResyncs"), hardResyncs);
    diag.insert(QStringLiteral("decoderQueueDepth"), sp.value(QStringLiteral("decoderQueueDepth"), 0));
    diag.insert(QStringLiteral("decoderQueueMax"), sp.value(QStringLiteral("decoderQueueMax"), 64));
    diag.insert(QStringLiteral("droppedDecoderFrames"), sp.value(QStringLiteral("droppedDecoderFrames"), 0));
    diag.insert(QStringLiteral("decoderErrors"), sp.value(QStringLiteral("decoderErrors"), 0));

    diag.insert(QStringLiteral("audioSinkState"), sp.value(QStringLiteral("audioSinkState"), QStringLiteral("Stopped")));
    diag.insert(QStringLiteral("supports32Bit"), sp.value(QStringLiteral("supports32Bit"), false));
    diag.insert(QStringLiteral("audioNeedsRecovery"), sp.value(QStringLiteral("audioNeedsRecovery"), false));
    diag.insert(QStringLiteral("audioSinkLatencyMs"), sp.value(QStringLiteral("audioSinkLatencyMs"), 0));
    diag.insert(QStringLiteral("audioOutputBits"), sp.value(QStringLiteral("audioOutputBits"), 0));
    diag.insert(QStringLiteral("audioDeviceBufferBytes"), sp.value(QStringLiteral("audioDeviceBufferBytes"), 0));
    diag.insert(QStringLiteral("audioDevicePeriodBytes"), sp.value(QStringLiteral("audioDevicePeriodBytes"), 0));

    diag.insert(QStringLiteral("btAvailable"), m_bluetoothMonitor ? m_bluetoothMonitor->available() : false);
    diag.insert(QStringLiteral("btAddress"), m_bluetoothMonitor ? m_bluetoothMonitor->address() : QString());
    diag.insert(QStringLiteral("keepAliveActive"), m_keepAlive ? m_keepAlive->active() : false);
    diag.insert(QStringLiteral("hasDirectKey"), m_sendspinPlayer ? !m_sendspinPlayer->localPublicKeyBase64().isEmpty() : false);
    diag.insert(QStringLiteral("hasDirectPairing"), m_sendspinPlayer ? m_sendspinPlayer->hasDirectPairing() : false);
    diag.insert(QStringLiteral("appVersion"), QStringLiteral(APP_VERSION));
    diag.insert(QStringLiteral("journalLoggingEnabled"), DebugLog::isJournalLoggingEnabled());
    diag.insert(QStringLiteral("timestamp"), QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));

    QString healthStatus;
    QString healthSummary;
    if (!online) {
        healthStatus = QStringLiteral("Offline");
        healthSummary = tr("Device network is offline");
    } else if (!m_connected) {
        healthStatus = QStringLiteral("Disconnected");
        healthSummary = tr("MA API %1").arg(apiState);
    } else if (spEnabled) {
        if (!spConnected) {
            healthStatus = QStringLiteral("Degraded");
            healthSummary = tr("Sendspin disconnected (%1)").arg(sp.value(QStringLiteral("statusText")).toString());
        } else if (!clockSynced) {
            healthStatus = QStringLiteral("Syncing");
            healthSummary = tr("Synchronizing Sendspin clock...");
        } else if (underruns >= 3 || clockRttMs > 400 || rpcTimeouts > 0) {
            healthStatus = QStringLiteral("Degraded");
            healthSummary = tr("RTT %1 ms • Underruns %2 • Timeouts %3")
                                .arg(clockRttMs)
                                .arg(underruns)
                                .arg(rpcTimeouts);
        } else if (underruns > 0 || hardResyncs > 0 || clockRttMs > 200 || qAbs(jitterDriftMs) > 25.0) {
            healthStatus = QStringLiteral("Fair");
            healthSummary = tr("RTT %1 ms • Drift %2 ms • Resyncs %3")
                                .arg(clockRttMs)
                                .arg(QString::number(jitterDriftMs, 'f', 1))
                                .arg(hardResyncs);
        } else {
            healthStatus = QStringLiteral("Good");
            healthSummary = tr("Clock RTT %1 ms • Buffer %2 ms")
                                .arg(clockRttMs)
                                .arg(bufferedMs);
        }
    } else if (rpcTimeouts > 0 || (avgRpcMs > 500)) {
        healthStatus = QStringLiteral("Fair");
        healthSummary = tr("Remote control • Avg RPC %1 ms").arg(avgRpcMs >= 0 ? avgRpcMs : 0);
    } else {
        healthStatus = QStringLiteral("Good");
        healthSummary = tr("Remote control • Avg RPC %1 ms").arg(avgRpcMs >= 0 ? avgRpcMs : 0);
    }

    diag.insert(QStringLiteral("healthStatus"), healthStatus);
    diag.insert(QStringLiteral("healthSummary"), healthSummary);

    m_diagnostics = diag;
    emit diagnosticsChanged();
}

QString AppController::formatDiagnosticsReport() const
{
    QVariantMap d = m_diagnostics;
    if (d.isEmpty()) {
        const_cast<AppController *>(this)->refreshDiagnostics();
        d = m_diagnostics;
    }

    QStringList lines;
    lines << QStringLiteral("Spinfish %1 Diagnostics (%2)")
                 .arg(d.value(QStringLiteral("appVersion")).toString(),
                      d.value(QStringLiteral("timestamp")).toString());
    lines << QStringLiteral("Health: %1 (%2)")
                 .arg(d.value(QStringLiteral("healthStatus")).toString(),
                      d.value(QStringLiteral("healthSummary")).toString());
    lines << QStringLiteral("Network: online=%1 transport=%2 server=%3 ver=%4 (schema v%5)")
                 .arg(d.value(QStringLiteral("online")).toBool() ? QStringLiteral("yes") : QStringLiteral("no"),
                      d.value(QStringLiteral("transportType")).toString(),
                      d.value(QStringLiteral("serverUrl")).toString(),
                      d.value(QStringLiteral("serverVersion")).toString(),
                      QString::number(d.value(QStringLiteral("schemaVersion")).toInt()));
    lines << QStringLiteral("MA API: state=%1 rpcLast=%2ms rpcAvg=%3ms pending=%4 sent=%5 timeouts=%6 errors=%7 wsReconnects=%8")
                 .arg(d.value(QStringLiteral("apiState")).toString(),
                      QString::number(d.value(QStringLiteral("lastRpcLatencyMs")).toInt()),
                      QString::number(d.value(QStringLiteral("avgRpcLatencyMs")).toInt()),
                      QString::number(d.value(QStringLiteral("pendingRpcCalls")).toInt()),
                      QString::number(d.value(QStringLiteral("totalRpcCalls")).toULongLong()),
                      QString::number(d.value(QStringLiteral("rpcTimeouts")).toULongLong()),
                      QString::number(d.value(QStringLiteral("rpcErrors")).toULongLong()),
                      QString::number(d.value(QStringLiteral("wsReconnects")).toInt()));

    if (d.value(QStringLiteral("webrtcActive")).toBool()
        || isWebRtcUrl(d.value(QStringLiteral("serverUrl")).toString())) {
        const QString webrtcBase = QStringLiteral("WebRTC: sig=%1 peer=%2 ice=%3 pair=%4 rtt=%5ms tx=%6 rx=%7")
                                       .arg(d.value(QStringLiteral("signalingState")).toString(),
                                            d.value(QStringLiteral("peerState")).toString(),
                                            d.value(QStringLiteral("iceState")).toString(),
                                            d.value(QStringLiteral("candidatePair")).toString(),
                                            QString::number(d.value(QStringLiteral("webrtcRttMs")).toInt()),
                                            QString::number(d.value(QStringLiteral("webrtcBytesSent")).toULongLong()),
                                            QString::number(d.value(QStringLiteral("webrtcBytesReceived")).toULongLong()));
        const QString webrtcCh = QStringLiteral(" channels(api=%1,proxy=%2,sp=%3)")
                                     .arg(d.value(QStringLiteral("apiChannelOpen")).toBool() ? QStringLiteral("1") : QStringLiteral("0"),
                                          d.value(QStringLiteral("httpProxyChannelOpen")).toBool() ? QStringLiteral("1") : QStringLiteral("0"),
                                          d.value(QStringLiteral("sendspinChannelOpen")).toBool() ? QStringLiteral("1") : QStringLiteral("0"));
        lines << (webrtcBase + webrtcCh);
    }

    lines << QStringLiteral("Sendspin: enabled=%1 connected=%2 playing=%3 mode=%4 status=%5 codec=%6 hdr=%7 reconnects=%8")
                 .arg(d.value(QStringLiteral("sendspinEnabled")).toBool() ? QStringLiteral("1") : QStringLiteral("0"),
                      d.value(QStringLiteral("sendspinConnected")).toBool() ? QStringLiteral("1") : QStringLiteral("0"),
                      d.value(QStringLiteral("sendspinPlaying")).toBool() ? QStringLiteral("1") : QStringLiteral("0"),
                      d.value(QStringLiteral("sendspinMode")).toString(),
                      d.value(QStringLiteral("sendspinStatus")).toString(),
                      d.value(QStringLiteral("codecBadge")).toString(),
                      d.value(QStringLiteral("headerFormat")).toString(),
                      QString::number(d.value(QStringLiteral("sendspinReconnects")).toInt()));

    lines << QStringLiteral("ClockSync: synced=%1 src=%2 rtt=%3ms(min=%4,med=%5) offset=%6ms drift=%7ppm samples=%8 rejected=%9")
                 .arg(d.value(QStringLiteral("clockSynchronized")).toBool() ? QStringLiteral("1") : QStringLiteral("0"),
                      d.value(QStringLiteral("clockSource")).toString(),
                      QString::number(d.value(QStringLiteral("clockRttMs")).toInt()),
                      QString::number(d.value(QStringLiteral("clockMinRttMs")).toInt()),
                      QString::number(d.value(QStringLiteral("clockMedianRttMs")).toInt()),
                      QString::number(d.value(QStringLiteral("clockOffsetMs")).toInt()),
                      QString::number(d.value(QStringLiteral("clockDriftPpm")).toDouble(), 'f', 2),
                      QString::number(d.value(QStringLiteral("clockSamples")).toInt()),
                      QString::number(d.value(QStringLiteral("clockRejectedSamples")).toInt()));

    const QString bufPart = QStringLiteral("BufferHealth: buf=%1/%2ms(+bt %3ms=%4ms) fill=%5% drift=%6ms underruns=%7 slips=%8 resyncs=%9")
                                .arg(QString::number(d.value(QStringLiteral("bufferedMs")).toInt()),
                                     QString::number(d.value(QStringLiteral("targetBufferMs")).toInt()),
                                     QString::number(d.value(QStringLiteral("btSyncOffsetMs")).toInt()),
                                     QString::number(d.value(QStringLiteral("totalPlayoutDelayMs")).toInt()),
                                     QString::number(d.value(QStringLiteral("bufferFillPercent")).toInt()),
                                     QString::number(d.value(QStringLiteral("jitterDriftMs")).toDouble(), 'f', 1),
                                     QString::number(d.value(QStringLiteral("underruns")).toULongLong()),
                                     QString::number(d.value(QStringLiteral("slipCorrections")).toULongLong()),
                                     QString::number(d.value(QStringLiteral("hardResyncs")).toULongLong()));
    const QString decPart = QStringLiteral(" decQ=%1/%2 drops=%3 decErr=%4")
                                .arg(QString::number(d.value(QStringLiteral("decoderQueueDepth")).toInt()),
                                     QString::number(d.value(QStringLiteral("decoderQueueMax")).toInt()),
                                     QString::number(d.value(QStringLiteral("droppedDecoderFrames")).toULongLong()),
                                     QString::number(d.value(QStringLiteral("decoderErrors")).toULongLong()));
    lines << (bufPart + decPart);

    lines << QStringLiteral("AudioSink: state=%1 outBits=%2 32bitCap=%3 sinkLat=%4ms devBuf=%5B period=%6B bt=%7 keepAlive=%8")
                 .arg(d.value(QStringLiteral("audioSinkState")).toString(),
                      QString::number(d.value(QStringLiteral("audioOutputBits")).toInt()),
                      d.value(QStringLiteral("supports32Bit")).toBool() ? QStringLiteral("1") : QStringLiteral("0"),
                      QString::number(d.value(QStringLiteral("audioSinkLatencyMs")).toInt()),
                      QString::number(d.value(QStringLiteral("audioDeviceBufferBytes")).toInt()),
                      QString::number(d.value(QStringLiteral("audioDevicePeriodBytes")).toInt()),
                      d.value(QStringLiteral("btAvailable")).toBool() ? d.value(QStringLiteral("btAddress")).toString() : QStringLiteral("none"),
                      d.value(QStringLiteral("keepAliveActive")).toBool() ? QStringLiteral("1") : QStringLiteral("0"));

    const QString lastErr = d.value(QStringLiteral("lastError")).toString();
    if (!lastErr.isEmpty()) {
        lines << QStringLiteral("LastError: %1").arg(lastErr);
    }

    const QString logs = DebugLog::recentLogsText(80);
    if (!logs.isEmpty()) {
        lines << QStringLiteral("--- Recent Logs ---");
        lines << logs;
    }

    return lines.join(QLatin1Char('\n'));
}

void AppController::logDiagnosticsSnapshot()
{
    refreshDiagnostics();
    const QString report = formatDiagnosticsReport();
    const QStringList reportLines = report.split(QLatin1Char('\n'));
    for (const QString &line : reportLines) {
        if (line == QLatin1String("--- Recent Logs ---")) {
            break;
        }
        qCInfo(lcSpinfishApp).noquote() << line;
    }
    emit actionNotification(tr("Diagnostics snapshot written to journal."));
}

QString AppController::recentDebugLogs() const
{
    return DebugLog::recentLogsText(120);
}

void AppController::clearDebugLogBuffer()
{
    DebugLog::clearRecentLogs();
}

void AppController::toggleFavorite(const QString &uri,
                                   const QString &mediaType,
                                   const QString &libraryItemId,
                                   const QString &itemId,
                                   bool currentlyFavorite)
{
    if (!m_maClient || m_maClient->state() != MaClient::ClientState::Ready) {
        return;
    }
    if (currentlyFavorite) {
        const QString libId = !libraryItemId.isEmpty() ? libraryItemId : itemId;
        if (mediaType.isEmpty() || libId.isEmpty()) {
            emit actionNotification(tr("Cannot remove favorite: missing library item ID"));
            return;
        }
        QJsonObject args;
        args.insert(QStringLiteral("media_type"), mediaType);
        args.insert(QStringLiteral("library_item_id"), libId);
        QPointer<AppController> guard(this);
        m_maClient->sendCommand(QStringLiteral("music/favorites/remove_item"), args, this,
                                [guard](const QJsonValue &, const QString &err) {
            if (guard && !err.isEmpty()) {
                emit guard->actionNotification(err);
            }
        });
    } else {
        if (uri.isEmpty()) {
            return;
        }
        QJsonObject args;
        args.insert(QStringLiteral("item"), uri);
        QPointer<AppController> guard(this);
        m_maClient->sendCommand(QStringLiteral("music/favorites/add_item"), args, this,
                                [guard](const QJsonValue &, const QString &err) {
            if (guard && !err.isEmpty()) {
                emit guard->actionNotification(err);
            }
        });
    }
}

QString AppController::formatDuration(double seconds) const
{
    return MaJson::formatDuration(seconds);
}

void AppController::onClientStateChanged()
{
    const MaClient::ClientState st = m_maClient->state();
    switch (st) {
    case MaClient::ClientState::Connecting:
        setStatusText(WebRtcUtils::isWebRtcUrl(m_maClient->serverBaseUrl())
                          ? tr("Connecting via WebRTC...")
                          : tr("Connecting WebSocket..."));
        break;
    case MaClient::ClientState::Authenticating:
        setStatusText(tr("Authenticating..."));
        break;
    case MaClient::ClientState::CheckingServerInfo:
        setStatusText(tr("Verifying server schema..."));
        break;
    case MaClient::ClientState::Ready:
        setBusy(false);
        setStatusText(tr("Connected"));
        break;
    case MaClient::ClientState::Disconnected:
        if (m_connected) {
            m_connected = false;
            emit connectedChanged();
        }
        setBusy(false);
        if (!m_maClient->lastError().isEmpty() && m_errorMessage.isEmpty()) {
            setErrorMessage(m_maClient->lastError());
        }
        break;
    case MaClient::ClientState::AuthFailed:
    case MaClient::ClientState::SchemaUnsupported:
        if (m_connected) {
            m_connected = false;
            emit connectedChanged();
        }
        setBusy(false);
        break;
    }
}

void AppController::onAuthenticated(const QJsonObject &serverInfo)
{
    Q_UNUSED(serverInfo)
    qCInfo(lcSpinfishApp) << "Authenticated to MA server"
                          << m_maClient->serverBaseUrl().toString(QUrl::RemoveUserInfo)
                          << "ver=" << m_maClient->serverVersion()
                          << "schema=" << m_maClient->schemaVersion();
    m_discovery->stopDiscovery();
    clearPendingSecrets();

    if (m_persistPendingToken) {
        m_persistPendingToken = false;
        QPointer<AppController> guard(this);
        m_secrets->saveCredentials(m_maClient->serverBaseUrl().toString(),
                                   m_maClient->accessToken(),
                                   [guard](bool ok, const QString &err) {
            if (!guard) {
                return;
            }
            if (!ok && !err.isEmpty()) {
                emit guard->actionNotification(
                    tr("Failed to persist login credentials: %1").arg(err));
            }
        });
    }

    if (!m_connected) {
        m_connected = true;
        emit connectedChanged();
    }
    // Always refresh imageProvider with the authenticated token (needed when
    // WebRTC connectAndLogin obtains the token after startWsConnection was skipped).
    if (m_imageProvider) {
        m_imageProvider->setServerConfig(m_maClient->serverBaseUrl(), m_maClient->accessToken());
    }
    m_sendspinPlayer->setServerEndpoint(m_maClient->serverBaseUrl(), m_maClient->accessToken());
    setBusy(false);
    setErrorMessage(QString());
    setStatusText(tr("Connected"));
    emit serverInfoChanged();
    emit authenticationSucceeded();
}

void AppController::onAuthenticationFailed(const QString &reason)
{
    qCDebug(lcSpinfishApp) << "Authentication failed:" << reason;
    m_persistPendingToken = false;
    clearPendingSecrets();
    setBusy(false);
    setStatusText(QString());
    setErrorMessage(reason);
    emit authenticationFailed(reason);
}

void AppController::onSchemaTooOld(int actualVersion, int requiredVersion)
{
    qCDebug(lcSpinfishApp) << "Server schema too old:" << actualVersion << "required:" << requiredVersion;
    m_persistPendingToken = false;
    clearPendingSecrets();
    const QString msg = tr("Music Assistant server schema v%1 is too old (requires v%2+).")
                            .arg(actualVersion)
                            .arg(requiredVersion);
    setBusy(false);
    setStatusText(QString());
    setErrorMessage(msg);
    emit authenticationFailed(msg);
}

void AppController::onUntrustedTls(const QString &hostPort,
                                   const QString &sha256Fingerprint,
                                   const QString &subjectInfo,
                                   const QString &errorSummary)
{
    // HTTP, MA WS, and Sendspin WS can all hit the same self-signed proxy at once;
    // deduplicate and queue prompts instead of burying the user in dialogs.
    if (!m_pendingTlsHostPort.isEmpty()) {
        if (m_pendingTlsHostPort == hostPort) {
            return;
        }
        for (const PendingTlsPrompt &queued : m_tlsQueue) {
            if (queued.hostPort == hostPort) {
                return;
            }
        }
        m_tlsQueue.append(PendingTlsPrompt{hostPort, sha256Fingerprint, subjectInfo, errorSummary});
        return;
    }

    m_pendingTlsHostPort = hostPort;
    m_pendingTlsFingerprint = sha256Fingerprint;
    m_pendingTlsSubject = subjectInfo;
    m_pendingTlsErrorSummary = errorSummary;
    emit pendingTlsChanged();

    setBusy(false);
    setStatusText(QString());
    emit tlsPromptRequested();
}

void AppController::advanceTlsPromptQueue()
{
    if (!m_pendingTlsHostPort.isEmpty() || m_tlsQueue.isEmpty()) {
        return;
    }
    const PendingTlsPrompt next = m_tlsQueue.takeFirst();
    m_pendingTlsHostPort = next.hostPort;
    m_pendingTlsFingerprint = next.fingerprint;
    m_pendingTlsSubject = next.subject;
    m_pendingTlsErrorSummary = next.errorSummary;
    emit pendingTlsChanged();
    emit tlsPromptRequested();
}

void AppController::clearPendingSecrets()
{
    m_pendingRetryMode = PendingRetryMode::None;
    m_pendingRetryUrl = QUrl();
    m_pendingRetryUser.clear();
    scrubQString(m_pendingRetryPassword);
    scrubQString(m_pendingRetryToken);
}

void AppController::setBusy(bool busy)
{
    if (m_busy == busy) {
        return;
    }
    m_busy = busy;
    emit busyChanged();
}

void AppController::setStatusText(const QString &text)
{
    if (m_statusText == text) {
        return;
    }
    m_statusText = text;
    emit statusTextChanged();
}

void AppController::setErrorMessage(const QString &error)
{
    if (m_errorMessage == error) {
        return;
    }
    m_errorMessage = error;
    emit errorMessageChanged();
}

} // namespace ma
