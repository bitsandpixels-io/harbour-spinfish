#include "transport/WebRtcSession.h"

#include "app/DebugLog.h"
#include "app/SettingsStore.h"
#include "transport/TlsUtils.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QMetaObject>
#include <QPointer>
#include <QWebSocket>

#include <rtc/rtc.hpp>

#include <algorithm>
#include <cstring>

namespace ma {

namespace {
constexpr int kInitialBackoffMs = 1000;
constexpr int kMaxBackoffMs = 30000;

QMap<QString, QString> jsonObjectToHeaderMap(const QJsonObject &obj)
{
    QMap<QString, QString> out;
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        out.insert(it.key(), it.value().toVariant().toString());
    }
    return out;
}

std::vector<rtc::IceServer> buildIceServers(const QJsonArray &iceServersJson)
{
    std::vector<rtc::IceServer> servers;
    for (const QJsonValue &entryVal : iceServersJson) {
        if (!entryVal.isObject()) {
            continue;
        }
        const QJsonObject entry = entryVal.toObject();
        const QString username = entry.value(QStringLiteral("username")).toString();
        const QString credential = entry.value(QStringLiteral("credential")).toString();
        QStringList urls;
        const QJsonValue urlsVal = entry.value(QStringLiteral("urls"));
        if (urlsVal.isString()) {
            urls.append(urlsVal.toString());
        } else if (urlsVal.isArray()) {
            const QJsonArray arr = urlsVal.toArray();
            for (const QJsonValue &u : arr) {
                if (u.isString()) {
                    urls.append(u.toString());
                }
            }
        }
        for (const QString &urlStr : urls) {
            try {
                rtc::IceServer srv(urlStr.toStdString());
                // libjuice supports STUN and UDP TURN only.
                if (srv.type == rtc::IceServer::Type::Turn
                    && srv.relayType != rtc::IceServer::RelayType::TurnUdp) {
                    continue;
                }
                if (!username.isEmpty()) {
                    srv.username = username.toStdString();
                }
                if (!credential.isEmpty()) {
                    srv.password = credential.toStdString();
                }
                servers.push_back(std::move(srv));
            } catch (const std::exception &) {
                continue;
            }
        }
    }

    if (servers.empty()) {
        servers.emplace_back("stun:stun.l.google.com:19302");
        servers.emplace_back("stun:stun.cloudflare.com:3478");
    }
    return servers;
}
} // namespace

WebRtcSession::WebRtcSession(SettingsStore *settings, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_signalingWs(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this))
{
    qRegisterMetaType<quint64>("quint64");

    m_reconnectTimer.setTimerType(Qt::CoarseTimer);
    m_reconnectTimer.setSingleShot(true);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &WebRtcSession::onReconnectTimer);

    m_connectTimer.setSingleShot(true);
    m_connectTimer.setInterval(kConnectTimeoutMs);
    connect(&m_connectTimer, &QTimer::timeout, this, &WebRtcSession::onConnectTimeout);

    connect(m_signalingWs.get(), &QWebSocket::connected,
            this, &WebRtcSession::onSignalingConnected);
    connect(m_signalingWs.get(), &QWebSocket::disconnected,
            this, &WebRtcSession::onSignalingDisconnected);
    connect(m_signalingWs.get(), &QWebSocket::textMessageReceived,
            this, &WebRtcSession::onSignalingTextReceived);
    connect(m_signalingWs.get(),
            static_cast<void (QWebSocket::*)(QAbstractSocket::SocketError)>(&QWebSocket::error),
            this, &WebRtcSession::onSignalingError);
    connect(m_signalingWs.get(), &QWebSocket::sslErrors,
            this, &WebRtcSession::onSignalingSslErrors);
}

WebRtcSession::~WebRtcSession()
{
    m_reconnectTimer.stop();
    m_connectTimer.stop();
    // Bump generation & reset libdatachannel callbacks BEFORE member teardown so
    // background ICE/SCTP threads can't fire into a half-destroyed WebRtcSession.
    ++m_generation;
    teardownPeerConnection(false, QString());
    if (m_signalingWs) {
        m_signalingWs->abort();
    }
    failAllHttpRequests(tr("WebRTC session destroyed"));
    flushEnsureCallbacks(false, tr("WebRTC session destroyed"));
}

void WebRtcSession::setSignalingUrl(const QUrl &url)
{
    m_signalingUrlOverride = url;
}

QUrl WebRtcSession::signalingUrl() const
{
    if (m_signalingUrlOverride.isValid()) {
        return m_signalingUrlOverride;
    }
    if (m_settings) {
        const QUrl configured(m_settings->signalingUrl());
        if (configured.isValid() && !configured.host().isEmpty()) {
            return configured;
        }
    }
    return QUrl(QString::fromLatin1(kDefaultSignalingUrl));
}

IMaTransport::ConnectionState WebRtcSession::apiState() const
{
    return m_apiState;
}

QString WebRtcSession::remoteId() const
{
    return m_remoteId;
}

bool WebRtcSession::isSendspinChannelOpen() const
{
    return m_sendspinChannel && m_sendspinChannel->isOpen();
}

namespace {
QString peerStateToString(rtc::PeerConnection::State s)
{
    switch (s) {
    case rtc::PeerConnection::State::New: return QStringLiteral("New");
    case rtc::PeerConnection::State::Connecting: return QStringLiteral("Connecting");
    case rtc::PeerConnection::State::Connected: return QStringLiteral("Connected");
    case rtc::PeerConnection::State::Disconnected: return QStringLiteral("Disconnected");
    case rtc::PeerConnection::State::Failed: return QStringLiteral("Failed");
    case rtc::PeerConnection::State::Closed: return QStringLiteral("Closed");
    }
    return QStringLiteral("Unknown");
}

QString iceStateToString(rtc::PeerConnection::IceState s)
{
    switch (s) {
    case rtc::PeerConnection::IceState::New: return QStringLiteral("New");
    case rtc::PeerConnection::IceState::Checking: return QStringLiteral("Checking");
    case rtc::PeerConnection::IceState::Connected: return QStringLiteral("Connected");
    case rtc::PeerConnection::IceState::Completed: return QStringLiteral("Completed");
    case rtc::PeerConnection::IceState::Failed: return QStringLiteral("Failed");
    case rtc::PeerConnection::IceState::Disconnected: return QStringLiteral("Disconnected");
    case rtc::PeerConnection::IceState::Closed: return QStringLiteral("Closed");
    }
    return QStringLiteral("Unknown");
}

QString gatheringStateToString(rtc::PeerConnection::GatheringState s)
{
    switch (s) {
    case rtc::PeerConnection::GatheringState::New: return QStringLiteral("New");
    case rtc::PeerConnection::GatheringState::InProgress: return QStringLiteral("InProgress");
    case rtc::PeerConnection::GatheringState::Complete: return QStringLiteral("Complete");
    }
    return QStringLiteral("Unknown");
}

QString candidateTypeToString(rtc::Candidate::Type t)
{
    switch (t) {
    case rtc::Candidate::Type::Host: return QStringLiteral("host");
    case rtc::Candidate::Type::ServerReflexive: return QStringLiteral("srflx");
    case rtc::Candidate::Type::PeerReflexive: return QStringLiteral("prflx");
    case rtc::Candidate::Type::Relayed: return QStringLiteral("relay");
    case rtc::Candidate::Type::Unknown:
    default: return QStringLiteral("unknown");
    }
}
} // namespace

