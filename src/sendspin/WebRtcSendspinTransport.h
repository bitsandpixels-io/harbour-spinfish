#pragma once

#include "sendspin/ISendspinTransport.h"

#include <QTimer>
#include <QUrl>

namespace ma {

class WebRtcSession;

/**
 * @brief Sendspin transport over a Music Assistant WebRTC "sendspin" DataChannel.
 *
 * Probes the MA proxy JSON auth handshake first:
 *   client -> {"type": "auth", "token": "<ma-token>"}
 *   server -> {"type": "auth_ok"}
 * and automatically falls back to direct Sendspin (where the WebRTC gateway
 * already authenticated via "ma-api" and expects "client/hello" directly) if
 * the server closes or ignores the auth probe.
 */
class WebRtcSendspinTransport : public ISendspinTransport
{
    Q_OBJECT

public:
    static constexpr int kHandshakeTimeoutMs = 4000;
    static constexpr int kMaxPayloadBytes = 8 * 1024 * 1024;

    explicit WebRtcSendspinTransport(WebRtcSession *session, QObject *parent = nullptr);
    ~WebRtcSendspinTransport() override;

    State state() const override;

    /** @brief Requests the "sendspin" DataChannel on WebRtcSession and authenticates with MA token. */
    void connectToEndpoint(const QUrl &url,
                           const QString &authToken,
                           Mode mode) override;
    void disconnectFromEndpoint() override;
    void sendText(const QString &json) override;
    void sendBinary(const QByteArray &data) override;

private slots:
    void onChannelOpened();
    void onChannelClosed(const QString &reason);
    void onChannelError(const QString &error);
    void onChannelText(const QString &message);
    void onChannelBinary(const QByteArray &data);
    void onHandshakeTimeout();

private:
    void setState(State state);
    void retryWithoutAuthHandshake();

    WebRtcSession *m_session = nullptr;
    State m_state = State::Disconnected;
    QUrl m_lastEndpointUrl;
    QString m_lastAuthToken;
    QString m_authToken;
    bool m_active = false;
    bool m_skipAuthHandshake = false;
    bool m_explicitAuthError = false;
    QTimer m_handshakeTimer;
};

} // namespace ma
