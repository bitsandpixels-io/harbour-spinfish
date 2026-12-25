#pragma once

#include "transport/IMaTransport.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <functional>

namespace ma {

/**
 * @brief Music Assistant WebSocket JSON-RPC client and event dispatcher.
 *
 * Manages message_id correlation, per-call timeouts, authentication,
 * schema_version >= 28 verification, and unsolicited server event routing.
 */
class MaClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ClientState state READ state NOTIFY stateChanged)
    Q_PROPERTY(int schemaVersion READ schemaVersion NOTIFY serverInfoChanged)
    Q_PROPERTY(QString serverVersion READ serverVersion NOTIFY serverInfoChanged)
    Q_PROPERTY(QString serverId READ serverId NOTIFY serverInfoChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)

public:
    enum class ClientState {
        Disconnected = 0,
        Connecting,
        Authenticating,
        CheckingServerInfo,
        Ready,
        AuthFailed,
        SchemaUnsupported
    };
    Q_ENUM(ClientState)

    static constexpr int kMinSchemaVersion = 28;
    static constexpr int kDefaultTimeoutMs = 15000;

    using ResponseCallback = std::function<void(const QJsonValue &result, const QString &error)>;

    explicit MaClient(IMaTransport *transport, QObject *parent = nullptr);
    ~MaClient() override;

    ClientState state() const;
    int schemaVersion() const;
    QString serverVersion() const;
    QString serverId() const;
    QString lastError() const;
    QUrl serverBaseUrl() const;
    QString accessToken() const;
    QString stateLabel() const;

    int pendingCallCount() const;
    int lastRpcLatencyMs() const;
    int avgRpcLatencyMs() const;
    quint64 totalCommandsSent() const;
    quint64 totalCommandTimeouts() const;
    quint64 totalCommandErrors() const;

    /** @brief Connects to baseUrl and authenticates immediately using an existing access token. */
    void connectAndAuthenticate(const QUrl &baseUrl, const QString &accessToken);

    /** @brief Connects and executes RPC "auth/login" -> "auth" -> "server/info" (used over WebRTC). */
    void connectAndLogin(const QUrl &baseUrl,
                         const QString &username,
                         const QString &password);

    /** @brief Closes the transport, clears the token from memory, and fails pending calls. */
    void disconnectFromServer();

    /** @brief Sends a Music Assistant JSON-RPC command with per-call timeout tracking. */
    QString sendCommand(const QString &command,
                        const QJsonObject &args,
                        ResponseCallback callback,
                        int timeoutMs = kDefaultTimeoutMs);

    /** @brief Context-scoped sendCommand(): skips invoking @p callback if @p context is destroyed. */
    QString sendCommand(const QString &command,
                        const QJsonObject &args,
                        QObject *context,
                        ResponseCallback callback,
                        int timeoutMs = kDefaultTimeoutMs);

    /** @brief Maps http(s)://host:port to ws(s)://host:port/ws (preserving webrtc:// URLs). */
    static QUrl buildWebSocketUrl(const QUrl &baseUrl);

signals:
    void stateChanged(ma::MaClient::ClientState state);
    void serverInfoChanged();
    void lastErrorChanged();
    void authenticated(const QJsonObject &serverInfo);
    void authenticationFailed(const QString &reason);
    void schemaTooOld(int actualVersion, int requiredVersion);

    void eventReceived(const QString &eventName,
                       const QString &objectId,
                       const QJsonValue &data);
    void playerAdded(const QJsonObject &player);
    void playerUpdated(const QJsonObject &player);
    void playerRemoved(const QString &playerId);
    void queueAdded(const QJsonObject &queue);
    void queueUpdated(const QJsonObject &queue);
    void queueItemsUpdated(const QJsonObject &queue);
    void mediaItemAdded(const QJsonValue &item);
    void mediaItemUpdated(const QJsonValue &item);
    void mediaItemDeleted(const QJsonValue &item);

private slots:
    void onTransportStateChanged(ma::IMaTransport::ConnectionState transportState);
    void onTransportConnected();
    void onTransportDisconnected(const QString &reason);
    void onTextMessageReceived(const QString &message);
    void onTransportError(const QString &errorMessage);
    void onTimeoutSweep();

private:
    struct PendingCall {
        QString command;
        ResponseCallback callback;
        qint64 sentAtMs = 0;
        qint64 deadlineMs = 0;
        QPointer<QObject> context;
        bool hasContext = false;
        QMetaObject::Connection destroyConn;
    };

    void setState(ClientState state);
    void setLastError(const QString &error);
    void sendLoginCommand();
    void sendAuthCommand();
    void sendServerInfoCommand();
    void handleServerInfoObject(const QJsonObject &info);
    void handleEventMessage(const QJsonObject &msg);
    void failAllPending(const QString &reason);
    void rearmTimeoutTimer();

    IMaTransport *m_transport = nullptr;
    QUrl m_serverBaseUrl;
    QString m_accessToken;
    QString m_pendingLoginUser;
    QString m_pendingLoginPassword;
    ClientState m_state = ClientState::Disconnected;
    int m_schemaVersion = 0;
    QString m_serverVersion;
    QString m_serverId;
    QString m_lastError;

    quint64 m_nextMessageId = 1;
    QHash<QString, PendingCall> m_pendingCalls;
    QElapsedTimer m_clock;
    QTimer m_timeoutTimer;
    qint64 m_armedDeadlineMs = 0;
    int m_lastRpcLatencyMs = -1;
    double m_avgRpcLatencyMs = -1.0;
    quint64 m_totalCommandsSent = 0;
    quint64 m_totalCommandTimeouts = 0;
    quint64 m_totalCommandErrors = 0;
};

} // namespace ma