QVariantMap WebRtcSession::diagnosticsInfo() const
{
    QVariantMap info;
    info.insert(QStringLiteral("active"), m_pc != nullptr);
    info.insert(QStringLiteral("remoteId"), m_remoteId);
    info.insert(QStringLiteral("signalingUrl"), signalingUrl().toString());

    QString sigState = QStringLiteral("Disconnected");
    if (m_signalingWs) {
        switch (m_signalingWs->state()) {
        case QAbstractSocket::ConnectedState:
            sigState = QStringLiteral("Connected");
            break;
        case QAbstractSocket::ConnectingState:
        case QAbstractSocket::HostLookupState:
            sigState = QStringLiteral("Connecting");
            break;
        case QAbstractSocket::ClosingState:
            sigState = QStringLiteral("Closing");
            break;
        default:
            break;
        }
    }
    info.insert(QStringLiteral("signalingState"), sigState);
    info.insert(QStringLiteral("apiChannelOpen"), m_apiChannel && m_apiChannel->isOpen());
    info.insert(QStringLiteral("httpProxyChannelOpen"), m_httpProxyChannel && m_httpProxyChannel->isOpen());
    info.insert(QStringLiteral("sendspinChannelOpen"), m_sendspinChannel && m_sendspinChannel->isOpen());
    info.insert(QStringLiteral("reconnectCount"), m_reconnectCount);
    info.insert(QStringLiteral("lastError"), m_lastError);

    if (m_pc) {
        info.insert(QStringLiteral("peerState"), peerStateToString(m_pc->state()));
        info.insert(QStringLiteral("iceState"), iceStateToString(m_pc->iceState()));
        info.insert(QStringLiteral("gatheringState"), gatheringStateToString(m_pc->gatheringState()));
        info.insert(QStringLiteral("bytesSent"), static_cast<qulonglong>(m_pc->bytesSent()));
        info.insert(QStringLiteral("bytesReceived"), static_cast<qulonglong>(m_pc->bytesReceived()));
        const auto rttOpt = m_pc->rtt();
        info.insert(QStringLiteral("rttMs"), rttOpt.has_value() ? static_cast<int>(rttOpt->count()) : -1);

        rtc::Candidate localCand;
        rtc::Candidate remoteCand;
        if (m_pc->getSelectedCandidatePair(&localCand, &remoteCand)) {
            const QString localStr = candidateTypeToString(localCand.type());
            const QString remoteStr = candidateTypeToString(remoteCand.type());
            QString pair = QStringLiteral("%1 <-> %2").arg(localStr, remoteStr);
            if (remoteCand.address().has_value()) {
                pair.append(QStringLiteral(" (%1)").arg(QString::fromStdString(*remoteCand.address())));
            }
            info.insert(QStringLiteral("candidatePair"), pair);
        } else {
            info.insert(QStringLiteral("candidatePair"), QString());
        }
    } else {
        info.insert(QStringLiteral("peerState"), QStringLiteral("None"));
        info.insert(QStringLiteral("iceState"), QStringLiteral("None"));
        info.insert(QStringLiteral("gatheringState"), QStringLiteral("None"));
        info.insert(QStringLiteral("bytesSent"), static_cast<qulonglong>(0));
        info.insert(QStringLiteral("bytesReceived"), static_cast<qulonglong>(0));
        info.insert(QStringLiteral("rttMs"), -1);
        info.insert(QStringLiteral("candidatePair"), QString());
    }
    return info;
}

void WebRtcSession::connectToRemote(const QString &remoteId)
{
    const QString normalized = WebRtcUtils::normalizeRemoteId(remoteId);
    if (normalized.isEmpty()) {
        emit apiTransportError(tr("Invalid Music Assistant Remote ID"));
        setApiState(IMaTransport::ConnectionState::Disconnected);
        flushEnsureCallbacks(false, tr("Invalid Music Assistant Remote ID"));
        return;
    }

    if (m_remoteId == normalized && m_shouldBeConnected) {
        if (m_apiState == IMaTransport::ConnectionState::Connected) {
            emit apiConnected();
            flushEnsureCallbacks(true, QString());
            return;
        }
        if (m_apiState == IMaTransport::ConnectionState::Connecting) {
            return;
        }
    }

    m_reconnectTimer.stop();
    m_connectTimer.stop();
    m_remoteId = normalized;
    m_shouldBeConnected = true;
    m_reconnectHalted = false;
    m_tlsRejected = false;
    m_reconnectCount = 0;
    m_lastError.clear();
    resetBackoff();

    qCDebug(lcSpinfishWebRtc) << "WebRTC connecting to Remote ID:" << normalized
                              << "signaling:" << signalingUrl().toString();
    startAttempt();
}

void WebRtcSession::ensureApiConnected(const QString &remoteId, ConnectCallback callback)
{
    const QString normalized = WebRtcUtils::normalizeRemoteId(remoteId);
    if (normalized.isEmpty()) {
        if (callback) {
            callback(false, tr("Invalid Music Assistant Remote ID"));
        }
        return;
    }
    if (m_remoteId == normalized && m_apiState == IMaTransport::ConnectionState::Connected) {
        if (callback) {
            callback(true, QString());
        }
        return;
    }
    if (callback) {
        m_ensureCallbacks.append(std::move(callback));
    }
    connectToRemote(normalized);
}

void WebRtcSession::disconnectFromRemote()
{
    m_shouldBeConnected = false;
    m_reconnectHalted = false;
    m_reconnectTimer.stop();
    m_connectTimer.stop();
    resetBackoff();
    ++m_generation;

    teardownPeerConnection(false, QString());
    if (m_signalingWs && m_signalingWs->state() != QAbstractSocket::UnconnectedState) {
        m_signalingWs->close();
    }
    setApiState(IMaTransport::ConnectionState::Disconnected);
    failAllHttpRequests(tr("Disconnected"));
    flushEnsureCallbacks(false, tr("Disconnected"));
}

void WebRtcSession::haltReconnect()
{
    m_reconnectHalted = true;
    m_shouldBeConnected = false;
    m_reconnectTimer.stop();
    m_connectTimer.stop();
    resetBackoff();
    ++m_generation;

    teardownPeerConnection(false, QString());
    if (m_signalingWs && m_signalingWs->state() != QAbstractSocket::UnconnectedState) {
        m_signalingWs->close();
    }
    setApiState(IMaTransport::ConnectionState::Disconnected);
    failAllHttpRequests(tr("Disconnected"));
    flushEnsureCallbacks(false, tr("Disconnected"));
}

