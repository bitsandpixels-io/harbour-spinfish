#include "sendspin/WebRtcSendspinTransport.h"

#include "transport/WebRtcSession.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace ma {

WebRtcSendspinTransport::WebRtcSendspinTransport(WebRtcSession *session, QObject *parent)
    : ISendspinTransport(parent)
    , m_session(session)
{
    m_handshakeTimer.setSingleShot(true);
    m_handshakeTimer.setInterval(kHandshakeTimeoutMs);
    connect(&m_handshakeTimer, &QTimer::timeout,
            this, &WebRtcSendspinTransport::onHandshakeTimeout);

    if (m_session) {
        connect(m_session, &WebRtcSession::sendspinOpened,
                this, &WebRtcSendspinTransport::onChannelOpened);
        connect(m_session, &WebRtcSession::sendspinClosed,
                this, &WebRtcSendspinTransport::onChannelClosed);
        connect(m_session, &WebRtcSession::sendspinError,
                this, &WebRtcSendspinTransport::onChannelError);
        connect(m_session, &WebRtcSession::sendspinTextReceived,
                this, &WebRtcSendspinTransport::onChannelText);
        connect(m_session, &WebRtcSession::sendspinBinaryReceived,
                this, &WebRtcSendspinTransport::onChannelBinary);
    }
}

WebRtcSendspinTransport::~WebRtcSendspinTransport()
{
    m_handshakeTimer.stop();
    m_authToken.fill(QChar(0));
    m_authToken.clear();
    m_lastAuthToken.fill(QChar(0));
    m_lastAuthToken.clear();
}

ISendspinTransport::State WebRtcSendspinTransport::state() const
{
    return m_state;
}

void WebRtcSendspinTransport::connectToEndpoint(const QUrl &url,
                                                const QString &authToken,
                                                Mode mode)
{
    Q_UNUSED(mode)

    m_handshakeTimer.stop();
    if (url != m_lastEndpointUrl || authToken != m_lastAuthToken) {
        m_lastEndpointUrl = url;
        m_lastAuthToken = authToken;
        m_skipAuthHandshake = authToken.isEmpty();
    }
    m_explicitAuthError = false;
    m_authToken = authToken;
    m_active = true;

    if (!m_session) {
        m_active = false;
        emit transportError(tr("WebRTC session is not initialized"));
        setState(State::Disconnected);
        return;
    }

    setState(State::Connecting);
    m_session->openSendspinChannel();
}

void WebRtcSendspinTransport::disconnectFromEndpoint()
{
    m_handshakeTimer.stop();
    m_active = false;
    m_explicitAuthError = false;
    m_skipAuthHandshake = false;
    m_lastEndpointUrl = QUrl();
    m_lastAuthToken.fill(QChar(0));
    m_lastAuthToken.clear();
    m_authToken.fill(QChar(0));
    m_authToken.clear();
    if (m_session) {
        m_session->closeSendspinChannel();
    }
    setState(State::Disconnected);
}

void WebRtcSendspinTransport::sendText(const QString &json)
{
    if (!m_session || m_state != State::Connected) {
        return;
    }
    m_session->sendSendspinText(json);
}

void WebRtcSendspinTransport::sendBinary(const QByteArray &data)
{
    if (!m_session || m_state != State::Connected) {
        return;
    }
    m_session->sendSendspinBinary(data);
}

void WebRtcSendspinTransport::onChannelOpened()
{
    if (!m_active || !m_session) {
        return;
    }
    if (m_skipAuthHandshake) {
        m_handshakeTimer.stop();
        setState(State::Connected);
        emit connected();
        return;
    }

    setState(State::Authenticating);
    m_handshakeTimer.start();

    QJsonObject auth;
    auth.insert(QStringLiteral("type"), QStringLiteral("auth"));
    auth.insert(QStringLiteral("token"), m_authToken);
    m_session->sendSendspinText(QString::fromUtf8(QJsonDocument(auth).toJson(QJsonDocument::Compact)));
}

