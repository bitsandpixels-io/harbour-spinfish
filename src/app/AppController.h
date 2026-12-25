#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantMap>

#include <memory>

class QNetworkConfigurationManager;

namespace ma {

class BluetoothMonitor;
class DirectWsTransport;
class KeepAliveManager;
class MaClient;
class MaHttpClient;
class MaImageProvider;
class MaTransportRouter;
class MdnsDiscovery;
class MprisAdapter;
class PlayerListModel;
class QueueListModel;
class SecretStore;
class SendspinPlayer;
class SettingsStore;
class WebRtcSession;

/**
 * @brief Top-level application controller exposed to Sailfish Silica QML.
 *
 * Owns the transport stack, API client, models, Sendspin audio player, and
 * Sailfish platform adapters, acting as the single orchestration hub so QML
 * pages never juggle sockets or credentials directly.
 */
class AppController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ma::MaClient* maClient READ maClient CONSTANT)
    Q_PROPERTY(ma::PlayerListModel* playerModel READ playerModel CONSTANT)
    Q_PROPERTY(ma::QueueListModel* queueModel READ queueModel CONSTANT)
    Q_PROPERTY(ma::MprisAdapter* mprisAdapter READ mprisAdapter CONSTANT)
    Q_PROPERTY(ma::MdnsDiscovery* discovery READ discovery CONSTANT)
    Q_PROPERTY(ma::SendspinPlayer* sendspinPlayer READ sendspinPlayer CONSTANT)
    Q_PROPERTY(ma::BluetoothMonitor* bluetoothMonitor READ bluetoothMonitor CONSTANT)
    Q_PROPERTY(QString sendspinClientName READ sendspinClientName WRITE setSendspinClientName NOTIFY sendspinSettingsChanged)
    Q_PROPERTY(QString sendspinMode READ sendspinMode WRITE setSendspinMode NOTIFY sendspinSettingsChanged)
    Q_PROPERTY(QString preferredCodec READ preferredCodec WRITE setPreferredCodec NOTIFY sendspinSettingsChanged)
    Q_PROPERTY(bool allow24BitAudio READ allow24BitAudio WRITE setAllow24BitAudio NOTIFY sendspinSettingsChanged)
    Q_PROPERTY(int bufferMs READ bufferMs WRITE setBufferMs NOTIFY sendspinSettingsChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY connectedChanged)
    Q_PROPERTY(QString serverUrl READ serverUrl NOTIFY serverInfoChanged)
    Q_PROPERTY(QString signalingUrl READ signalingUrl WRITE setSignalingUrl NOTIFY signalingUrlChanged)
    Q_PROPERTY(QString serverVersion READ serverVersion NOTIFY serverInfoChanged)
    Q_PROPERTY(int schemaVersion READ schemaVersion NOTIFY serverInfoChanged)
    Q_PROPERTY(QString serverId READ serverId NOTIFY serverInfoChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)
    Q_PROPERTY(QString pendingTlsHostPort READ pendingTlsHostPort NOTIFY pendingTlsChanged)
    Q_PROPERTY(QString pendingTlsFingerprint READ pendingTlsFingerprint NOTIFY pendingTlsChanged)
    Q_PROPERTY(QString pendingTlsSubject READ pendingTlsSubject NOTIFY pendingTlsChanged)
    Q_PROPERTY(QString pendingTlsErrorSummary READ pendingTlsErrorSummary NOTIFY pendingTlsChanged)
    Q_PROPERTY(qint64 artworkCacheBytes READ artworkCacheBytes NOTIFY artworkCacheBytesChanged)
    Q_PROPERTY(bool journalLoggingEnabled READ journalLoggingEnabled WRITE setJournalLoggingEnabled NOTIFY journalLoggingEnabledChanged)
    Q_PROPERTY(QVariantMap diagnostics READ diagnostics NOTIFY diagnosticsChanged)