void WebRtcSession::sendApiTextMessage(const QString &message)
{
    if (!m_apiChannel || !m_apiChannel->isOpen()) {
        return;
    }
    const QByteArray utf8 = message.toUtf8();
    if (utf8.size() >= WebRtcUtils::kDataChannelInboundMaxBytes) {
        emit apiTransportError(tr("Outgoing message exceeds WebRTC DataChannel limit"));
        return;
    }
    const size_t maxMsg = m_apiChannel->maxMessageSize();
    const int limit = maxMsg > 0 ? static_cast<int>(std::min<size_t>(maxMsg, WebRtcUtils::kDataChannelChunkSize))
                                 : WebRtcUtils::kDataChannelChunkSize;
    const QStringList frames = WebRtcUtils::buildChunkFrames(utf8, limit, ++m_chunkGroupSeq);
    for (const QString &frame : frames) {
        try {
            m_apiChannel->send(frame.toStdString());
        } catch (const std::exception &ex) {
            emit apiTransportError(QString::fromUtf8(ex.what()));
            break;
        }
    }
}

void WebRtcSession::sendHttpRequest(const QString &method,
                                    const QString &path,
                                    const QMap<QString, QString> &headers,
                                    HttpProxyCallback callback)
{
    if (!callback) {
        return;
    }

    // Prefer the dedicated binary "http_proxy" channel once open so large cover art
    // blobs don't head-of-line-block JSON RPC traffic on "ma-api".
    std::shared_ptr<rtc::DataChannel> channel;
    bool onProxyChannel = false;
    if (m_httpProxyChannel && m_httpProxyChannel->isOpen()) {
        channel = m_httpProxyChannel;
        onProxyChannel = true;
    } else if (m_apiChannel && m_apiChannel->isOpen()) {
        channel = m_apiChannel;
        onProxyChannel = false;
    } else {
        callback(0, QMap<QString, QString>(), QByteArray(), tr("WebRTC DataChannel is not open"));
        return;
    }

    const QString reqId = QStringLiteral("req_%1").arg(m_nextHttpReqId++);
    QJsonObject hdrObj;
    for (auto it = headers.cbegin(); it != headers.cend(); ++it) {
        hdrObj.insert(it.key(), it.value());
    }
    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("http-proxy-request"));
    req.insert(QStringLiteral("id"), reqId);
    req.insert(QStringLiteral("method"), method.isEmpty() ? QStringLiteral("GET") : method);
    req.insert(QStringLiteral("path"), path.startsWith(QLatin1Char('/')) ? path : (QLatin1Char('/') + path));
    req.insert(QStringLiteral("headers"), hdrObj);

    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(kHttpProxyTimeoutMs);
    connect(timer, &QTimer::timeout, this, [this, reqId]() {
        if (!m_pendingHttpRequests.contains(reqId)) {
            return;
        }
        PendingHttpRequest pending = m_pendingHttpRequests.take(reqId);
        if (pending.timer) {
            pending.timer->deleteLater();
        }
        if (m_pendingProxyBody && m_pendingProxyBody->id == reqId) {
            m_pendingProxyBody.reset();
        }
        if (pending.callback) {
            pending.callback(0, QMap<QString, QString>(), QByteArray(), tr("HTTP proxy request timed out"));
        }
    });

    PendingHttpRequest entry;
    entry.callback = std::move(callback);
    entry.onProxyChannel = onProxyChannel;
    entry.timer = timer;
    m_pendingHttpRequests.insert(reqId, std::move(entry));
    timer->start();

    const std::string payload = QJsonDocument(req).toJson(QJsonDocument::Compact).toStdString();
    try {
        channel->send(payload);
    } catch (const std::exception &ex) {
        PendingHttpRequest failed = m_pendingHttpRequests.take(reqId);
        if (failed.timer) {
            failed.timer->stop();
            failed.timer->deleteLater();
        }
        if (failed.callback) {
            failed.callback(0, QMap<QString, QString>(), QByteArray(), QString::fromUtf8(ex.what()));
        }
    }
}

void WebRtcSession::openSendspinChannel()
{
    m_sendspinRequested = true;
    if (m_sendspinChannel) {
        if (m_sendspinChannel->isOpen()) {
            emit sendspinOpened();
            return;
        }
        if (!m_sendspinChannel->isClosed()) {
            return;
        }
        m_sendspinChannel->resetCallbacks();
        m_sendspinChannel.reset();
    }

    if (!m_pc || m_apiState != IMaTransport::ConnectionState::Connected) {
        emit sendspinError(tr("WebRTC connection is not active"));
        return;
    }

    try {
        auto ch = m_pc->createDataChannel("sendspin");
        m_sendspinChannel = ch;
        QPointer<WebRtcSession> guard(this);
        const quint64 gen = m_generation;
        ch->onOpen([guard, gen]() {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(guard.data(), "handleSendspinChannelOpen",
                                      Qt::QueuedConnection, Q_ARG(quint64, gen));
        });
        ch->onClosed([guard, gen]() {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(guard.data(), "handleSendspinChannelClosed",
                                      Qt::QueuedConnection,
                                      Q_ARG(quint64, gen),
                                      Q_ARG(QString, tr("Sendspin DataChannel closed")));
        });
        ch->onError([guard, gen](std::string err) {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(guard.data(), "handleSendspinChannelError",
                                      Qt::QueuedConnection,
                                      Q_ARG(quint64, gen),
                                      Q_ARG(QString, QString::fromStdString(err)));
        });
        ch->onMessage(
            [guard, gen](rtc::binary bin) {
                if (!guard) {
                    return;
                }
                const QByteArray bytes(reinterpret_cast<const char *>(bin.data()), static_cast<int>(bin.size()));
                QMetaObject::invokeMethod(guard.data(), "handleSendspinChannelBinary",
                                          Qt::QueuedConnection,
                                          Q_ARG(quint64, gen),
                                          Q_ARG(QByteArray, bytes));
            },
            [guard, gen](std::string str) {
                if (!guard) {
                    return;
                }
                QMetaObject::invokeMethod(guard.data(), "handleSendspinChannelText",
                                          Qt::QueuedConnection,
                                          Q_ARG(quint64, gen),
                                          Q_ARG(QString, QString::fromStdString(str)));
            });
        if (ch->isOpen()) {
            onSendspinChannelOpen(gen);
        }
    } catch (const std::exception &ex) {
        emit sendspinError(QString::fromUtf8(ex.what()));
    }
}

void WebRtcSession::closeSendspinChannel()
{
    m_sendspinRequested = false;
    if (m_sendspinChannel) {
        m_sendspinChannel->resetCallbacks();
        try {
            m_sendspinChannel->close();
        } catch (const std::exception &) {
        }
        m_sendspinChannel.reset();
    }
}