void WebRtcSendspinTransport::onChannelClosed(const QString &reason)
{
    if (!m_active && m_state == State::Disconnected) {
        return;
    }
    m_handshakeTimer.stop();
    if (m_active && m_state == State::Authenticating && !m_explicitAuthError && !m_skipAuthHandshake && m_session) {
        retryWithoutAuthHandshake();
        return;
    }
    m_active = false;
    setState(State::Disconnected);
    emit disconnected(reason);
}

void WebRtcSendspinTransport::onChannelError(const QString &error)
{
    if (!m_active) {
        return;
    }
    if (m_state == State::Authenticating && !m_explicitAuthError && !m_skipAuthHandshake) {
        return;
    }
    emit transportError(error);
}

void WebRtcSendspinTransport::onChannelText(const QString &message)
{
    if (!m_active) {
        return;
    }
    if (message.size() > kMaxPayloadBytes) {
        emit transportError(tr("Sendspin text message exceeded size limit"));
        disconnectFromEndpoint();
        return;
    }
    if (m_state == State::Authenticating) {
        const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
        const QJsonObject obj = doc.object();
        const QString type = obj.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("auth_ok") || obj.value(QStringLiteral("authenticated")).toBool(false)) {
            m_handshakeTimer.stop();
            setState(State::Connected);
            emit connected();
            return;
        }
        if (type == QLatin1String("server/hello")) {
            m_handshakeTimer.stop();
            m_skipAuthHandshake = true;
            setState(State::Connected);
            emit connected();
            emit textReceived(message);
            return;
        }
        if (type == QLatin1String("auth_error")) {
            m_handshakeTimer.stop();
            m_explicitAuthError = true;
            const QString err = obj.value(QStringLiteral("message")).toString(
                tr("Sendspin WebRTC authentication failed"));
            emit transportError(err);
            disconnectFromEndpoint();
            return;
        }
        if (type == QLatin1String("error")) {
            const QString err = obj.value(QStringLiteral("message")).toString(
                obj.value(QStringLiteral("error")).toString());
            if (!m_skipAuthHandshake
                && (err.contains(QStringLiteral("client/hello"), Qt::CaseInsensitive)
                    || err.contains(QStringLiteral("hello"), Qt::CaseInsensitive))) {
                m_handshakeTimer.stop();
                retryWithoutAuthHandshake();
                return;
            }
            m_handshakeTimer.stop();
            m_explicitAuthError = true;
            emit transportError(err.isEmpty() ? tr("Sendspin WebRTC authentication failed") : err);
            disconnectFromEndpoint();
            return;
        }
    }
    if (m_state == State::Connected) {
        emit textReceived(message);
    }
}

void WebRtcSendspinTransport::onChannelBinary(const QByteArray &data)
{
    if (!m_active) {
        return;
    }
    if (data.size() > kMaxPayloadBytes) {
        emit transportError(tr("Sendspin binary frame exceeded size limit"));
        disconnectFromEndpoint();
        return;
    }
    if (!data.isEmpty() && data.at(0) == '{') {
        onChannelText(QString::fromUtf8(data));
        return;
    }
    if (m_state == State::Connected) {
        emit binaryReceived(data);
    }
}

void WebRtcSendspinTransport::onHandshakeTimeout()
{
    if (!m_active) {
        return;
    }
    if (m_state == State::Authenticating && !m_explicitAuthError && !m_skipAuthHandshake && m_session) {
        retryWithoutAuthHandshake();
        return;
    }
    emit transportError(tr("Sendspin WebRTC authentication timed out"));
    disconnectFromEndpoint();
}

void WebRtcSendspinTransport::retryWithoutAuthHandshake()
{
    if (!m_session || !m_active) {
        return;
    }
    m_skipAuthHandshake = true;
    m_session->closeSendspinChannel();
    setState(State::Connecting);
    m_session->openSendspinChannel();
}

void WebRtcSendspinTransport::setState(State state)
{
    if (m_state == state) {
        return;
    }
    m_state = state;
    emit stateChanged(m_state);
}

} // namespace ma