public:
    explicit AppController(QObject *parent = nullptr);
    ~AppController() override;

    /** @brief Attaches the QML-owned artwork provider (nullptr when engine tears down). */
    void setImageProvider(MaImageProvider *provider);
    MaHttpClient *httpClient() const;
    MaClient *maClient() const;
    PlayerListModel *playerModel() const;
    QueueListModel *queueModel() const;
    MprisAdapter *mprisAdapter() const;
    SendspinPlayer *sendspinPlayer() const;
    BluetoothMonitor *bluetoothMonitor() const;
    SettingsStore *settingsStore() const;

    QString sendspinClientName() const;
    void setSendspinClientName(const QString &name);
    QString sendspinMode() const;
    void setSendspinMode(const QString &mode);
    QString preferredCodec() const;
    void setPreferredCodec(const QString &codec);
    bool allow24BitAudio() const;
    void setAllow24BitAudio(bool allow);
    int bufferMs() const;
    void setBufferMs(int ms);
    SecretStore *secretStore() const;
    MdnsDiscovery *discovery() const;

    bool busy() const;
    bool connected() const;
    QString serverUrl() const;
    QString signalingUrl() const;
    void setSignalingUrl(const QString &url);
    QString serverVersion() const;
    int schemaVersion() const;
    QString serverId() const;
    QString statusText() const;
    QString errorMessage() const;

    QString pendingTlsHostPort() const;
    QString pendingTlsFingerprint() const;
    QString pendingTlsSubject() const;
    QString pendingTlsErrorSummary() const;

    /** @brief Starts mDNS discovery and attempts auto-login from saved Sailfish Secrets. */
    Q_INVOKABLE void initialize();

    /** @brief Signs in with username/password over HTTP(S) (/auth/login) or WebRTC RPC (auth/login). */
    Q_INVOKABLE void connectWithCredentials(const QString &rawUrl,
                                              const QString &username,
                                              const QString &password);

    /** @brief Connects directly using a pre-generated Music Assistant Long-Lived Access Token. */
    Q_INVOKABLE void connectWithToken(const QString &rawUrl, const QString &token);

    /** @brief Pins the pending untrusted TLS certificate fingerprint and retries the interrupted action. */
    Q_INVOKABLE void trustPendingCertificate();

    /** @brief Drops any queued TLS prompts and scrubs pending login secrets after user rejection. */
    Q_INVOKABLE void rejectPendingCertificate();

    /** @brief Tears down API/Sendspin sessions, wipes saved credentials, and returns to ConnectPage. */
    Q_INVOKABLE void disconnectAndLogout();

    /** @brief Builds an `image://ma/...` URL for QML Image elements. */
    Q_INVOKABLE QString artworkImageSource(const QString &imageKey) const;

    /** @brief Returns a `file://` path if the artwork is already cached on disk (used by MPRIS). */
    Q_INVOKABLE QString cachedArtworkFileUrl(const QString &imageKey) const;
    Q_INVOKABLE qint64 artworkCacheBytes() const;

    /** @brief Computes artwork disk cache usage asynchronously on the global thread pool. */
    Q_INVOKABLE void refreshArtworkCacheBytes();

    /** @brief Deletes all cached artwork files from disk. */
    Q_INVOKABLE void clearArtworkCache();

    /** @brief Removes all user-pinned TLS certificate fingerprints. */
    Q_INVOKABLE void clearTrustedCertificates();

    /** @brief Deletes all previously stored secrets (credentials + Sendspin keys/PSK) from Sailfish Secrets. */
    Q_INVOKABLE void clearStoredSecrets();

    bool journalLoggingEnabled() const;
    void setJournalLoggingEnabled(bool enabled);

    QVariantMap diagnostics() const;

    /** @brief Refreshes live connection, WebRTC, Sendspin, buffer, and audio diagnostics. */
    Q_INVOKABLE void refreshDiagnostics();

    /** @brief Formats the current diagnostics snapshot and recent log tail into plain text. */
    Q_INVOKABLE QString formatDiagnosticsReport() const;

    /** @brief Emits a structured diagnostics summary directly to the system journal. */
    Q_INVOKABLE void logDiagnosticsSnapshot();

    /** @brief Returns recent log lines captured from the live debug logger. */
    Q_INVOKABLE QString recentDebugLogs() const;

    /** @brief Clears the in-memory recent log buffer shown in Diagnostics. */
    Q_INVOKABLE void clearDebugLogBuffer();

    /** @brief Returns true for plain `http://` targeting a non-RFC1918/non-local host (cue the nag dialog). */
    Q_INVOKABLE bool isCleartextRemoteUrl(const QString &rawUrl) const;
    Q_INVOKABLE bool isValidRemoteId(const QString &raw) const;
    Q_INVOKABLE QString makeWebRtcUrl(const QString &remoteId) const;
    Q_INVOKABLE bool isWebRtcUrl(const QString &rawUrl) const;

    /** @brief Adds or removes a media item from Music Assistant favorites. */
    Q_INVOKABLE void toggleFavorite(const QString &uri,
                                    const QString &mediaType,
                                    const QString &libraryItemId,
                                    const QString &itemId,
                                    bool currentlyFavorite);
    Q_INVOKABLE QString formatDuration(double seconds) const;

    /**
     * @brief Normalizes user input into an http(s):// or webrtc:// URL.
     *
     * Bare hosts default to http://; ws/wss schemes map to http/https; valid
     * 26-char Remote IDs or ma-remote:// inputs canonicalize to webrtc://<id>.
     */
    static QUrl normalizeServerUrl(const QString &rawUrl);

