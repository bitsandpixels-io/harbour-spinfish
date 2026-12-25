#include "ma/MaClient.h"

#include "app/DebugLog.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QVariant>

#include <cmath>
#include <limits>

namespace ma {

MaClient::MaClient(IMaTransport *transport, QObject *parent)
    : QObject(parent)
    , m_transport(transport)
{
    m_clock.start();
    m_timeoutTimer.setTimerType(Qt::CoarseTimer);
    m_timeoutTimer.setSingleShot(true);
    connect(&m_timeoutTimer, &QTimer::timeout, this, &MaClient::onTimeoutSweep);

    if (m_transport) {
        connect(m_transport, &IMaTransport::stateChanged,
                this, &MaClient::onTransportStateChanged);
        connect(m_transport, &IMaTransport::connected,
                this, &MaClient::onTransportConnected);
        connect(m_transport, &IMaTransport::disconnected,
                this, &MaClient::onTransportDisconnected);
        connect(m_transport, &IMaTransport::textMessageReceived,
                this, &MaClient::onTextMessageReceived);
        connect(m_transport, &IMaTransport::transportError,
                this, &MaClient::onTransportError);
    }
}

MaClient::~MaClient()
{
    m_timeoutTimer.stop();
    for (auto it = m_pendingCalls.begin(); it != m_pendingCalls.end(); ++it) {
        if (it->destroyConn) {
            QObject::disconnect(it->destroyConn);
        }
    }
    m_pendingCalls.clear();
}

MaClient::ClientState MaClient::state() const
{
    return m_state;
}

int MaClient::schemaVersion() const
{
    return m_schemaVersion;
}

QString MaClient::serverVersion() const
{
    return m_serverVersion;
}

QString MaClient::serverId() const
{
    return m_serverId;
}

QString MaClient::lastError() const
{
    return m_lastError;
}

QUrl MaClient::serverBaseUrl() const
{
    return m_serverBaseUrl;
}

QString MaClient::accessToken() const
{
    return m_accessToken;
}

QString MaClient::stateLabel() const
{
    switch (m_state) {
    case ClientState::Disconnected:
        return QStringLiteral("Disconnected");
    case ClientState::Connecting:
        return QStringLiteral("Connecting");
    case ClientState::Authenticating:
        return QStringLiteral("Authenticating");
    case ClientState::CheckingServerInfo:
        return QStringLiteral("CheckingServerInfo");
    case ClientState::Ready:
        return QStringLiteral("Ready");
    case ClientState::AuthFailed:
        return QStringLiteral("AuthFailed");
    case ClientState::SchemaUnsupported:
        return QStringLiteral("SchemaUnsupported");
    }
    return QStringLiteral("Unknown");
}

int MaClient::pendingCallCount() const
{
    return m_pendingCalls.size();
}

int MaClient::lastRpcLatencyMs() const
{
    return m_lastRpcLatencyMs;
}

int MaClient::avgRpcLatencyMs() const
{
    return (m_avgRpcLatencyMs < 0.0) ? -1 : static_cast<int>(std::llround(m_avgRpcLatencyMs));
}

quint64 MaClient::totalCommandsSent() const
{
    return m_totalCommandsSent;
}

quint64 MaClient::totalCommandTimeouts() const
{
    return m_totalCommandTimeouts;
}

quint64 MaClient::totalCommandErrors() const
{
    return m_totalCommandErrors;
}

QUrl MaClient::buildWebSocketUrl(const QUrl &baseUrl)
{
    if (!baseUrl.isValid() || baseUrl.host().isEmpty()) {
        return QUrl();
    }
    QUrl wsUrl = baseUrl;
    const QString scheme = wsUrl.scheme().toLower();
    if (scheme == QLatin1String("webrtc")) {
        return wsUrl;
    }
    if (scheme == QLatin1String("https")) {
        wsUrl.setScheme(QStringLiteral("wss"));
    } else if (scheme == QLatin1String("http") || scheme.isEmpty()) {
        wsUrl.setScheme(QStringLiteral("ws"));
    }
    QString path = wsUrl.path();
    while (path.endsWith(QLatin1Char('/'))) {
        path.chop(1);
    }
    if (!path.endsWith(QLatin1String("/ws"))) {
        path.append(QStringLiteral("/ws"));
    }
    wsUrl.setPath(path);
    return wsUrl;
}

void MaClient::connectAndAuthenticate(const QUrl &baseUrl, const QString &accessToken)
{
    failAllPending(tr("Reconnecting"));
    m_serverBaseUrl = baseUrl;
    m_accessToken = accessToken;
    m_pendingLoginUser.clear();
    m_pendingLoginPassword.fill(QChar(0));
    m_pendingLoginPassword.clear();
    m_schemaVersion = 0;
    m_serverVersion.clear();
    m_serverId.clear();
    emit serverInfoChanged();
    setLastError(QString());

    const QUrl wsUrl = buildWebSocketUrl(baseUrl);
    if (!wsUrl.isValid()) {
        setLastError(tr("Invalid Music Assistant server URL"));
        setState(ClientState::Disconnected);
        return;
    }
    if (!m_transport) {
        setLastError(tr("Transport is not initialized"));
        setState(ClientState::Disconnected);
        return;
    }

    setState(ClientState::Connecting);
    m_transport->connectToServer(wsUrl);
}

void MaClient::connectAndLogin(const QUrl &baseUrl,
                               const QString &username,
                               const QString &password)
{
    failAllPending(tr("Reconnecting"));
    m_serverBaseUrl = baseUrl;
    m_accessToken.fill(QChar(0));
    m_accessToken.clear();
    m_pendingLoginUser = username.trimmed();
    m_pendingLoginPassword = password;
    m_schemaVersion = 0;
    m_serverVersion.clear();
    m_serverId.clear();
    emit serverInfoChanged();
    setLastError(QString());

    const QUrl wsUrl = buildWebSocketUrl(baseUrl);
    if (!wsUrl.isValid()) {
        m_pendingLoginPassword.fill(QChar(0));
        m_pendingLoginPassword.clear();
        setLastError(tr("Invalid Music Assistant server URL"));
        setState(ClientState::Disconnected);
        return;
    }
    if (!m_transport) {
        m_pendingLoginPassword.fill(QChar(0));
        m_pendingLoginPassword.clear();
        setLastError(tr("Transport is not initialized"));
        setState(ClientState::Disconnected);
        return;
    }

    setState(ClientState::Connecting);
    m_transport->connectToServer(wsUrl);
}

void MaClient::disconnectFromServer()
{
    m_timeoutTimer.stop();
    failAllPending(tr("Disconnected"));
    m_accessToken.fill(QChar(0));
    m_accessToken.clear();
    m_pendingLoginUser.clear();
    m_pendingLoginPassword.fill(QChar(0));
    m_pendingLoginPassword.clear();
    if (m_transport) {
        m_transport->disconnectFromServer();
    }
    setState(ClientState::Disconnected);
}

QString MaClient::sendCommand(const QString &command,
                              const QJsonObject &args,
                              ResponseCallback callback,
                              int timeoutMs)
{
    return sendCommand(command, args, nullptr, std::move(callback), timeoutMs);
}

QString MaClient::sendCommand(const QString &command,
                              const QJsonObject &args,
                              QObject *context,
                              ResponseCallback callback,
                              int timeoutMs)
{
    if (!m_transport || m_transport->state() != IMaTransport::ConnectionState::Connected) {
        if (callback) {
            callback(QJsonValue(), tr("Not connected to server"));
        }
        return QString();
    }

    const QString messageId = QString::number(m_nextMessageId++);
    QJsonObject msg;
    msg.insert(QStringLiteral("message_id"), messageId);
    msg.insert(QStringLiteral("command"), command);
    if (!args.isEmpty()) {
        msg.insert(QStringLiteral("args"), args);
    }

    PendingCall call;
    call.command = command;
    call.callback = std::move(callback);
    call.sentAtMs = m_clock.elapsed();
    call.deadlineMs = call.sentAtMs + qMax(1000, timeoutMs);
    if (context) {
        call.context = context;
        call.hasContext = true;
        call.destroyConn = connect(context, &QObject::destroyed, this, [this, messageId]() {
            m_pendingCalls.remove(messageId);
            rearmTimeoutTimer();
        });
    }
    m_pendingCalls.insert(messageId, std::move(call));
    ++m_totalCommandsSent;
    rearmTimeoutTimer();

    const QString json = QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact));
    m_transport->sendTextMessage(json);
    return messageId;
}

