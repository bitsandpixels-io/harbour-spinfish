#include "app/AppController.h"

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
#include <QGuiApplication>
#include <QHostAddress>
#include <QJsonObject>
#include <QNetworkConfigurationManager>
#include <QPointer>
#include <QRunnable>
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
    , m_sendspinPlayer(new SendspinPlayer(m_settings.get(), m_secrets.get(), this))
    , m_mprisAdapter(new MprisAdapter(m_playerModel.get(), m_maClient.get(), m_sendspinPlayer.get(), this))
    , m_keepAlive(new KeepAliveManager(this))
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
        if (m_maClient->state() == MaClient::ClientState::Ready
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
        m_keepAlive->setActive(m_sendspinPlayer->playing());
    });
    connect(m_sendspinPlayer.get(), &SendspinPlayer::interruptedBySystem,
            m_mprisAdapter.get(), &MprisAdapter::handlePause);
    // Keep Sendspin local volume aligned with whatever the user sees in the UI.
    connect(m_sendspinPlayer.get(), &SendspinPlayer::localVolumeSyncRequested,
            this, [this](int volumePercent) {
        const QString localId = m_playerModel->localPlayerId();
        if (!localId.isEmpty()
            && m_maClient->state() == MaClient::ClientState::Ready
            && m_playerModel->volumeForPlayer(localId) != volumePercent) {
            m_playerModel->setVolume(localId, volumePercent);
        }
    });
    connect(m_bluetoothMonitor.get(), &BluetoothMonitor::autoPauseRequested,
            this, [this]() {
        if (m_mprisAdapter && m_mprisAdapter->playbackStatus() == MprisAdapter::Playing) {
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
    clearPendingSecrets();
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
        emit actionNotification(enabled ? tr("Live journal debug logging enabled.")
                                      : tr("Live journal debug logging disabled."));
    }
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
