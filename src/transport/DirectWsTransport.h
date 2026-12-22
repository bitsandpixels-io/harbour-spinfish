#pragma once

#include "transport/IMaTransport.h"

#include <QAbstractSocket>
#include <QSslError>
#include <QTimer>
#include <QUrl>

#include <memory>

class QNetworkConfigurationManager;
class QWebSocket;

namespace ma {

class SettingsStore;

/**
 * @brief Direct WebSocket transport for Music Assistant (/ws).
 *
 * Uses QWebSocket::open(const QUrl &) for Qt 5.5.1 compatibility, supports
 * SHA-256 self-signed TLS certificate pinning, exponential backoff reconnect,
 * and immediate reconnect on network online-state transitions.
 */
class DirectWsTransport : public IMaTransport
{
    Q_OBJECT

public:
    explicit DirectWsTransport(SettingsStore *settings, QObject *parent = nullptr);
    ~DirectWsTransport() override;

    ConnectionState state() const override;
    void connectToServer(const QUrl &wsUrl) override;
    void disconnectFromServer() override;
    void haltReconnect() override;
    void sendTextMessage(const QString &message) override;

private slots:
    void onConnected();
    void onDisconnected();
    void onTextMessageReceived(const QString &message);
    void onSocketError(QAbstractSocket::SocketError error);
    void onSslErrors(const QList<QSslError> &errors);
    void onReconnectTimer();
    void onOnlineStateChanged(bool isOnline);

private:
    void setState(ConnectionState state);
    void scheduleReconnect();
    void resetBackoff();
    void openSocket();

    SettingsStore *m_settings = nullptr;
    std::unique_ptr<QWebSocket> m_socket;
    std::unique_ptr<QNetworkConfigurationManager> m_netConfig;
    QTimer m_reconnectTimer;
    QUrl m_wsUrl;
    ConnectionState m_state = ConnectionState::Disconnected;
    bool m_shouldBeConnected = false;
    bool m_reconnectHalted = false;
    bool m_tlsRejected = false;
    int m_backoffMs = 1000;
};

} // namespace ma