void WebRtcSession::sendSendspinText(const QString &json)
{
    if (!m_sendspinChannel || !m_sendspinChannel->isOpen()) {
        return;
    }
    try {
        m_sendspinChannel->send(json.toStdString());
    } catch (const std::exception &ex) {
        emit sendspinError(QString::fromUtf8(ex.what()));
    }
}

void WebRtcSession::sendSendspinBinary(const QByteArray &data)
{
    if (!m_sendspinChannel || !m_sendspinChannel->isOpen()) {
        return;
    }
    try {
        m_sendspinChannel->send(reinterpret_cast<const rtc::byte *>(data.constData()),
                                static_cast<size_t>(data.size()));
    } catch (const std::exception &ex) {
        emit sendspinError(QString::fromUtf8(ex.what()));
    }
}

void WebRtcSession::onOnlineStateChanged(bool isOnline)
{
    m_isOnline = isOnline;
    if (!isOnline) {
        m_reconnectTimer.stop();
        return;
    }
    if (!m_shouldBeConnected || m_reconnectHalted || m_tlsRejected) {
        return;
    }
    if (m_apiState == IMaTransport::ConnectionState::Disconnected) {
        m_reconnectTimer.stop();
        resetBackoff();
        startAttempt();
    }
}

void WebRtcSession::onAppActivated()
{
    if (!m_isOnline || !m_shouldBeConnected || m_reconnectHalted || m_tlsRejected) {
        return;
    }
    if (m_apiState == IMaTransport::ConnectionState::Disconnected) {
        m_reconnectTimer.stop();
        resetBackoff();
        startAttempt();
    }
}

void WebRtcSession::startAttempt()
{
    const QUrl sigUrl = signalingUrl();
    if (!sigUrl.isValid() || m_remoteId.isEmpty()) {
        emit apiTransportError(tr("Invalid WebRTC signaling URL"));
        setApiState(IMaTransport::ConnectionState::Disconnected);
        flushEnsureCallbacks(false, tr("Invalid WebRTC signaling URL"));
        return;
    }

    ++m_generation;
    teardownPeerConnection(false, QString());
    m_tlsRejected = false;

    if (m_signalingWs->state() != QAbstractSocket::UnconnectedState) {
        m_signalingWs->abort();
    }

    setApiState(IMaTransport::ConnectionState::Connecting);
    m_connectTimer.start();
    // Use open(const QUrl &) — QtWebSockets 5.5.1 compatible.
    m_signalingWs->open(sigUrl);
}

void WebRtcSession::teardownPeerConnection(bool notifyApiDisconnect, const QString &reason)
{
    m_sessionId.clear();
    m_remoteDescriptionSet = false;
    m_httpProxyChannelRequested = false;
    m_iceCandidateBuffer.clear();
    m_apiChunkAssembler.reset();
    m_pendingProxyBody.reset();

    if (m_sendspinChannel) {
        m_sendspinChannel->resetCallbacks();
        try {
            m_sendspinChannel->close();
        } catch (const std::exception &) {
        }
        m_sendspinChannel.reset();
    }
    if (m_httpProxyChannel) {
        m_httpProxyChannel->resetCallbacks();
        try {
            m_httpProxyChannel->close();
        } catch (const std::exception &) {
        }
        m_httpProxyChannel.reset();
    }
    if (m_apiChannel) {
        m_apiChannel->resetCallbacks();
        try {
            m_apiChannel->close();
        } catch (const std::exception &) {
        }
        m_apiChannel.reset();
    }
    if (m_pc) {
        m_pc->resetCallbacks();
        try {
            m_pc->close();
        } catch (const std::exception &) {
        }
        m_pc.reset();
    }

    const bool notifySendspinClosed = notifyApiDisconnect && m_sendspinRequested;
    m_sendspinRequested = false;

    if (notifyApiDisconnect) {
        setApiState(IMaTransport::ConnectionState::Disconnected);
        if (notifySendspinClosed) {
            emit sendspinClosed(reason);
        }
        emit apiDisconnected(reason);
    }
}

void WebRtcSession::onSignalingConnected()
{
    if (!m_shouldBeConnected || m_remoteId.isEmpty()) {
        return;
    }
    QJsonObject req;
    req.insert(QStringLiteral("type"), QStringLiteral("connect-request"));
    req.insert(QStringLiteral("remoteId"), m_remoteId);
    sendJsonToSignaling(req);
}

void WebRtcSession::onSignalingDisconnected()
{
    // If the PeerConnection is already up and connected, signaling closure does
    // not break the P2P DataChannel. Only fail/reconnect if we were still connecting.
    if (m_apiState == IMaTransport::ConnectionState::Connecting) {
        m_connectTimer.stop();
        const QString reason = m_signalingWs && !m_signalingWs->closeReason().isEmpty()
                                   ? m_signalingWs->closeReason()
                                   : tr("Signaling connection closed");
        teardownPeerConnection(true, reason);
        flushEnsureCallbacks(false, reason);
        if (m_shouldBeConnected && !m_reconnectHalted && !m_tlsRejected) {
            scheduleReconnect();
        }
    }
}

void WebRtcSession::onSignalingTextReceived(const QString &message)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return;
    }
    const QJsonObject obj = doc.object();
    const QString type = obj.value(QStringLiteral("type")).toString();

    if (type == QLatin1String("connected")) {
        m_sessionId = obj.value(QStringLiteral("sessionId")).toString();
        createPeerConnection(obj.value(QStringLiteral("iceServers")).toArray());
        return;
    }

    if (type == QLatin1String("answer")) {
        const QJsonObject data = obj.value(QStringLiteral("data")).toObject();
        handleSignalingAnswer(data.value(QStringLiteral("sdp")).toString(),
                              data.value(QStringLiteral("type")).toString());
        return;
    }

    if (type == QLatin1String("ice-candidate")) {
        const QJsonObject data = obj.value(QStringLiteral("data")).toObject();
        handleSignalingIceCandidate(data.value(QStringLiteral("candidate")).toString(),
                                    data.value(QStringLiteral("sdpMid")).toString());
        return;
    }

    if (type == QLatin1String("peer-disconnected")) {
        m_connectTimer.stop();
        const QString reason = tr("Remote server disconnected");
        teardownPeerConnection(true, reason);
        failAllHttpRequests(reason);
        flushEnsureCallbacks(false, reason);
        if (m_shouldBeConnected && !m_reconnectHalted) {
            scheduleReconnect();
        }
        return;
    }

    if (type == QLatin1String("error")) {
        const QString errMsg = obj.value(QStringLiteral("error")).toString(
            obj.value(QStringLiteral("message")).toString(tr("Signaling error")));
        m_lastError = errMsg;
        qCDebug(lcSpinfishWebRtc) << "WebRTC signaling error:" << errMsg;
        m_connectTimer.stop();
        emit apiTransportError(errMsg);
        teardownPeerConnection(true, errMsg);
        failAllHttpRequests(errMsg);
        flushEnsureCallbacks(false, errMsg);
        if (m_shouldBeConnected && !m_reconnectHalted) {
            scheduleReconnect();
        }
    }
}

