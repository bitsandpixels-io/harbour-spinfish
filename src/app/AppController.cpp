#include "app/AppController.h"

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
#include "transport/MdnsDiscovery.h"

#include <QJsonObject>
#include <QUrl>

namespace ma {

AppController::AppController(QObject *parent)
    : QObject(parent)
    , m_settings(new SettingsStore(this))
    , m_secrets(new SecretStore(this))
    , m_discovery(new MdnsDiscovery(this))
    , m_httpClient(new MaHttpClient(m_settings.get(), this))
    , m_wsTransport(new DirectWsTransport(m_settings.get(), this))
    , m_maClient(new MaClient(m_wsTransport.get(), this))
    , m_playerModel(new PlayerListModel(m_maClient.get(), m_settings.get(), this))
    , m_queueModel(new QueueListModel(m_maClient.get(), m_playerModel.get(), this))
    , m_mprisAdapter(new MprisAdapter(m_playerModel.get(), m_maClient.get(), this))
    , m_sendspinPlayer(new SendspinPlayer(m_settings.get(), m_secrets.get(), this))
    , m_keepAlive(new KeepAliveManager(this))
    , m_bluetoothMonitor(new BluetoothMonitor(m_settings.get(), m_sendspinPlayer.get(), this))
{
    connect(m_playerModel.get(), &PlayerListModel::commandError,
            this, &AppController::actionNotification);
    connect(m_sendspinPlayer.get(), &SendspinPlayer::playbackStateChanged,
            this, [this]() {
        m_keepAlive->setActive(m_sendspinPlayer->playing());
    });
    connect(m_sendspinPlayer.get(), &SendspinPlayer::interruptedBySystem,
            m_mprisAdapter.get(), &MprisAdapter::handlePause);
    connect(m_bluetoothMonitor.get(), &BluetoothMonitor::autoPauseRequested,
            m_mprisAdapter.get(), &MprisAdapter::handlePause);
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

    connect(m_wsTransport.get(), &IMaTransport::tlsCertificateUntrusted,
            this, &AppController::onUntrustedTls);
    connect(m_sendspinPlayer.get(), &SendspinPlayer::tlsCertificateUntrusted,
            this, &AppController::onUntrustedTls);
    connect(m_httpClient.get(), &MaHttpClient::tlsCertificateUntrusted,
            this, &AppController::onUntrustedTls);
}

AppController::~AppController() = default;

void AppController::setImageProvider(MaImageProvider *provider)
{
    m_imageProvider = provider;
    m_mprisAdapter->setImageProvider(provider);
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
    if (m_settings->bufferMs() != ms) {
        m_settings->setBufferMs(ms);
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
    if (!trimmed.contains(QStringLiteral("://"))) {
        trimmed.prepend(QStringLiteral("http://"));
    }
    QUrl url(trimmed);
    if (!url.isValid() || url.host().isEmpty()) {
        return QUrl();
    }
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("ws")) {
        url.setScheme(QStringLiteral("http"));
    } else if (scheme == QLatin1String("wss")) {
        url.setScheme(QStringLiteral("https"));
    }
    return url;
}

void AppController::initialize()
{
    if (m_initialized) {
        return;
    }
    m_initialized = true;
    m_serverUrl = m_settings->serverUrl();
    emit serverInfoChanged();

    m_discovery->startDiscovery();
    setBusy(true);
    setStatusText(QStringLiteral("Checking saved credentials..."));

    m_secrets->loadCredentials([this](const QString &savedUrl,
                                      const QString &savedToken,
                                      const QString &error) {
        Q_UNUSED(error)
        const QString effectiveUrl = !savedUrl.isEmpty() ? savedUrl : m_settings->serverUrl();
        if (!effectiveUrl.isEmpty()) {
            m_serverUrl = effectiveUrl;
            emit serverInfoChanged();
        }
        if (!effectiveUrl.isEmpty() && !savedToken.isEmpty()) {
            const QUrl baseUrl = normalizeServerUrl(effectiveUrl);
            if (baseUrl.isValid()) {
                startWsConnection(baseUrl, savedToken, false);
                return;
            }
        }
        setBusy(false);
        setStatusText(QString());
    });
}

void AppController::connectWithCredentials(const QString &rawUrl,
                                           const QString &username,
                                           const QString &password)
{
    const QUrl baseUrl = normalizeServerUrl(rawUrl);
    if (!baseUrl.isValid()) {
        setErrorMessage(QStringLiteral("Please enter a valid server URL."));
        return;
    }
    if (username.trimmed().isEmpty() || password.isEmpty()) {
        setErrorMessage(QStringLiteral("Please enter both username and password."));
        return;
    }

    m_serverUrl = baseUrl.toString();
    emit serverInfoChanged();
    setErrorMessage(QString());
    setBusy(true);
    setStatusText(QStringLiteral("Signing in..."));

    m_pendingRetryMode = PendingRetryMode::PasswordLogin;
    m_pendingRetryUrl = baseUrl;
    m_pendingRetryUser = username.trimmed();
    m_pendingRetryPassword = password;
    m_pendingRetryToken.clear();

    m_httpClient->login(baseUrl, m_pendingRetryUser, password,
                        [this, baseUrl](const QString &token, const QString &error) {
        if (!error.isEmpty()) {
            setBusy(false);
            setStatusText(QString());
            setErrorMessage(error);
            return;
        }
        m_pendingRetryMode = PendingRetryMode::None;
        m_pendingRetryPassword.clear();
        startWsConnection(baseUrl, token, true);
    });
}

void AppController::connectWithToken(const QString &rawUrl, const QString &token)
{
    const QUrl baseUrl = normalizeServerUrl(rawUrl);
    if (!baseUrl.isValid()) {
        setErrorMessage(QStringLiteral("Please enter a valid server URL."));
        return;
    }
    const QString trimmedToken = token.trimmed();
    if (trimmedToken.isEmpty()) {
        setErrorMessage(QStringLiteral("Please enter an access token."));
        return;
    }

    m_serverUrl = baseUrl.toString();
    emit serverInfoChanged();
    setErrorMessage(QString());
    setBusy(true);
    setStatusText(QStringLiteral("Connecting..."));

    m_pendingRetryMode = PendingRetryMode::TokenConnect;
    m_pendingRetryUrl = baseUrl;
    m_pendingRetryToken = trimmedToken;
    m_pendingRetryUser.clear();
    m_pendingRetryPassword.clear();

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
    setStatusText(QStringLiteral("Connecting to %1...").arg(baseUrl.host()));
    m_maClient->connectAndAuthenticate(baseUrl, token);
}

void AppController::trustPendingCertificate()
{
    if (!m_pendingTlsHostPort.isEmpty() && !m_pendingTlsFingerprint.isEmpty()) {
        m_settings->setTrustedCertFingerprint(m_pendingTlsHostPort, m_pendingTlsFingerprint);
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
    }
}

void AppController::rejectPendingCertificate()
{
    m_pendingRetryMode = PendingRetryMode::None;
    m_pendingRetryPassword.clear();
    m_pendingRetryToken.clear();
    m_pendingTlsHostPort.clear();
    m_pendingTlsFingerprint.clear();
    m_pendingTlsSubject.clear();
    m_pendingTlsErrorSummary.clear();
    emit pendingTlsChanged();

    setBusy(false);
    setStatusText(QString());
    setErrorMessage(QStringLiteral("TLS certificate rejected."));
}

void AppController::disconnectAndLogout()
{
    m_sendspinPlayer->disconnectSession();
    m_keepAlive->setActive(false);
    m_maClient->disconnectFromServer();
    m_playerModel->clear();
    if (m_imageProvider) {
        m_imageProvider->setServerConfig(QUrl(), QString());
    }
    m_secrets->clearCredentials([](bool, const QString &) {});
    if (m_connected) {
        m_connected = false;
        emit connectedChanged();
    }
    setBusy(false);
    setStatusText(QString());
    setErrorMessage(QString());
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
    return m_imageProvider ? m_imageProvider->cacheUsageBytes() : 0;
}

void AppController::clearArtworkCache()
{
    if (m_imageProvider) {
        m_imageProvider->clearCache();
    }
}

void AppController::clearTrustedCertificates()
{
    m_settings->clearAllTrustedCerts();
    emit actionNotification(QStringLiteral("Trusted TLS certificates cleared."));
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
            emit actionNotification(QStringLiteral("Cannot remove favorite: missing library item ID"));
            return;
        }
        QJsonObject args;
        args.insert(QStringLiteral("media_type"), mediaType);
        args.insert(QStringLiteral("library_item_id"), libId);
        m_maClient->sendCommand(QStringLiteral("music/favorites/remove_item"), args,
                                [this](const QJsonValue &, const QString &err) {
            if (!err.isEmpty()) {
                emit actionNotification(err);
            }
        });
    } else {
        if (uri.isEmpty()) {
            return;
        }
        QJsonObject args;
        args.insert(QStringLiteral("item"), uri);
        m_maClient->sendCommand(QStringLiteral("music/favorites/add_item"), args,
                                [this](const QJsonValue &, const QString &err) {
            if (!err.isEmpty()) {
                emit actionNotification(err);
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
        setStatusText(QStringLiteral("Connecting WebSocket..."));
        break;
    case MaClient::ClientState::Authenticating:
        setStatusText(QStringLiteral("Authenticating..."));
        break;
    case MaClient::ClientState::CheckingServerInfo:
        setStatusText(QStringLiteral("Verifying server schema..."));
        break;
    case MaClient::ClientState::Ready:
        setBusy(false);
        setStatusText(QStringLiteral("Connected"));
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
    m_discovery->stopDiscovery();
    m_pendingRetryMode = PendingRetryMode::None;
    m_pendingRetryPassword.clear();
    m_pendingRetryToken.clear();

    if (m_persistPendingToken) {
        m_persistPendingToken = false;
        m_secrets->saveCredentials(m_maClient->serverBaseUrl().toString(),
                                   m_maClient->accessToken(),
                                   [](bool, const QString &) {});
    }

    if (!m_connected) {
        m_connected = true;
        emit connectedChanged();
    }
    m_sendspinPlayer->setServerEndpoint(m_maClient->serverBaseUrl(), m_maClient->accessToken());
    setBusy(false);
    setErrorMessage(QString());
    setStatusText(QStringLiteral("Connected"));
    emit serverInfoChanged();
    emit authenticationSucceeded();
}

void AppController::onAuthenticationFailed(const QString &reason)
{
    m_persistPendingToken = false;
    m_pendingRetryMode = PendingRetryMode::None;
    setBusy(false);
    setStatusText(QString());
    setErrorMessage(reason);
    emit authenticationFailed(reason);
}

void AppController::onSchemaTooOld(int actualVersion, int requiredVersion)
{
    m_persistPendingToken = false;
    m_pendingRetryMode = PendingRetryMode::None;
    const QString msg = QStringLiteral("Music Assistant server schema v%1 is too old (requires v%2+).")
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
    m_pendingTlsHostPort = hostPort;
    m_pendingTlsFingerprint = sha256Fingerprint;
    m_pendingTlsSubject = subjectInfo;
    m_pendingTlsErrorSummary = errorSummary;
    emit pendingTlsChanged();

    setBusy(false);
    setStatusText(QString());
    emit tlsPromptRequested();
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
