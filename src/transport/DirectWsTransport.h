#pragma once

#include "transport/IMaTransport.h"

#include <QAbstractSocket>
#include <QSslError>
#include <QTimer>
#include <QUrl>

#include <memory>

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
    static constexpr int kMaxWsMessageChars = 8 * 1024 * 1024;

    explicit DirectWsTransport(SettingsStore *settings, QObject *parent = nullptr);
    ~DirectWsTransport() override;

    ConnectionState state() const override;
    int reconnectCount() const;
    QString lastErrorString() const;
    QUrl endpointUrl() const;

    /** @brief Opens a WebSocket to ws(s)://host:port/ws with automatic reconnect. */
    void connectToServer(const QUrl &wsUrl) override;

    /** @brief Intentionally closes the socket and stops any pending reconnect timer. */
    void disconnectFromServer() override;

    /** @brief Stops reconnect attempts permanently until next explicit connectToServer() (used on auth failure). */
    void haltReconnect() override;

    /** @brief Sends a JSON-RPC text frame if connected. */
    void sendTextMessage(const QString &message) override;

public slots:
    /** @brief Triggers an immediate reconnect when the OS network comes back online. */
    void onOnlineStateChanged(bool isOnline);
    void onAppActivated();

private slots:
    void onConnected();
    void onDisconnected();
    void onTextMessageReceived(const QString &message);
    void onSocketError(QAbstractSocket::SocketError error);
    void onSslErrors(const QList<QSslError> &errors);
    void onReconnectTimer();

private:
    void setState(ConnectionState state);
    void scheduleReconnect();
    void resetBackoff();
    void openSocket();

    SettingsStore *m_settings = nullptr;
    std::unique_ptr<QWebSocket> m_socket;
    QTimer m_reconnectTimer;
    QUrl m_wsUrl;
    ConnectionState m_state = ConnectionState::Disconnected;
    bool m_shouldBeConnected = false;
    bool m_reconnectHalted = false;
    bool m_tlsRejected = false;
    bool m_isOnline = true;
    int m_backoffMs = 1000;
    int m_reconnectCount = 0;
    QString m_lastErrorString;
};

} // namespace ma