void WebRtcSession::onSignalingError(QAbstractSocket::SocketError error)
{
    Q_UNUSED(error)
    if (m_tlsRejected) {
        return;
    }
    const QString msg = m_signalingWs ? m_signalingWs->errorString() : tr("Signaling WebSocket error");
    m_lastError = msg;
    qCDebug(lcSpinfishWebRtc) << "WebRTC signaling socket error:" << msg;
    if (m_apiState == IMaTransport::ConnectionState::Connecting) {
        m_connectTimer.stop();
        emit apiTransportError(msg);
        setApiState(IMaTransport::ConnectionState::Disconnected);
        flushEnsureCallbacks(false, msg);
        if (m_shouldBeConnected && !m_reconnectHalted) {
            scheduleReconnect();
        }
    }
}

void WebRtcSession::onSignalingSslErrors(const QList<QSslError> &errors)
{
    const QUrl url = signalingUrl();
    const QString hostPort = TlsUtils::hostPortKey(url);
    const QSslCertificate cert = TlsUtils::extractPeerCertificate(
        errors, m_signalingWs ? m_signalingWs->sslConfiguration().peerCertificate() : QSslCertificate());
    const QString fingerprint = TlsUtils::sha256Fingerprint(cert);

    if (m_settings && !fingerprint.isEmpty()
        && m_settings->trustedCertFingerprint(hostPort) == fingerprint) {
        m_signalingWs->ignoreSslErrors(errors);
        return;
    }

    m_tlsRejected = true;
    m_reconnectHalted = true;
    m_shouldBeConnected = false;
    m_reconnectTimer.stop();
    m_connectTimer.stop();
    if (m_signalingWs) {
        m_signalingWs->abort();
    }
    setApiState(IMaTransport::ConnectionState::Disconnected);
    flushEnsureCallbacks(false, tr("Signaling TLS certificate is not trusted"));

    emit tlsCertificateUntrusted(hostPort,
                                 fingerprint,
                                 TlsUtils::formatCertSubject(cert),
                                 TlsUtils::summarizeSslErrors(errors));
}

void WebRtcSession::onReconnectTimer()
{
    if (!m_shouldBeConnected || m_reconnectHalted || m_tlsRejected) {
        return;
    }
    if (m_apiState == IMaTransport::ConnectionState::Disconnected) {
        ++m_reconnectCount;
        qCDebug(lcSpinfishWebRtc) << "WebRTC reconnect attempt #" << m_reconnectCount;
        startAttempt();
    }
}

void WebRtcSession::onConnectTimeout()
{
    if (m_apiState != IMaTransport::ConnectionState::Connecting) {
        return;
    }
    const QString msg = tr("WebRTC connection timed out");
    m_lastError = msg;
    qCDebug(lcSpinfishWebRtc) << msg;
    emit apiTransportError(msg);
    teardownPeerConnection(true, msg);
    if (m_signalingWs && m_signalingWs->state() != QAbstractSocket::UnconnectedState) {
        m_signalingWs->abort();
    }
    failAllHttpRequests(msg);
    flushEnsureCallbacks(false, msg);
    if (m_shouldBeConnected && !m_reconnectHalted) {
        scheduleReconnect();
    }
}

void WebRtcSession::createPeerConnection(const QJsonArray &iceServersJson)
{
    teardownPeerConnection(false, QString());

    rtc::Configuration config;
    config.iceServers = buildIceServers(iceServersJson);

    try {
        m_pc = std::make_shared<rtc::PeerConnection>(std::move(config));
    } catch (const std::exception &ex) {
        const QString msg = QString::fromUtf8(ex.what());
        emit apiTransportError(msg);
        setApiState(IMaTransport::ConnectionState::Disconnected);
        flushEnsureCallbacks(false, msg);
        return;
    }

    QPointer<WebRtcSession> guard(this);
    const quint64 gen = m_generation;

    // Gotcha: all libdatachannel callbacks fire on its internal thread pool.
    // Never touch Qt objects directly inside them—marshal to our thread via
    // QMetaObject::invokeMethod(..., Qt::QueuedConnection) (Qt 5.6 string syntax)
    // and check `m_generation` to ignore stale events from torn-down attempts.
    m_pc->onLocalDescription([guard, gen](rtc::Description desc) {
        if (!guard) {
            return;
        }
        QMetaObject::invokeMethod(guard.data(), "handlePeerLocalDescription",
                                  Qt::QueuedConnection,
                                  Q_ARG(quint64, gen),
                                  Q_ARG(QString, QString::fromStdString(desc.generateSdp())),
                                  Q_ARG(QString, QString::fromStdString(desc.typeString())));
    });

    m_pc->onLocalCandidate([guard, gen](rtc::Candidate cand) {
        if (!guard) {
            return;
        }
        QMetaObject::invokeMethod(guard.data(), "handlePeerLocalCandidate",
                                  Qt::QueuedConnection,
                                  Q_ARG(quint64, gen),
                                  Q_ARG(QString, QString::fromStdString(cand.candidate())),
                                  Q_ARG(QString, QString::fromStdString(cand.mid())));
    });

    m_pc->onStateChange([guard, gen](rtc::PeerConnection::State state) {
        if (!guard) {
            return;
        }
        if (state == rtc::PeerConnection::State::Failed
            || state == rtc::PeerConnection::State::Closed) {
            QMetaObject::invokeMethod(guard.data(), "handlePeerStateFailed",
                                      Qt::QueuedConnection,
                                      Q_ARG(quint64, gen));
        }
    });

    try {
        m_apiChannel = m_pc->createDataChannel("ma-api");
        m_apiChannel->onOpen([guard, gen]() {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(guard.data(), "handleApiChannelOpen",
                                      Qt::QueuedConnection,
                                      Q_ARG(quint64, gen));
        });
        m_apiChannel->onClosed([guard, gen]() {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(guard.data(), "handleApiChannelClosed",
                                      Qt::QueuedConnection,
                                      Q_ARG(quint64, gen),
                                      Q_ARG(QString, tr("WebRTC DataChannel closed")));
        });
        m_apiChannel->onError([guard, gen](std::string err) {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(guard.data(), "handleApiChannelError",
                                      Qt::QueuedConnection,
                                      Q_ARG(quint64, gen),
                                      Q_ARG(QString, QString::fromStdString(err)));
        });
        m_apiChannel->onMessage(
            [guard, gen](rtc::binary bin) {
                if (!guard) {
                    return;
                }
                const QString text = QString::fromUtf8(
                    reinterpret_cast<const char *>(bin.data()), static_cast<int>(bin.size()));
                QMetaObject::invokeMethod(guard.data(), "handleApiChannelMessage",
                                          Qt::QueuedConnection,
                                          Q_ARG(quint64, gen),
                                          Q_ARG(QString, text));
            },
            [guard, gen](std::string str) {
                if (!guard) {
                    return;
                }
                QMetaObject::invokeMethod(guard.data(), "handleApiChannelMessage",
                                          Qt::QueuedConnection,
                                          Q_ARG(quint64, gen),
                                          Q_ARG(QString, QString::fromStdString(str)));
            });

        m_pc->setLocalDescription(rtc::Description::Type::Offer);
    } catch (const std::exception &ex) {
        const QString msg = QString::fromUtf8(ex.what());
        emit apiTransportError(msg);
        teardownPeerConnection(true, msg);
        flushEnsureCallbacks(false, msg);
    }
}

