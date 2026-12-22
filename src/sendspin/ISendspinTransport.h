#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUrl>

namespace ma {

/**
 * @brief Abstract transport interface for the Sendspin audio/control session.
 *
 * Isolates WebSocket proxy (:8095/sendspin), direct Noise_KKpsk2 (:8927/sendspin),
 * and future Phase 2 WebRTC data channels behind a single contract.
 */
class ISendspinTransport : public QObject
{
    Q_OBJECT

public:
    enum class Mode {
        Proxy = 0, // MA Webserver proxy ws(s)://host:8095/sendspin (token auth)
        Direct     // Direct Sendspin ws://host:8927/sendspin (Noise_KKpsk2)
    };
    Q_ENUM(Mode)

    enum class State {
        Disconnected = 0,
        Connecting,
        Authenticating,
        Handshaking,
        Connected
    };
    Q_ENUM(State)

    explicit ISendspinTransport(QObject *parent = nullptr)
        : QObject(parent)
    {
    }
    ~ISendspinTransport() override = default;

    virtual State state() const = 0;
    virtual void connectToEndpoint(const QUrl &wsUrl,
                                   const QString &authToken,
                                   Mode mode) = 0;
    virtual void disconnectFromEndpoint() = 0;
    virtual void sendText(const QString &json) = 0;
    virtual void sendBinary(const QByteArray &data) = 0;

signals:
    void stateChanged(ma::ISendspinTransport::State state);
    void connected();
    void disconnected(const QString &reason);
    void textReceived(const QString &json);
    void binaryReceived(const QByteArray &data);
    void transportError(const QString &error);
    void tlsCertificateUntrusted(const QString &hostPort,
                                 const QString &sha256Fingerprint,
                                 const QString &subjectInfo,
                                 const QString &errorSummary);
};

} // namespace ma
