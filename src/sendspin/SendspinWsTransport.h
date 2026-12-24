#pragma once

#include "sendspin/ISendspinTransport.h"
#include "sendspin/NoiseSession.h"

#include <QAbstractSocket>
#include <QSslError>
#include <QTimer>
#include <QUrl>

#include <memory>

class QWebSocket;

namespace ma {

class SettingsStore;

/**
 * @brief Sendspin WebSocket transport supporting both MA Proxy (:8095/sendspin)
 *        and Direct Noise_KKpsk2 (:8927/sendspin) modes.
 */
class SendspinWsTransport : public ISendspinTransport
{
    Q_OBJECT

public:
    static constexpr int kHandshakeTimeoutMs = 10000;
    static constexpr int kMaxWsPayloadBytes = 8 * 1024 * 1024;

    explicit SendspinWsTransport(SettingsStore *settings, QObject *parent = nullptr);
    ~SendspinWsTransport() override;

    /** @brief Configures X25519 keys & PSK used when connecting in Mode::Direct. */
    void setNoiseCredentials(const QByteArray &localPriv,
                             const QByteArray &localPub,
                             const QByteArray &remotePub,
                             const QByteArray &psk,
                             NoiseSession::CipherSuite suite = NoiseSession::CipherSuite::AesGcm);

    State state() const override;

    /** @brief Opens the Sendspin WebSocket and runs either JSON token auth (Proxy) or Noise_KKpsk2 (Direct). */
    void connectToEndpoint(const QUrl &wsUrl,
                           const QString &authToken,
                           Mode mode) override;
    void disconnectFromEndpoint() override;
    void sendText(const QString &json) override;
    void sendBinary(const QByteArray &data) override;

private slots:
    void onSocketConnected();
    void onSocketDisconnected();
    void onSocketTextReceived(const QString &message);
    void onSocketBinaryReceived(const QByteArray &data);
    void onSocketError(QAbstractSocket::SocketError error);
    void onSslErrors(const QList<QSslError> &errors);
    void onHandshakeTimeout();

private:
    void setState(State state);
    void clearCredentials();

    SettingsStore *m_settings = nullptr;
    std::unique_ptr<QWebSocket> m_socket;
    QTimer m_handshakeTimer;
    QUrl m_wsUrl;
    QString m_authToken;
    Mode m_mode = Mode::Proxy;
    State m_state = State::Disconnected;
    bool m_suppressDisconnectSignal = false;

    NoiseSession m_noise;
    NoiseSession::CipherSuite m_noiseSuite = NoiseSession::CipherSuite::AesGcm;
    QByteArray m_localPriv;
    QByteArray m_localPub;
    QByteArray m_remotePub;
    QByteArray m_psk;
};

} // namespace ma
