#pragma once

#include "sendspin/ISendspinTransport.h"

#include <QTimer>

namespace ma {

class WebRtcSession;

/**
 * @brief Sendspin transport over a Music Assistant WebRTC "sendspin" DataChannel.
 *
 * Uses the same JSON auth handshake as MA Proxy mode:
 *   client -> {"type": "auth", "token": "<ma-token>"}
 *   server -> {"type": "auth_ok"}
 */
class WebRtcSendspinTransport : public ISendspinTransport
{
    Q_OBJECT

public:
    static constexpr int kHandshakeTimeoutMs = 10000;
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

    WebRtcSession *m_session = nullptr;
    State m_state = State::Disconnected;
    QString m_authToken;
    bool m_active = false;
    QTimer m_handshakeTimer;
};

} // namespace ma