void MaClient::onTransportStateChanged(IMaTransport::ConnectionState transportState)
{
    if (transportState == IMaTransport::ConnectionState::Connecting
        && m_state != ClientState::AuthFailed
        && m_state != ClientState::SchemaUnsupported) {
        setState(ClientState::Connecting);
    }
}

void MaClient::onTransportConnected()
{
    setState(ClientState::Authenticating);
    if (!m_pendingLoginUser.isEmpty()) {
        sendLoginCommand();
    } else {
        sendAuthCommand();
    }
}

void MaClient::onTransportDisconnected(const QString &reason)
{
    m_timeoutTimer.stop();
    failAllPending(reason.isEmpty() ? tr("Connection closed") : reason);

    if (m_state != ClientState::AuthFailed && m_state != ClientState::SchemaUnsupported) {
        if (!reason.isEmpty()) {
            setLastError(reason);
        }
        setState(ClientState::Disconnected);
    }
}

void MaClient::onTransportError(const QString &errorMessage)
{
    setLastError(errorMessage);
}

void MaClient::sendLoginCommand()
{
    QJsonObject args;
    args.insert(QStringLiteral("username"), m_pendingLoginUser);
    args.insert(QStringLiteral("password"), m_pendingLoginPassword);
    args.insert(QStringLiteral("device_name"), QStringLiteral("harbour-spinfish"));
    m_pendingLoginUser.clear();
    m_pendingLoginPassword.fill(QChar(0));
    m_pendingLoginPassword.clear();

    sendCommand(QStringLiteral("auth/login"), args, this, [this](const QJsonValue &result, const QString &error) {
        if (!error.isEmpty()) {
            if (m_transport) {
                m_transport->haltReconnect();
            }
            setLastError(error);
            setState(ClientState::AuthFailed);
            emit authenticationFailed(error);
            return;
        }

        const QJsonObject resObj = result.toObject();
        QString token = resObj.value(QStringLiteral("access_token")).toString();
        if (token.isEmpty()) {
            token = resObj.value(QStringLiteral("token")).toString();
        }
        const bool explicitFail = resObj.contains(QStringLiteral("success"))
                                  && !resObj.value(QStringLiteral("success")).toBool(true);
        const QString errMsg = resObj.value(QStringLiteral("error")).toString();
        if (explicitFail || !errMsg.isEmpty() || token.isEmpty()) {
            const QString msg = !errMsg.isEmpty() ? errMsg : tr("Invalid username or password");
            if (m_transport) {
                m_transport->haltReconnect();
            }
            setLastError(msg);
            setState(ClientState::AuthFailed);
            emit authenticationFailed(msg);
            return;
        }

        m_accessToken = token;
        sendAuthCommand();
    });
}

