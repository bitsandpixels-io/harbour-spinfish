#pragma once

#include "transport/IMaTransport.h"
#include "transport/WebRtcUtils.h"

#include <QAbstractSocket>
#include <QHash>
#include <QJsonArray>
#include <QMap>
#include <QObject>
#include <QSslError>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

#include <functional>
#include <memory>

class QWebSocket;

namespace rtc {
class DataChannel;
class PeerConnection;
} // namespace rtc

namespace ma {

class SettingsStore;

/**
 * @brief Manages a Music Assistant WebRTC remote session:
 *        signaling WebSocket, ICE/DTLS PeerConnection with SDP fingerprint
 *        pinning, "ma-api" RPC DataChannel, "http_proxy" DataChannel, and
 *        "sendspin" audio DataChannel.
 */
class WebRtcSession : public QObject
{
    Q_OBJECT

public:
    static constexpr const char *kDefaultSignalingUrl = "wss://signaling.music-assistant.io/ws";
    static constexpr qint64 kMaxHttpProxyBodyBytes = 16LL * 1024LL * 1024LL;
    static constexpr int kConnectTimeoutMs = 30000;
    static constexpr int kHttpProxyTimeoutMs = 30000;

    using HttpProxyCallback = std::function<void(int statusCode,
                                                 const QMap<QString, QString> &headers,
                                                 const QByteArray &body,
                                                 const QString &error)>;
    using ConnectCallback = std::function<void(bool ok, const QString &error)>;

    explicit WebRtcSession(SettingsStore *settings, QObject *parent = nullptr);
    ~WebRtcSession() override;

    /** @brief Overrides the signaling WebSocket URL (mainly for tests or custom signaling). */
    void setSignalingUrl(const QUrl &url);
    QUrl signalingUrl() const;

    IMaTransport::ConnectionState apiState() const;
    QString remoteId() const;
    bool isSendspinChannelOpen() const;
    QVariantMap diagnosticsInfo() const;

    /** @brief Connects to signaling and negotiates a DTLS-pinned PeerConnection + "ma-api" DataChannel. */
    void connectToRemote(const QString &remoteId);

    /** @brief Reuses an existing "ma-api" channel if open, or connects and invokes @p callback when ready. */
    void ensureApiConnected(const QString &remoteId, ConnectCallback callback);

    /** @brief Tears down signaling, PeerConnection, and all DataChannels intentionally. */
    void disconnectFromRemote();

    /** @brief Stops reconnect retries after fatal auth or DTLS fingerprint mismatch. */
    void haltReconnect();

    /** @brief Sends a JSON-RPC message over "ma-api", chunking automatically if needed. */
    void sendApiTextMessage(const QString &message);

    /**
     * @brief Proxies an HTTP GET request over the dedicated "http_proxy" DataChannel
     *        (falling back to "ma-api" if "http_proxy" hasn't opened yet).
     */
    void sendHttpRequest(const QString &method,
                         const QString &path,
                         const QMap<QString, QString> &headers,
                         HttpProxyCallback callback);

    /** @brief Opens the "sendspin" DataChannel on the active PeerConnection for local audio. */
    void openSendspinChannel();
    void closeSendspinChannel();
    void sendSendspinText(const QString &json);
    void sendSendspinBinary(const QByteArray &data);

public slots:
    /** @brief Re-initiates WebRTC signaling when connectivity returns after a drop. */
    void onOnlineStateChanged(bool isOnline);
    void onAppActivated();

signals:
    void apiStateChanged(ma::IMaTransport::ConnectionState state);
    void apiConnected();
    void apiDisconnected(const QString &reason);
    void apiMessageReceived(const QString &message);
    void apiTransportError(const QString &errorMessage);

    void sendspinOpened();
    void sendspinClosed(const QString &reason);
    void sendspinError(const QString &errorMessage);
    void sendspinTextReceived(const QString &json);
    void sendspinBinaryReceived(const QByteArray &data);

    void tlsCertificateUntrusted(const QString &hostPort,
                                 const QString &sha256Fingerprint,
                                 const QString &subjectInfo,
                                 const QString &errorSummary);

private slots:
    void onSignalingConnected();
    void onSignalingDisconnected();
    void onSignalingTextReceived(const QString &message);
    void onSignalingError(QAbstractSocket::SocketError error);
    void onSignalingSslErrors(const QList<QSslError> &errors);
    void onReconnectTimer();
    void onConnectTimeout();

