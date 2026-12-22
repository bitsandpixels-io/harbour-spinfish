#include "sendspin/SendspinWsTransport.h"

#include "app/SettingsStore.h"
#include "transport/TlsUtils.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QWebSocket>

namespace ma {

SendspinWsTransport::SendspinWsTransport(SettingsStore *settings, QObject *parent)
    : ISendspinTransport(parent)
    , m_settings(settings)
    , m_socket(new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this))
{
    connect(m_socket.get(), &QWebSocket::connected,
            this, &SendspinWsTransport::onSocketConnected);
    connect(m_socket.get(), &QWebSocket::disconnected,
            this, &SendspinWsTransport::onSocketDisconnected);
    connect(m_socket.get(), &QWebSocket::textMessageReceived,
            this, &SendspinWsTransport::onSocketTextReceived);
    connect(m_socket.get(), &QWebSocket::binaryMessageReceived,
            this, &SendspinWsTransport::onSocketBinaryReceived);
    connect(m_socket.get(),
            static_cast<void (QWebSocket::*)(QAbstractSocket::SocketError)>(&QWebSocket::error),
            this, &SendspinWsTransport::onSocketError);
    connect(m_socket.get(), &QWebSocket::sslErrors,
            this, &SendspinWsTransport::onSslErrors);
}

SendspinWsTransport::~SendspinWsTransport()
{
    if (m_socket) {
        m_socket->abort();
    }
}

void SendspinWsTransport::setNoiseCredentials(const QByteArray &localPriv,
                                              const QByteArray &localPub,
                                              const QByteArray &remotePub,
                                              const QByteArray &psk,
                                              NoiseSession::CipherSuite suite)
{
    m_localPriv = localPriv;
    m_localPub = localPub;
    m_remotePub = remotePub;
    m_psk = psk;
    m_noiseSuite = suite;
}

ISendspinTransport::State SendspinWsTransport::state() const
{
    return m_state;
}

void SendspinWsTransport::connectToEndpoint(const QUrl &wsUrl,
                                            const QString &authToken,
                                            Mode mode)
{
    m_wsUrl = wsUrl;
    m_authToken = authToken;
    m_mode = mode;

    if (!m_wsUrl.isValid()) {
        emit transportError(QStringLiteral("Invalid Sendspin WebSocket URL"));
        setState(State::Disconnected);
        return;
    }

    if (m_socket->state() != QAbstractSocket::UnconnectedState) {
        m_socket->abort();
    }

    setState(State::Connecting);
    // Qt 5.5.1 QWebSocket compatibility: open(const QUrl &) only.
    m_socket->open(m_wsUrl);
}

void SendspinWsTransport::disconnectFromEndpoint()
{
    if (m_socket && m_socket->state() != QAbstractSocket::UnconnectedState) {
        m_socket->close();
    }
    setState(State::Disconnected);
}

void SendspinWsTransport::sendText(const QString &json)
{
    if (!m_socket || m_state != State::Connected) {
        return;
    }
    if (m_mode == Mode::Direct) {
        QByteArray encrypted;
        QString err;
        if (!m_noise.encryptTransport(json.toUtf8(), encrypted, &err)) {
            emit transportError(err);
            return;
        }
        m_socket->sendBinaryMessage(encrypted);
    } else {
        m_socket->sendTextMessage(json);
    }
}

void SendspinWsTransport::sendBinary(const QByteArray &data)
{
    if (!m_socket || m_state != State::Connected) {
        return;
    }
    if (m_mode == Mode::Direct) {
        QByteArray encrypted;
        QString err;
        if (!m_noise.encryptTransport(data, encrypted, &err)) {
            emit transportError(err);
            return;
        }
        m_socket->sendBinaryMessage(encrypted);
    } else {
        m_socket->sendBinaryMessage(data);
    }
}