void MaClient::sendAuthCommand()
{
    QJsonObject args;
    args.insert(QStringLiteral("token"), m_accessToken);

    sendCommand(QStringLiteral("auth"), args, this, [this](const QJsonValue &result, const QString &error) {
        if (!error.isEmpty()) {
            // Stop reconnect loops immediately on auth errors so an invalid token
            // sends the user back to ConnectPage instead of hammering the server.
            if (m_transport) {
                m_transport->haltReconnect();
            }
            setLastError(error);
            setState(ClientState::AuthFailed);
            emit authenticationFailed(error);
            return;
        }

        if (result.isObject()) {
            const QJsonObject resObj = result.toObject();
            if (resObj.contains(QStringLiteral("authenticated"))
                && !resObj.value(QStringLiteral("authenticated")).toBool(true)) {
                const QString msg = tr("Authentication rejected by server");
                if (m_transport) {
                    m_transport->haltReconnect();
                }
                setLastError(msg);
                setState(ClientState::AuthFailed);
                emit authenticationFailed(msg);
                return;
            }
        }

        setState(ClientState::CheckingServerInfo);
        sendServerInfoCommand();
    });
}

void MaClient::sendServerInfoCommand()
{
    sendCommand(QStringLiteral("server/info"), QJsonObject(), this,
                [this](const QJsonValue &result, const QString &error) {
        if (!error.isEmpty()) {
            // Some MA versions push an unsolicited ServerInfoMessage right on connect;
            // if we already captured a valid schema_version from that, accept it.
            if (m_schemaVersion >= kMinSchemaVersion) {
                // Server already sent unsolicited ServerInfoMessage on connect.
                setState(ClientState::Ready);
                QJsonObject info;
                info.insert(QStringLiteral("schema_version"), m_schemaVersion);
                info.insert(QStringLiteral("server_version"), m_serverVersion);
                info.insert(QStringLiteral("server_id"), m_serverId);
                emit authenticated(info);
                return;
            }
            if (m_transport) {
                m_transport->disconnectFromServer();
            }
            setLastError(error);
            setState(ClientState::Disconnected);
            return;
        }

        if (!result.isObject()) {
            const QString msg = tr("Invalid server/info response");
            setLastError(msg);
            setState(ClientState::SchemaUnsupported);
            emit schemaTooOld(0, kMinSchemaVersion);
            return;
        }

        const QJsonObject info = result.toObject();
        handleServerInfoObject(info);
        if (m_schemaVersion < kMinSchemaVersion) {
            if (m_transport) {
                m_transport->haltReconnect();
            }
            const QString msg = tr("Server schema version %1 is older than required %2")
                                    .arg(m_schemaVersion)
                                    .arg(kMinSchemaVersion);
            setLastError(msg);
            setState(ClientState::SchemaUnsupported);
            emit schemaTooOld(m_schemaVersion, kMinSchemaVersion);
            return;
        }

        setLastError(QString());
        setState(ClientState::Ready);
        emit authenticated(info);
    });
}