void WebRtcSession::handlePeerLocalDescription(quint64 gen, const QString &sdp, const QString &type)
{
    onPeerLocalDescription(gen, sdp, type);
}

void WebRtcSession::handlePeerLocalCandidate(quint64 gen, const QString &candidate, const QString &sdpMid)
{
    onPeerLocalCandidate(gen, candidate, sdpMid);
}

void WebRtcSession::handlePeerStateFailed(quint64 gen)
{
    onPeerStateFailed(gen);
}

void WebRtcSession::handleApiChannelOpen(quint64 gen)
{
    onApiChannelOpen(gen);
}

void WebRtcSession::handleApiChannelClosed(quint64 gen, const QString &reason)
{
    onApiChannelClosed(gen, reason);
}

void WebRtcSession::handleApiChannelError(quint64 gen, const QString &error)
{
    onApiChannelError(gen, error);
}

void WebRtcSession::handleApiChannelMessage(quint64 gen, const QString &data)
{
    onApiChannelMessage(gen, data);
}

void WebRtcSession::handleHttpProxyChannelOpen(quint64 gen)
{
    onHttpProxyChannelOpen(gen);
}

void WebRtcSession::handleHttpProxyChannelClosed(quint64 gen)
{
    onHttpProxyChannelClosed(gen);
}

void WebRtcSession::handleHttpProxyChannelText(quint64 gen, const QString &data)
{
    onHttpProxyChannelText(gen, data);
}

void WebRtcSession::handleHttpProxyChannelBinary(quint64 gen, const QByteArray &data)
{
    onHttpProxyChannelBinary(gen, data);
}

void WebRtcSession::handleSendspinChannelOpen(quint64 gen)
{
    onSendspinChannelOpen(gen);
}

void WebRtcSession::handleSendspinChannelClosed(quint64 gen, const QString &reason)
{
    onSendspinChannelClosed(gen, reason);
}

void WebRtcSession::handleSendspinChannelError(quint64 gen, const QString &error)
{
    onSendspinChannelError(gen, error);
}

void WebRtcSession::handleSendspinChannelText(quint64 gen, const QString &data)
{
    onSendspinChannelText(gen, data);
}

void WebRtcSession::handleSendspinChannelBinary(quint64 gen, const QByteArray &data)
{
    onSendspinChannelBinary(gen, data);
}

void WebRtcSession::onPeerLocalDescription(quint64 gen, const QString &sdp, const QString &type)
{
    if (gen != m_generation) {
        return;
    }
    QJsonObject data;
    data.insert(QStringLiteral("type"), type);
    data.insert(QStringLiteral("sdp"), sdp);

    QJsonObject msg;
    msg.insert(QStringLiteral("type"), QStringLiteral("offer"));
    msg.insert(QStringLiteral("remoteId"), m_remoteId);
    if (!m_sessionId.isEmpty()) {
        msg.insert(QStringLiteral("sessionId"), m_sessionId);
    }
    msg.insert(QStringLiteral("data"), data);
    sendJsonToSignaling(msg);
}

void WebRtcSession::onPeerLocalCandidate(quint64 gen, const QString &candidate, const QString &sdpMid)
{
    if (gen != m_generation || candidate.isEmpty()) {
        return;
    }
    QJsonObject data;
    data.insert(QStringLiteral("candidate"), candidate);
    if (!sdpMid.isEmpty()) {
        data.insert(QStringLiteral("sdpMid"), sdpMid);
    }

    QJsonObject msg;
    msg.insert(QStringLiteral("type"), QStringLiteral("ice-candidate"));
    msg.insert(QStringLiteral("remoteId"), m_remoteId);
    if (!m_sessionId.isEmpty()) {
        msg.insert(QStringLiteral("sessionId"), m_sessionId);
    }
    msg.insert(QStringLiteral("data"), data);
    sendJsonToSignaling(msg);
}

void WebRtcSession::handleSignalingAnswer(const QString &sdp, const QString &type)
{
    if (!m_pc) {
        return;
    }
    QString sanitizedSdp;
    QString verifyErr;
    // Security gate: verify the remote DTLS SHA-256 fingerprint matches our Remote ID
    // *before* handing the SDP to libdatachannel—this blocks MITM/signaling swaps early.
    if (!WebRtcUtils::verifyAndSanitizeSdp(sdp, m_remoteId, &sanitizedSdp, &verifyErr)) {
        m_connectTimer.stop();
        m_reconnectHalted = true;
        m_shouldBeConnected = false;
        emit apiTransportError(verifyErr);
        teardownPeerConnection(true, verifyErr);
        failAllHttpRequests(verifyErr);
        flushEnsureCallbacks(false, verifyErr);
        return;
    }

    try {
        const rtc::Description::Type descType = (type == QLatin1String("pranswer"))
                                                    ? rtc::Description::Type::Pranswer
                                                    : rtc::Description::Type::Answer;
        m_pc->setRemoteDescription(rtc::Description(sanitizedSdp.toStdString(), descType));
        m_remoteDescriptionSet = true;

        for (const IceCandidatePair &pair : m_iceCandidateBuffer) {
            try {
                m_pc->addRemoteCandidate(rtc::Candidate(pair.candidate.toStdString(),
                                                        pair.sdpMid.toStdString()));
            } catch (const std::exception &) {
            }
        }
        m_iceCandidateBuffer.clear();
    } catch (const std::exception &ex) {
        const QString msg = QString::fromUtf8(ex.what());
        emit apiTransportError(msg);
        teardownPeerConnection(true, msg);
        flushEnsureCallbacks(false, msg);
    }
}

void WebRtcSession::handleSignalingIceCandidate(const QString &candidate, const QString &sdpMid)
{
    if (!m_pc || candidate.isEmpty()) {
        return;
    }
    if (!m_remoteDescriptionSet) {
        m_iceCandidateBuffer.append(IceCandidatePair{candidate, sdpMid});
        return;
    }
    try {
        m_pc->addRemoteCandidate(rtc::Candidate(candidate.toStdString(), sdpMid.toStdString()));
    } catch (const std::exception &) {
    }
}

