#include "transport/MaTransportRouter.h"

#include "transport/DirectWsTransport.h"
#include "transport/WebRtcSession.h"
#include "transport/WebRtcUtils.h"

namespace ma {

MaTransportRouter::MaTransportRouter(DirectWsTransport *wsTransport,
                                     WebRtcSession *webrtcSession,
                                     QObject *parent)
    : IMaTransport(parent)
    , m_ws(wsTransport)
    , m_webrtc(webrtcSession)
{
    if (m_ws) {
        connect(m_ws, &IMaTransport::stateChanged, this, [this](ConnectionState st) {
            if (m_active == ActiveBackend::WebSocket) {
                emit stateChanged(st);
            }
        });
        connect(m_ws, &IMaTransport::connected, this, [this]() {
            if (m_active == ActiveBackend::WebSocket) {
                emit connected();
            }
        });
        connect(m_ws, &IMaTransport::disconnected, this, [this](const QString &reason) {
            if (m_active == ActiveBackend::WebSocket) {
                emit disconnected(reason);
            }
        });
        connect(m_ws, &IMaTransport::textMessageReceived, this, [this](const QString &msg) {
            if (m_active == ActiveBackend::WebSocket) {
                emit textMessageReceived(msg);
            }
        });
        connect(m_ws, &IMaTransport::transportError, this, [this](const QString &err) {
            if (m_active == ActiveBackend::WebSocket) {
                emit transportError(err);
            }
        });
        connect(m_ws, &IMaTransport::tlsCertificateUntrusted,
                this, &IMaTransport::tlsCertificateUntrusted);
    }

    if (m_webrtc) {
        connect(m_webrtc, &WebRtcSession::apiStateChanged, this, [this](ConnectionState st) {
            if (m_active == ActiveBackend::WebRtc) {
                emit stateChanged(st);
            }
        });
        connect(m_webrtc, &WebRtcSession::apiConnected, this, [this]() {
            if (m_active == ActiveBackend::WebRtc) {
                emit connected();
            }
        });
        connect(m_webrtc, &WebRtcSession::apiDisconnected, this, [this](const QString &reason) {
            if (m_active == ActiveBackend::WebRtc) {
                emit disconnected(reason);
            }
        });
        connect(m_webrtc, &WebRtcSession::apiMessageReceived, this, [this](const QString &msg) {
            if (m_active == ActiveBackend::WebRtc) {
                emit textMessageReceived(msg);
            }
        });
        connect(m_webrtc, &WebRtcSession::apiTransportError, this, [this](const QString &err) {
            if (m_active == ActiveBackend::WebRtc) {
                emit transportError(err);
            }
        });
        connect(m_webrtc, &WebRtcSession::tlsCertificateUntrusted,
                this, &IMaTransport::tlsCertificateUntrusted);
    }
}

IMaTransport::ConnectionState MaTransportRouter::state() const
{
    if (m_active == ActiveBackend::WebRtc && m_webrtc) {
        return m_webrtc->apiState();
    }
    if (m_active == ActiveBackend::WebSocket && m_ws) {
        return m_ws->state();
    }
    return ConnectionState::Disconnected;
}

void MaTransportRouter::connectToServer(const QUrl &url)
{
    // Switch backends cleanly: tear down the old transport before waking the new
    // one so stray disconnected() signals don't confuse MaClient.
    if (WebRtcUtils::isWebRtcUrl(url)) {
        if (m_ws && m_active == ActiveBackend::WebSocket) {
            m_ws->disconnectFromServer();
        }
        m_active = ActiveBackend::WebRtc;
        if (m_webrtc) {
            m_webrtc->connectToRemote(WebRtcUtils::extractRemoteId(url));
        } else {
            emit transportError(tr("WebRTC transport is not initialized"));
        }
        return;
    }

    if (m_webrtc && m_active == ActiveBackend::WebRtc) {
        m_webrtc->disconnectFromRemote();
    }
    m_active = ActiveBackend::WebSocket;
    if (m_ws) {
        m_ws->connectToServer(url);
    } else {
        emit transportError(tr("WebSocket transport is not initialized"));
    }
}

void MaTransportRouter::disconnectFromServer()
{
    if (m_ws) {
        m_ws->disconnectFromServer();
    }
    if (m_webrtc) {
        m_webrtc->disconnectFromRemote();
    }
    m_active = ActiveBackend::None;
}

void MaTransportRouter::haltReconnect()
{
    if (m_active == ActiveBackend::WebRtc && m_webrtc) {
        m_webrtc->haltReconnect();
    } else if (m_active == ActiveBackend::WebSocket && m_ws) {
        m_ws->haltReconnect();
    }
}

void MaTransportRouter::sendTextMessage(const QString &message)
{
    if (m_active == ActiveBackend::WebRtc && m_webrtc) {
        m_webrtc->sendApiTextMessage(message);
    } else if (m_active == ActiveBackend::WebSocket && m_ws) {
        m_ws->sendTextMessage(message);
    }
}

bool MaTransportRouter::isWebRtcActive() const
{
    return m_active == ActiveBackend::WebRtc;
}

} // namespace ma
