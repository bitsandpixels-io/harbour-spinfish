#pragma once

#include "transport/IMaTransport.h"

namespace ma {

class DirectWsTransport;
class WebRtcSession;

/**
 * @brief IMaTransport router that delegates ws(s):// connections to
 *        DirectWsTransport and webrtc:// connections to WebRtcSession.
 */
class MaTransportRouter : public IMaTransport
{
    Q_OBJECT

public:
    MaTransportRouter(DirectWsTransport *wsTransport,
                      WebRtcSession *webrtcSession,
                      QObject *parent = nullptr);

    ConnectionState state() const override;

    /** @brief Routes webrtc:// URLs to WebRtcSession and ws(s):// URLs to DirectWsTransport. */
    void connectToServer(const QUrl &url) override;
    void disconnectFromServer() override;
    void haltReconnect() override;
    void sendTextMessage(const QString &message) override;

    /** @brief True when the active RPC link is running over a WebRTC DataChannel. */
    bool isWebRtcActive() const;

private:
    enum class ActiveBackend {
        None = 0,
        WebSocket,
        WebRtc
    };

    DirectWsTransport *m_ws = nullptr;
    WebRtcSession *m_webrtc = nullptr;
    ActiveBackend m_active = ActiveBackend::None;
};

} // namespace ma
