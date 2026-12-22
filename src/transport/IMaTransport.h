#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

namespace ma {

/**
 * @brief Abstract bidirectional text-message transport for Music Assistant RPC.
 *
 * Isolates MaClient from the underlying link (Direct WebSocket today,
 * WebRTC DataChannel in a future phase).
 */
class IMaTransport : public QObject
{
    Q_OBJECT

public:
    enum class ConnectionState {
        Disconnected = 0,
        Connecting,
        Connected
    };
    Q_ENUM(ConnectionState)

    explicit IMaTransport(QObject *parent = nullptr)
        : QObject(parent)
    {
    }
    ~IMaTransport() override = default;

    virtual ConnectionState state() const = 0;
    virtual void connectToServer(const QUrl &wsUrl) = 0;
    virtual void disconnectFromServer() = 0;
    virtual void haltReconnect() = 0;
    virtual void sendTextMessage(const QString &message) = 0;

signals:
    void stateChanged(ma::IMaTransport::ConnectionState state);
    void connected();
    void disconnected(const QString &reason);
    void textMessageReceived(const QString &message);
    void transportError(const QString &errorMessage);
    void tlsCertificateUntrusted(const QString &hostPort,
                                 const QString &sha256Fingerprint,
                                 const QString &subjectInfo,
                                 const QString &errorSummary);
};

} // namespace ma
