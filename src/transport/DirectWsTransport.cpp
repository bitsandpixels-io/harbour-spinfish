#include "transport/DirectWsTransport.h"

#include "app/DebugLog.h"
#include "app/SettingsStore.h"
#include "transport/TlsUtils.h"

#include <QWebSocket>

namespace ma {

namespace {
constexpr int kInitialBackoffMs = 1000;
constexpr int kMaxBackoffMs = 30000;
} // namespace

DirectWsTransport::DirectWsTransport(SettingsStore *settings, QObject *parent)
    : IMaTransport(parent)
    , m_settings(settings)
    , m_socket(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this))
{
    m_reconnectTimer.setTimerType(Qt::CoarseTimer);
    m_reconnectTimer.setSingleShot(true);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &DirectWsTransport::onReconnectTimer);

    connect(m_socket.get(), &QWebSocket::connected,
            this, &DirectWsTransport::onConnected);
    connect(m_socket.get(), &QWebSocket::disconnected,
            this, &DirectWsTransport::onDisconnected);
    connect(m_socket.get(), &QWebSocket::textMessageReceived,
            this, &DirectWsTransport::onTextMessageReceived);
    connect(m_socket.get(),
            static_cast<void (QWebSocket::*)(QAbstractSocket::SocketError)>(&QWebSocket::error),
            this, &DirectWsTransport::onSocketError);
    connect(m_socket.get(), &QWebSocket::sslErrors,
            this, &DirectWsTransport::onSslErrors);
}

DirectWsTransport::~DirectWsTransport()
{
    m_reconnectTimer.stop();
    if (m_socket) {
        m_socket->abort();
    }
}

IMaTransport::ConnectionState DirectWsTransport::state() const
{
    return m_state;
}

int DirectWsTransport::reconnectCount() const
{
    return m_reconnectCount;
}

QString DirectWsTransport::lastErrorString() const
{
    return m_lastErrorString;
}

QUrl DirectWsTransport::endpointUrl() const
{
    return m_wsUrl;
}

void DirectWsTransport::connectToServer(const QUrl &wsUrl)
{
    m_reconnectTimer.stop();
    m_wsUrl = wsUrl;
    m_shouldBeConnected = wsUrl.isValid();
    m_reconnectHalted = false;
    m_tlsRejected = false;
    m_reconnectCount = 0;
    m_lastErrorString.clear();
    resetBackoff();

    if (!m_shouldBeConnected) {
        m_lastErrorString = tr("Invalid WebSocket URL");
        emit transportError(m_lastErrorString);
        setState(ConnectionState::Disconnected);
        return;
    }

    qCDebug(lcSpinfishTransport) << "DirectWs connecting to" << wsUrl.toString(QUrl::RemoveUserInfo);
    openSocket();
}

void DirectWsTransport::disconnectFromServer()
{
    m_shouldBeConnected = false;
    m_reconnectHalted = false;
    m_reconnectTimer.stop();
    resetBackoff();

    if (m_socket && m_socket->state() != QAbstractSocket::UnconnectedState) {
        m_socket->close();
    }
    setState(ConnectionState::Disconnected);
}

void DirectWsTransport::haltReconnect()
{
    m_reconnectHalted = true;
    m_shouldBeConnected = false;
    m_reconnectTimer.stop();
    resetBackoff();

    if (m_socket && m_socket->state() != QAbstractSocket::UnconnectedState) {
        m_socket->close();
    }
    setState(ConnectionState::Disconnected);
}

void DirectWsTransport::sendTextMessage(const QString &message)
{
    if (!m_socket || m_state != ConnectionState::Connected) {
        return;
    }
    m_socket->sendTextMessage(message);
}

void DirectWsTransport::openSocket()
{
    if (!m_wsUrl.isValid()) {
        return;
    }
    // Clear m_tlsRejected before opening so a newly-trusted cert can retry cleanly;
    // abort any lingering socket first because QtWebSockets won't reopen mid-close.
    m_tlsRejected = false;
    if (m_socket->state() != QAbstractSocket::UnconnectedState) {
        m_socket->abort();
    }
    setState(ConnectionState::Connecting);
    // Use open(const QUrl &) — open(const QNetworkRequest &) is absent in QtWebSockets 5.5.1.
    m_socket->open(m_wsUrl);
}