void MaClient::handleServerInfoObject(const QJsonObject &info)
{
    m_schemaVersion = info.value(QStringLiteral("schema_version")).toInt(m_schemaVersion);
    if (info.contains(QStringLiteral("server_version"))) {
        m_serverVersion = info.value(QStringLiteral("server_version")).toString();
    }
    if (info.contains(QStringLiteral("server_id"))) {
        m_serverId = info.value(QStringLiteral("server_id")).toString();
    }
    emit serverInfoChanged();
}

void MaClient::onTextMessageReceived(const QString &message)
{
    QJsonParseError parseErr;
    const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8(), &parseErr);
    if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
        return;
    }

    const QJsonObject obj = doc.object();

    if (obj.contains(QStringLiteral("message_id"))) {
        const QString msgId = obj.value(QStringLiteral("message_id")).toVariant().toString();
        if (!m_pendingCalls.contains(msgId)) {
            return;
        }
        const PendingCall call = m_pendingCalls.take(msgId);
        if (call.destroyConn) {
            QObject::disconnect(call.destroyConn);
        }
        const int rttMs = static_cast<int>(qMax<qint64>(0, m_clock.elapsed() - call.sentAtMs));
        m_lastRpcLatencyMs = rttMs;
        m_avgRpcLatencyMs = (m_avgRpcLatencyMs < 0.0)
                                ? static_cast<double>(rttMs)
                                : (m_avgRpcLatencyMs * 0.8 + static_cast<double>(rttMs) * 0.2);

        if (m_pendingCalls.isEmpty()) {
            m_timeoutTimer.stop();
            m_armedDeadlineMs = 0;
        }
        if (call.hasContext && call.context.isNull()) {
            return;
        }

        if (obj.contains(QStringLiteral("error_code")) && !obj.value(QStringLiteral("error_code")).isNull()) {
            ++m_totalCommandErrors;
            const QString errCode = obj.value(QStringLiteral("error_code")).toVariant().toString();
            const QString details = obj.value(QStringLiteral("details")).toString();
            const QString errMsg = !details.isEmpty()
                                       ? details
                                       : tr("Server error (%1)").arg(errCode);
            qCDebug(lcSpinfishMa) << "RPC error for" << call.command << "in" << rttMs << "ms:" << errMsg;
            if (call.callback) {
                call.callback(QJsonValue(), errMsg);
            }
            return;
        }

        qCDebug(lcSpinfishMa) << "RPC ok:" << call.command << "in" << rttMs << "ms";
        if (call.callback) {
            call.callback(obj.value(QStringLiteral("result")), QString());
        }
        return;
    }

    if (obj.contains(QStringLiteral("event"))) {
        handleEventMessage(obj);
        return;
    }

    if (obj.contains(QStringLiteral("schema_version")) || obj.contains(QStringLiteral("server_version"))) {
        handleServerInfoObject(obj);
    }
}