void SendspinWsTransport::onSocketConnected()
{
    if (m_mode == Mode::Proxy) {
        setState(State::Authenticating);
        QJsonObject auth;
        auth.insert(QStringLiteral("type"), QStringLiteral("auth"));
        auth.insert(QStringLiteral("token"), m_authToken);
        m_socket->sendTextMessage(QString::fromUtf8(QJsonDocument(auth).toJson(QJsonDocument::Compact)));
        return;
    }

    // Direct mode: Noise_KKpsk2 handshake
    setState(State::Handshaking);
    if (!m_noise.initialize(NoiseSession::Role::Initiator,
                            m_noiseSuite,
                            m_localPriv,
                            m_localPub,
                            m_remotePub,
                            m_psk)) {
        emit transportError(QStringLiteral("Direct Sendspin Noise keys are not configured"));
        disconnectFromEndpoint();
        return;
    }
    QByteArray msg1;
    QString err;
    if (!m_noise.createHandshakeMessage1(QByteArray(), msg1, &err)) {
        emit transportError(err);
        disconnectFromEndpoint();
        return;
    }
    m_socket->sendBinaryMessage(msg1);
}

void SendspinWsTransport::onSocketDisconnected()
{
    const QString reason = m_socket ? m_socket->closeReason() : QString();
    setState(State::Disconnected);
    emit disconnected(reason);
}

void SendspinWsTransport::onSocketTextReceived(const QString &message)
{
    if (m_mode == Mode::Proxy && m_state == State::Authenticating) {
        const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
        const QJsonObject obj = doc.object();
        const QString type = obj.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("auth_ok") || obj.value(QStringLiteral("authenticated")).toBool(false)) {
            setState(State::Connected);
            emit connected();
            return;
        }
        if (type == QLatin1String("auth_error") || type == QLatin1String("error")) {
            const QString err = obj.value(QStringLiteral("message")).toString(
                QStringLiteral("Sendspin proxy authentication failed"));
            emit transportError(err);
            disconnectFromEndpoint();
            return;
        }
    }

    if (m_state == State::Connected) {
        emit textReceived(message);
    }
}

void SendspinWsTransport::onSocketBinaryReceived(const QByteArray &data)
{
    if (m_mode == Mode::Direct) {
        if (m_state == State::Handshaking) {
            QByteArray payload;
            QString err;
            if (!m_noise.processHandshakeMessage2(data, payload, &err)) {
                emit transportError(err);
                disconnectFromEndpoint();
                return;
            }
            setState(State::Connected);
            emit connected();
            return;
        }
        if (m_state == State::Connected) {
            QByteArray pt;
            QString err;
            if (!m_noise.decryptTransport(data, pt, &err)) {
                emit transportError(err);
                disconnectFromEndpoint();
                return;
            }
            if (!pt.isEmpty() && pt.at(0) == '{') {
                emit textReceived(QString::fromUtf8(pt));
            } else {
                emit binaryReceived(pt);
            }
        }
        return;
    }

    if (m_state == State::Connected) {
        emit binaryReceived(data);
    }
}

void SendspinWsTransport::onSocketError(QAbstractSocket::SocketError error)
{
    Q_UNUSED(error)
    const QString msg = m_socket ? m_socket->errorString() : QStringLiteral("Sendspin WebSocket error");
    emit transportError(msg);
}

void SendspinWsTransport::onSslErrors(const QList<QSslError> &errors)
{
    const QString hostPort = TlsUtils::hostPortKey(m_wsUrl);
    const QSslCertificate cert = TlsUtils::extractPeerCertificate(
        errors, m_socket ? m_socket->sslConfiguration().peerCertificate() : QSslCertificate());
    const QString fp = TlsUtils::sha256Fingerprint(cert);

    if (m_settings && !fp.isEmpty() && m_settings->trustedCertFingerprint(hostPort) == fp) {
        m_socket->ignoreSslErrors(errors);
        return;
    }

    if (m_socket) {
        m_socket->abort();
    }
    setState(State::Disconnected);
    emit tlsCertificateUntrusted(hostPort,
                                 fp,
                                 TlsUtils::formatCertSubject(cert),
                                 TlsUtils::summarizeSslErrors(errors));
}

void SendspinWsTransport::setState(State state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    emit stateChanged(m_state);
}

} // namespace ma