void DirectWsTransport::onConnected()
{
    qCDebug(lcSpinfishTransport) << "DirectWs connected:" << m_wsUrl.host() << m_wsUrl.port();
    m_lastErrorString.clear();
    resetBackoff();
    setState(ConnectionState::Connected);
    emit connected();
}

void DirectWsTransport::onDisconnected()
{
    const QString reason = m_socket ? m_socket->closeReason() : QString();
    qCDebug(lcSpinfishTransport) << "DirectWs disconnected:" << reason;
    setState(ConnectionState::Disconnected);
    emit disconnected(reason);

    if (m_shouldBeConnected && !m_reconnectHalted && !m_tlsRejected) {
        scheduleReconnect();
    }
}

void DirectWsTransport::onTextMessageReceived(const QString &message)
{
    if (message.size() > kMaxWsMessageChars) {
        emit transportError(tr("Incoming WebSocket message exceeded size limit"));
        if (m_socket) {
            m_socket->abort();
        }
        return;
    }
    emit textMessageReceived(message);
}

void DirectWsTransport::onSocketError(QAbstractSocket::SocketError error)
{
    Q_UNUSED(error)
    if (m_tlsRejected) {
        return;
    }
    const QString msg = m_socket ? m_socket->errorString() : tr("WebSocket error");
    m_lastErrorString = msg;
    qCDebug(lcSpinfishTransport) << "DirectWs socket error:" << msg;
    emit transportError(msg);
    if (m_socket && m_socket->state() == QAbstractSocket::UnconnectedState) {
        setState(ConnectionState::Disconnected);
        if (m_shouldBeConnected && !m_reconnectHalted) {
            scheduleReconnect();
        }
    }
}

void DirectWsTransport::onSslErrors(const QList<QSslError> &errors)
{
    const QString hostPort = TlsUtils::hostPortKey(m_wsUrl);
    const QSslCertificate cert = TlsUtils::extractPeerCertificate(
        errors, m_socket ? m_socket->sslConfiguration().peerCertificate() : QSslCertificate());
    const QString fingerprint = TlsUtils::sha256Fingerprint(cert);

    if (m_settings && !fingerprint.isEmpty()
        && m_settings->trustedCertFingerprint(hostPort) == fingerprint) {
        m_socket->ignoreSslErrors(errors);
        return;
    }

    // Halt auto-reconnect until the user explicitly accepts or rejects the cert—
    // otherwise exponential backoff would spam the TLS dialog every few seconds.
    m_tlsRejected = true;
    m_reconnectHalted = true;
    m_shouldBeConnected = false;
    m_reconnectTimer.stop();
    if (m_socket) {
        m_socket->abort();
    }
    setState(ConnectionState::Disconnected);

    emit tlsCertificateUntrusted(hostPort,
                                 fingerprint,
                                 TlsUtils::formatCertSubject(cert),
                                 TlsUtils::summarizeSslErrors(errors));
}

void DirectWsTransport::onReconnectTimer()
{
    if (!m_shouldBeConnected || m_reconnectHalted) {
        return;
    }
    if (m_state == ConnectionState::Disconnected) {
        ++m_reconnectCount;
        qCDebug(lcSpinfishTransport) << "DirectWs reconnect attempt #" << m_reconnectCount;
        openSocket();
    }
}

void DirectWsTransport::onOnlineStateChanged(bool isOnline)
{
    m_isOnline = isOnline;
    if (!isOnline) {
        m_reconnectTimer.stop();
        return;
    }
    if (!m_shouldBeConnected || m_reconnectHalted || m_tlsRejected) {
        return;
    }
    if (m_state == ConnectionState::Disconnected) {
        m_reconnectTimer.stop();
        resetBackoff();
        openSocket();
    }
}

void DirectWsTransport::onAppActivated()
{
    if (!m_isOnline || !m_shouldBeConnected || m_reconnectHalted || m_tlsRejected) {
        return;
    }
    if (m_state == ConnectionState::Disconnected) {
        m_reconnectTimer.stop();
        resetBackoff();
        openSocket();
    }
}

void DirectWsTransport::setState(ConnectionState state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    emit stateChanged(m_state);
}

void DirectWsTransport::scheduleReconnect()
{
    if (!m_isOnline || m_reconnectTimer.isActive()) {
        return;
    }
    m_reconnectTimer.start(m_backoffMs);
    m_backoffMs = qMin(m_backoffMs * 2, kMaxBackoffMs);
}

void DirectWsTransport::resetBackoff()
{
    m_backoffMs = kInitialBackoffMs;
}

} // namespace ma