    void handlePeerLocalDescription(quint64 gen, const QString &sdp, const QString &type);
    void handlePeerLocalCandidate(quint64 gen, const QString &candidate, const QString &sdpMid);
    void handlePeerStateFailed(quint64 gen);
    void handleApiChannelOpen(quint64 gen);
    void handleApiChannelClosed(quint64 gen, const QString &reason);
    void handleApiChannelError(quint64 gen, const QString &error);
    void handleApiChannelMessage(quint64 gen, const QString &data);
    void handleHttpProxyChannelOpen(quint64 gen);
    void handleHttpProxyChannelClosed(quint64 gen);
    void handleHttpProxyChannelText(quint64 gen, const QString &data);
    void handleHttpProxyChannelBinary(quint64 gen, const QByteArray &data);
    void handleSendspinChannelOpen(quint64 gen);
    void handleSendspinChannelClosed(quint64 gen, const QString &reason);
    void handleSendspinChannelError(quint64 gen, const QString &error);
    void handleSendspinChannelText(quint64 gen, const QString &data);
    void handleSendspinChannelBinary(quint64 gen, const QByteArray &data);

private:
    struct PendingHttpRequest {
        HttpProxyCallback callback;
        bool onProxyChannel = false;
        QTimer *timer = nullptr;
    };

    struct PendingProxyBody {
        QString id;
        int status = 0;
        QMap<QString, QString> headers;
        qint64 expectedSize = 0;
        QByteArray buffer;
    };

    void startAttempt();
    void teardownPeerConnection(bool notifyApiDisconnect, const QString &reason);
    void setApiState(IMaTransport::ConnectionState state);
    void scheduleReconnect();
    void resetBackoff();
    void flushEnsureCallbacks(bool ok, const QString &error);
    void failAllHttpRequests(const QString &reason);

    void createPeerConnection(const QJsonArray &iceServersJson);
    void handleSignalingAnswer(const QString &sdp, const QString &type);
    void handleSignalingIceCandidate(const QString &candidate, const QString &sdpMid);
    void maybeOpenHttpProxyChannel();
    void openHttpProxyChannel();

    void onPeerLocalDescription(quint64 gen, const QString &sdp, const QString &type);
    void onPeerLocalCandidate(quint64 gen, const QString &candidate, const QString &sdpMid);
    void onPeerStateFailed(quint64 gen);
    void onApiChannelOpen(quint64 gen);
    void onApiChannelClosed(quint64 gen, const QString &reason);
    void onApiChannelError(quint64 gen, const QString &error);
    void onApiChannelMessage(quint64 gen, const QString &data);
    void onHttpProxyChannelOpen(quint64 gen);
    void onHttpProxyChannelClosed(quint64 gen);
    void onHttpProxyChannelText(quint64 gen, const QString &data);
    void onHttpProxyChannelBinary(quint64 gen, const QByteArray &data);
    void onSendspinChannelOpen(quint64 gen);
    void onSendspinChannelClosed(quint64 gen, const QString &reason);
    void onSendspinChannelError(quint64 gen, const QString &error);
    void onSendspinChannelText(quint64 gen, const QString &data);
    void onSendspinChannelBinary(quint64 gen, const QByteArray &data);

    void handleApiHttpProxyResponse(const QJsonObject &obj);
    void completeProxyBody();
    void sendJsonToSignaling(const QJsonObject &obj);

    SettingsStore *m_settings = nullptr;
    QUrl m_signalingUrlOverride;
    std::unique_ptr<QWebSocket> m_signalingWs;

    std::shared_ptr<rtc::PeerConnection> m_pc;
    std::shared_ptr<rtc::DataChannel> m_apiChannel;
    std::shared_ptr<rtc::DataChannel> m_httpProxyChannel;
    std::shared_ptr<rtc::DataChannel> m_sendspinChannel;

    QString m_remoteId;
    QString m_sessionId;
    IMaTransport::ConnectionState m_apiState = IMaTransport::ConnectionState::Disconnected;
    bool m_shouldBeConnected = false;
    bool m_reconnectHalted = false;
    bool m_tlsRejected = false;
    bool m_isOnline = true;
    bool m_remoteDescriptionSet = false;
    bool m_httpProxyChannelRequested = false;
    bool m_sendspinRequested = false;
    quint64 m_generation = 0;
    int m_backoffMs = 1000;
    int m_reconnectCount = 0;
    int m_chunkGroupSeq = 0;
    quint64 m_nextHttpReqId = 1;
    QString m_lastError;

    struct IceCandidatePair {
        QString candidate;
        QString sdpMid;
    };
    QList<IceCandidatePair> m_iceCandidateBuffer;
    DataChannelChunkAssembler m_apiChunkAssembler;
    QHash<QString, PendingHttpRequest> m_pendingHttpRequests;
    std::unique_ptr<PendingProxyBody> m_pendingProxyBody;
    QList<ConnectCallback> m_ensureCallbacks;

    QTimer m_reconnectTimer;
    QTimer m_connectTimer;
};

} // namespace ma