void WebRtcSession::onPeerStateFailed(quint64 gen)
{
    if (gen != m_generation || m_apiState == IMaTransport::ConnectionState::Disconnected) {
        return;
    }
    m_connectTimer.stop();
    const QString msg = tr("WebRTC peer connection failed");
    m_lastError = msg;
    qCDebug(lcSpinfishWebRtc) << msg;
    emit apiTransportError(msg);
    teardownPeerConnection(true, msg);
    failAllHttpRequests(msg);
    flushEnsureCallbacks(false, msg);
    if (m_shouldBeConnected && !m_reconnectHalted) {
        scheduleReconnect();
    }
}

void WebRtcSession::onApiChannelOpen(quint64 gen)
{
    if (gen != m_generation) {
        return;
    }
    qCDebug(lcSpinfishWebRtc) << "WebRTC ma-api DataChannel open";
    m_lastError.clear();
    m_connectTimer.stop();
    resetBackoff();
    setApiState(IMaTransport::ConnectionState::Connected);
    emit apiConnected();
    flushEnsureCallbacks(true, QString());
}

void WebRtcSession::onApiChannelClosed(quint64 gen, const QString &reason)
{
    if (gen != m_generation || m_apiState == IMaTransport::ConnectionState::Disconnected) {
        return;
    }
    m_lastError = reason;
    qCDebug(lcSpinfishWebRtc) << "WebRTC ma-api DataChannel closed:" << reason;
    m_connectTimer.stop();
    teardownPeerConnection(true, reason);
    failAllHttpRequests(reason);
    flushEnsureCallbacks(false, reason);
    if (m_shouldBeConnected && !m_reconnectHalted) {
        scheduleReconnect();
    }
}

void WebRtcSession::onApiChannelError(quint64 gen, const QString &error)
{
    if (gen != m_generation) {
        return;
    }
    m_lastError = error;
    qCDebug(lcSpinfishWebRtc) << "WebRTC ma-api DataChannel error:" << error;
    emit apiTransportError(error);
}

void WebRtcSession::onApiChannelMessage(quint64 gen, const QString &data)
{
    if (gen != m_generation) {
        return;
    }
    QString effectiveMessage = data;
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(data.toUtf8(), &err);
    if (err.error == QJsonParseError::NoError && doc.isObject()) {
        const QJsonObject obj = doc.object();
        if (obj.value(QStringLiteral("type")).toString() == QLatin1String("__chunk__")) {
            QString assembled;
            QString chunkErr;
            const auto status = m_apiChunkAssembler.processFrame(
                obj.value(QStringLiteral("id")).toInt(),
                obj.value(QStringLiteral("seq")).toInt(),
                obj.value(QStringLiteral("count")).toInt(),
                obj.value(QStringLiteral("b64")).toString(),
                &assembled,
                &chunkErr);
            if (status == DataChannelChunkAssembler::Status::Incomplete) {
                return;
            }
            if (status == DataChannelChunkAssembler::Status::Error) {
                emit apiTransportError(chunkErr);
                onApiChannelClosed(gen, chunkErr);
                return;
            }
            effectiveMessage = assembled;
            doc = QJsonDocument::fromJson(effectiveMessage.toUtf8(), &err);
        }
    }

    if (err.error == QJsonParseError::NoError && doc.isObject()) {
        const QJsonObject obj = doc.object();
        if (obj.value(QStringLiteral("type")).toString() == QLatin1String("http-proxy-response")) {
            handleApiHttpProxyResponse(obj);
            return;
        }
        // Server sends schema_version either top-level (unsolicited ServerInfoMessage)
        // or nested inside result (reply to server/info). Either means we're ready
        // to spin up the dedicated http_proxy channel.
        if (obj.contains(QStringLiteral("schema_version"))
            || obj.value(QStringLiteral("result")).toObject().contains(QStringLiteral("schema_version"))) {
            maybeOpenHttpProxyChannel();
        }
    }

    emit apiMessageReceived(effectiveMessage);
}

void WebRtcSession::maybeOpenHttpProxyChannel()
{
    if (m_httpProxyChannelRequested) {
        return;
    }
    m_httpProxyChannelRequested = true;
    openHttpProxyChannel();
}

void WebRtcSession::openHttpProxyChannel()
{
    if (!m_pc || m_apiState != IMaTransport::ConnectionState::Connected) {
        return;
    }
    try {
        auto ch = m_pc->createDataChannel("http_proxy");
        m_httpProxyChannel = ch;
        QPointer<WebRtcSession> guard(this);
        const quint64 gen = m_generation;
        ch->onOpen([guard, gen]() {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(guard.data(), "handleHttpProxyChannelOpen",
                                      Qt::QueuedConnection,
                                      Q_ARG(quint64, gen));
        });
        ch->onClosed([guard, gen]() {
            if (!guard) {
                return;
            }
            QMetaObject::invokeMethod(guard.data(), "handleHttpProxyChannelClosed",
                                      Qt::QueuedConnection,
                                      Q_ARG(quint64, gen));
        });
        ch->onMessage(
            [guard, gen](rtc::binary bin) {
                if (!guard) {
                    return;
                }
                const QByteArray bytes(reinterpret_cast<const char *>(bin.data()), static_cast<int>(bin.size()));
                QMetaObject::invokeMethod(guard.data(), "handleHttpProxyChannelBinary",
                                          Qt::QueuedConnection,
                                          Q_ARG(quint64, gen),
                                          Q_ARG(QByteArray, bytes));
            },
            [guard, gen](std::string str) {
                if (!guard) {
                    return;
                }
                QMetaObject::invokeMethod(guard.data(), "handleHttpProxyChannelText",
                                          Qt::QueuedConnection,
                                          Q_ARG(quint64, gen),
                                          Q_ARG(QString, QString::fromStdString(str)));
            });
    } catch (const std::exception &) {
        m_httpProxyChannel.reset();
    }
}

void WebRtcSession::onHttpProxyChannelOpen(quint64 gen)
{
    Q_UNUSED(gen)
    // Ready for binary http_proxy transfers; requests fallback to ma-api until open.
}

void WebRtcSession::onHttpProxyChannelClosed(quint64 gen)
{
    if (gen != m_generation) {
        return;
    }
    m_pendingProxyBody.reset();
    m_httpProxyChannel.reset();

    QStringList failedIds;
    for (auto it = m_pendingHttpRequests.cbegin(); it != m_pendingHttpRequests.cend(); ++it) {
        if (it->onProxyChannel) {
            failedIds.append(it.key());
        }
    }
    for (const QString &id : failedIds) {
        PendingHttpRequest req = m_pendingHttpRequests.take(id);
        if (req.timer) {
            req.timer->stop();
            req.timer->deleteLater();
        }
        if (req.callback) {
            req.callback(0, QMap<QString, QString>(), QByteArray(), tr("http_proxy DataChannel closed"));
        }
    }
}