void MaClient::handleEventMessage(const QJsonObject &msg)
{
    const QString eventName = msg.value(QStringLiteral("event")).toString();
    const QString objectId = msg.value(QStringLiteral("object_id")).toVariant().toString();
    const QJsonValue data = msg.value(QStringLiteral("data"));

    emit eventReceived(eventName, objectId, data);

    if (eventName == QLatin1String("player_added")) {
        emit playerAdded(data.toObject());
    } else if (eventName == QLatin1String("player_updated")) {
        emit playerUpdated(data.toObject());
    } else if (eventName == QLatin1String("player_removed")) {
        emit playerRemoved(objectId.isEmpty() ? data.toVariant().toString() : objectId);
    } else if (eventName == QLatin1String("queue_added")) {
        emit queueAdded(data.toObject());
    } else if (eventName == QLatin1String("queue_updated")) {
        emit queueUpdated(data.toObject());
    } else if (eventName == QLatin1String("queue_items_updated")) {
        emit queueItemsUpdated(data.toObject());
    } else if (eventName == QLatin1String("media_item_added")) {
        emit mediaItemAdded(data);
    } else if (eventName == QLatin1String("media_item_updated")) {
        emit mediaItemUpdated(data);
    } else if (eventName == QLatin1String("media_item_deleted")) {
        emit mediaItemDeleted(data);
    }
}

void MaClient::onTimeoutSweep()
{
    m_armedDeadlineMs = 0;
    const qint64 now = m_clock.elapsed();
    QStringList expiredIds;
    for (auto it = m_pendingCalls.cbegin(); it != m_pendingCalls.cend(); ++it) {
        if (now >= it->deadlineMs) {
            expiredIds.append(it.key());
        }
    }
    for (const QString &id : expiredIds) {
        const PendingCall call = m_pendingCalls.take(id);
        if (call.destroyConn) {
            QObject::disconnect(call.destroyConn);
        }
        ++m_totalCommandTimeouts;
        qCDebug(lcSpinfishMa) << "RPC timeout for command:" << call.command;
        if (call.hasContext && call.context.isNull()) {
            continue;
        }
        if (call.callback) {
            call.callback(QJsonValue(),
                          tr("Request '%1' timed out").arg(call.command));
        }
    }
    rearmTimeoutTimer();
}

void MaClient::rearmTimeoutTimer()
{
    if (m_pendingCalls.isEmpty()) {
        m_timeoutTimer.stop();
        m_armedDeadlineMs = 0;
        return;
    }
    qint64 earliest = std::numeric_limits<qint64>::max();
    for (auto it = m_pendingCalls.cbegin(); it != m_pendingCalls.cend(); ++it) {
        if (it->deadlineMs < earliest) {
            earliest = it->deadlineMs;
        }
    }
    if (m_timeoutTimer.isActive() && m_armedDeadlineMs > 0 && m_armedDeadlineMs <= earliest) {
        return;
    }
    const qint64 now = m_clock.elapsed();
    const qint64 delayMs = qBound<qint64>(1, earliest - now, std::numeric_limits<int>::max());
    m_armedDeadlineMs = earliest;
    m_timeoutTimer.start(static_cast<int>(delayMs));
}

void MaClient::failAllPending(const QString &reason)
{
    if (m_pendingCalls.isEmpty()) {
        m_timeoutTimer.stop();
        m_armedDeadlineMs = 0;
        return;
    }
    const QHash<QString, PendingCall> pending = m_pendingCalls;
    m_pendingCalls.clear();
    m_timeoutTimer.stop();
    m_armedDeadlineMs = 0;
    for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
        if (it->destroyConn) {
            QObject::disconnect(it->destroyConn);
        }
        if (it->hasContext && it->context.isNull()) {
            continue;
        }
        if (it->callback) {
            it->callback(QJsonValue(), reason);
        }
    }
}

void MaClient::setState(ClientState state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    qCDebug(lcSpinfishMa) << "MaClient state ->" << stateLabel();
    emit stateChanged(m_state);
}

void MaClient::setLastError(const QString &error)
{
    if (m_lastError == error) {
        return;
    }
    m_lastError = error;
    if (!error.isEmpty()) {
        qCDebug(lcSpinfishMa) << "MaClient error:" << error;
    }
    emit lastErrorChanged();
}

} // namespace ma