signals:
    void busyChanged();
    void connectedChanged();
    void serverInfoChanged();
    void statusTextChanged();
    void errorMessageChanged();
    void pendingTlsChanged();
    void tlsPromptRequested();
    void authenticationSucceeded();
    void authenticationFailed(const QString &reason);
    void actionNotification(const QString &message);
    void sendspinSettingsChanged();
    void artworkCacheBytesChanged();
    void signalingUrlChanged();
    void journalLoggingEnabledChanged();
    void diagnosticsChanged();

private slots:
    void onClientStateChanged();
    void onAuthenticated(const QJsonObject &serverInfo);
    void onAuthenticationFailed(const QString &reason);
    void onSchemaTooOld(int actualVersion, int requiredVersion);
    void onUntrustedTls(const QString &hostPort,
                        const QString &sha256Fingerprint,
                        const QString &subjectInfo,
                        const QString &errorSummary);
    void onArtworkCacheBytesComputed(qint64 bytes);

private:
    void setBusy(bool busy);
    void setStatusText(const QString &text);
    void setErrorMessage(const QString &error);
    void startWsConnection(const QUrl &baseUrl, const QString &token, bool persistOnSuccess);
    void advanceTlsPromptQueue();
    void clearPendingSecrets();

    std::unique_ptr<QNetworkConfigurationManager> m_netConfig;
    std::unique_ptr<SettingsStore> m_settings;
    std::unique_ptr<SecretStore> m_secrets;
    std::unique_ptr<MdnsDiscovery> m_discovery;
    std::unique_ptr<MaHttpClient> m_httpClient;
    std::unique_ptr<DirectWsTransport> m_wsTransport;
    std::unique_ptr<WebRtcSession> m_webrtcSession;
    std::unique_ptr<MaTransportRouter> m_transportRouter;
    std::unique_ptr<MaClient> m_maClient;
    std::unique_ptr<PlayerListModel> m_playerModel;
    std::unique_ptr<QueueListModel> m_queueModel;
    std::unique_ptr<KeepAliveManager> m_keepAlive;
    std::unique_ptr<SendspinPlayer> m_sendspinPlayer;
    std::unique_ptr<MprisAdapter> m_mprisAdapter;
    std::unique_ptr<BluetoothMonitor> m_bluetoothMonitor;
    MaImageProvider *m_imageProvider = nullptr;

    bool m_destroying = false;
    bool m_busy = false;
    bool m_connected = false;
    bool m_initialized = false;
    bool m_persistPendingToken = false;
    QString m_serverUrl;
    QString m_statusText;
    QString m_errorMessage;

    struct PendingTlsPrompt {
        QString hostPort;
        QString fingerprint;
        QString subject;
        QString errorSummary;
    };
    QList<PendingTlsPrompt> m_tlsQueue;
    qint64 m_cachedArtworkBytes = 0;
    QVariantMap m_diagnostics;

    QString m_pendingTlsHostPort;
    QString m_pendingTlsFingerprint;
    QString m_pendingTlsSubject;
    QString m_pendingTlsErrorSummary;

    enum class PendingRetryMode {
        None,
        PasswordLogin,
        TokenConnect
    };
    PendingRetryMode m_pendingRetryMode = PendingRetryMode::None;
    QUrl m_pendingRetryUrl;
    QString m_pendingRetryUser;
    QString m_pendingRetryPassword;
    QString m_pendingRetryToken;
};

} // namespace ma