void WebRtcSession::onHttpProxyChannelText(quint64 gen, const QString &data)
{
    if (gen != m_generation) {
        return;
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(data.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return;
    }
    const QJsonObject obj = doc.object();
    if (obj.value(QStringLiteral("type")).toString() != QLatin1String("http-proxy-response")) {
        return;
    }
    const QString reqId = obj.value(QStringLiteral("id")).toString();
    if (!m_pendingHttpRequests.contains(reqId)) {
        return;
    }

    const qint64 size = obj.value(QStringLiteral("size")).toVariant().toLongLong();
    if (size < 0 || size > kMaxHttpProxyBodyBytes) {
        PendingHttpRequest req = m_pendingHttpRequests.take(reqId);
        if (req.timer) {
            req.timer->stop();
            req.timer->deleteLater();
        }
        if (req.callback) {
            req.callback(0, QMap<QString, QString>(), QByteArray(), tr("HTTP proxy response exceeded size limit"));
        }
        return;
    }

    // Protocol note: gateway.py holds a per-response send lock on http_proxy and streams
    // one JSON header followed immediately by raw binary chunks totaling `expectedSize` bytes.
    m_pendingProxyBody.reset(new PendingProxyBody());
    m_pendingProxyBody->id = reqId;
    m_pendingProxyBody->status = obj.value(QStringLiteral("status")).toInt();
    m_pendingProxyBody->headers = jsonObjectToHeaderMap(obj.value(QStringLiteral("headers")).toObject());
    m_pendingProxyBody->expectedSize = size;
    if (size > 0) {
        m_pendingProxyBody->buffer.reserve(static_cast<int>(size));
    } else {
        completeProxyBody();
    }
}

void WebRtcSession::onHttpProxyChannelBinary(quint64 gen, const QByteArray &data)
{
    if (gen != m_generation || !m_pendingProxyBody) {
        return;
    }
    if (static_cast<qint64>(m_pendingProxyBody->buffer.size()) + data.size() > kMaxHttpProxyBodyBytes) {
        const QString reqId = m_pendingProxyBody->id;
        m_pendingProxyBody.reset();
        if (m_pendingHttpRequests.contains(reqId)) {
            PendingHttpRequest req = m_pendingHttpRequests.take(reqId);
            if (req.timer) {
                req.timer->stop();
                req.timer->deleteLater();
            }
            if (req.callback) {
                req.callback(0, QMap<QString, QString>(), QByteArray(), tr("HTTP proxy response exceeded size limit"));
            }
        }
        return;
    }
    m_pendingProxyBody->buffer.append(data);
    if (static_cast<qint64>(m_pendingProxyBody->buffer.size()) >= m_pendingProxyBody->expectedSize) {
        completeProxyBody();
    }
}

void WebRtcSession::completeProxyBody()
{
    if (!m_pendingProxyBody) {
        return;
    }
    std::unique_ptr<PendingProxyBody> completed = std::move(m_pendingProxyBody);
    if (!m_pendingHttpRequests.contains(completed->id)) {
        return;
    }
    PendingHttpRequest req = m_pendingHttpRequests.take(completed->id);
    if (req.timer) {
        req.timer->stop();
        req.timer->deleteLater();
    }
    if (req.callback) {
        req.callback(completed->status,
                     completed->headers,
                     completed->buffer.left(static_cast<int>(completed->expectedSize)),
                     QString());
    }
}

void WebRtcSession::handleApiHttpProxyResponse(const QJsonObject &obj)
{
    const QString reqId = obj.value(QStringLiteral("id")).toString();
    if (!m_pendingHttpRequests.contains(reqId)) {
        return;
    }
    PendingHttpRequest req = m_pendingHttpRequests.take(reqId);
    if (req.timer) {
        req.timer->stop();
        req.timer->deleteLater();
    }
    const int status = obj.value(QStringLiteral("status")).toInt();
    const QMap<QString, QString> headers = jsonObjectToHeaderMap(obj.value(QStringLiteral("headers")).toObject());
    const QByteArray hexBody = obj.value(QStringLiteral("body")).toString().toLatin1();
    const QByteArray body = QByteArray::fromHex(hexBody);
    if (req.callback) {
        req.callback(status, headers, body, QString());
    }
}

void WebRtcSession::onSendspinChannelOpen(quint64 gen)
{
    if (gen != m_generation) {
        return;
    }
    qCDebug(lcSpinfishWebRtc) << "WebRTC sendspin DataChannel open";
    emit sendspinOpened();
}

void WebRtcSession::onSendspinChannelClosed(quint64 gen, const QString &reason)
{
    if (gen != m_generation) {
        return;
    }
    qCDebug(lcSpinfishWebRtc) << "WebRTC sendspin DataChannel closed:" << reason;
    m_sendspinChannel.reset();
    emit sendspinClosed(reason);
}

void WebRtcSession::onSendspinChannelError(quint64 gen, const QString &error)
{
    if (gen != m_generation) {
        return;
    }
    m_lastError = error;
    qCDebug(lcSpinfishWebRtc) << "WebRTC sendspin DataChannel error:" << error;
    emit sendspinError(error);
}

void WebRtcSession::onSendspinChannelText(quint64 gen, const QString &data)
{
    if (gen != m_generation) {
        return;
    }
    emit sendspinTextReceived(data);
}

void WebRtcSession::onSendspinChannelBinary(quint64 gen, const QByteArray &data)
{
    if (gen != m_generation) {
        return;
    }
    emit sendspinBinaryReceived(data);
}

void WebRtcSession::setApiState(IMaTransport::ConnectionState state)
{
    if (m_apiState == state) {
        return;
    }
    m_apiState = state;
    emit apiStateChanged(m_apiState);
}

void WebRtcSession::scheduleReconnect()
{
    if (!m_isOnline || m_reconnectTimer.isActive()) {
        return;
    }
    m_reconnectTimer.start(m_backoffMs);
    m_backoffMs = qMin(m_backoffMs * 2, kMaxBackoffMs);
}

void WebRtcSession::resetBackoff()
{
    m_backoffMs = kInitialBackoffMs;
}

void WebRtcSession::flushEnsureCallbacks(bool ok, const QString &error)
{
    if (m_ensureCallbacks.isEmpty()) {
        return;
    }
    const QList<ConnectCallback> cbs = m_ensureCallbacks;
    m_ensureCallbacks.clear();
    for (const ConnectCallback &cb : cbs) {
        if (cb) {
            cb(ok, error);
        }
    }
}

void WebRtcSession::failAllHttpRequests(const QString &reason)
{
    if (m_pendingHttpRequests.isEmpty()) {
        return;
    }
    const QHash<QString, PendingHttpRequest> pending = m_pendingHttpRequests;
    m_pendingHttpRequests.clear();
    for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
        if (it->timer) {
            it->timer->stop();
            it->timer->deleteLater();
        }
        if (it->callback) {
            it->callback(0, QMap<QString, QString>(), QByteArray(), reason);
        }
    }
}

void WebRtcSession::sendJsonToSignaling(const QJsonObject &obj)
{
    if (!m_signalingWs || m_signalingWs->state() != QAbstractSocket::ConnectedState) {
        return;
    }
    m_signalingWs->sendTextMessage(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
}

} // namespace ma
