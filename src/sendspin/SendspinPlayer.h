#pragma once

#include "sendspin/AudioDecoder.h"
#include "sendspin/ClockSyncFilter.h"
#include "sendspin/ISendspinTransport.h"
#include "sendspin/JitterBuffer.h"

#include <QMutex>
#include <QObject>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <atomic>
#include <memory>

class QNetworkConfigurationManager;

namespace ma {

class AudioOutputSink;
class SecretStore;
class SendspinWsTransport;
class SettingsStore;

/**
 * @brief Thread-2 worker that configures AudioDecoder, decodes incoming chunks,
 *        and pushes timestamped PCM frames into JitterBuffer.
 */
class SendspinDecoderWorker : public QObject
{
    Q_OBJECT

public:
    SendspinDecoderWorker(JitterBuffer *jitter,
                          const ClockSyncFilter *clock,
                          QObject *parent = nullptr);

public slots:
    void configureStream(const QString &codec,
                         int sampleRate,
                         int channels,
                         int inputBitDepth,
                         const QByteArray &codecHeader,
                         int outputBitDepth);
    void decodeAndPush(const QByteArray &payload,
                       qint64 serverTimestampUs,
                       qint64 extraDelayUs);
    void flushStream();
    void stopStream();

signals:
    void decoderError(const QString &error);

private:
    JitterBuffer *m_jitter = nullptr;
    const ClockSyncFilter *m_clock = nullptr;
    AudioDecoder m_decoder;
};

/**
 * @brief Complete Sendspin local player (player@v1, controller@v1, metadata@v1, artwork@v1).
 */
class SendspinPlayer : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY connectionStateChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playbackStateChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY connectionStateChanged)
    Q_PROPERTY(QString activeCodecBadge READ activeCodecBadge NOTIFY streamInfoChanged)
    Q_PROPERTY(int volume READ volume NOTIFY volumeChanged)
    Q_PROPERTY(bool muted READ muted NOTIFY volumeChanged)
    Q_PROPERTY(int clockRttMs READ clockRttMs NOTIFY telemetryChanged)
    Q_PROPERTY(int clockOffsetMs READ clockOffsetMs NOTIFY telemetryChanged)
    Q_PROPERTY(int bufferMs READ bufferMs NOTIFY telemetryChanged)
    Q_PROPERTY(int btSyncOffsetMs READ btSyncOffsetMs NOTIFY btSyncOffsetChanged)
    Q_PROPERTY(bool btAudioActive READ btAudioActive NOTIFY btSyncOffsetChanged)

public:
    explicit SendspinPlayer(SettingsStore *settings,
                            SecretStore *secrets = nullptr,
                            QObject *parent = nullptr);
    ~SendspinPlayer() override;

    bool enabled() const;
    void setEnabled(bool enabled);

    bool connected() const;
    bool playing() const;
    QString statusText() const;
    QString activeCodecBadge() const;
    int volume() const;
    bool muted() const;
    int clockRttMs() const;
    int clockOffsetMs() const;
    int bufferMs() const;
    int btSyncOffsetMs() const;
    bool btAudioActive() const;

    void setServerEndpoint(const QUrl &maBaseUrl, const QString &authToken);
    void disconnectSession();
    void setBluetoothAudioActive(bool active, int syncOffsetMs);
    void setBluetoothSyncOffsetMs(int syncOffsetMs);

    Q_INVOKABLE void reconnect();
    Q_INVOKABLE void sendControllerCommand(const QString &command);
    Q_INVOKABLE bool generateAndSaveDirectKeys();

    // Exposed for unit testing binary frame header parsing.
    static bool parseAudioBinaryFrame(const QByteArray &frame,
                                      qint64 &serverTimestampUsOut,
                                      quint32 &sendAheadUsOut,
                                      QByteArray &payloadOut);

signals:
    void enabledChanged();
    void connectionStateChanged();
    void playbackStateChanged();
    void streamInfoChanged();
    void volumeChanged();
    void telemetryChanged();
    void btSyncOffsetChanged();
    void artworkFrameReceived(const QByteArray &imageData, int channel);
    void interruptedBySystem();
    void errorOccurred(const QString &error);
    void tlsCertificateUntrusted(const QString &hostPort,
                                 const QString &sha256Fingerprint,
                                 const QString &subjectInfo,
                                 const QString &errorSummary);

private slots:
    void onTransportConnected();
    void onTransportDisconnected(const QString &reason);
    void onTransportText(const QString &json);
    void onTransportBinary(const QByteArray &data);
    void onTransportError(const QString &error);
    void onOnlineStateChanged(bool isOnline);
    void onClockTimer();
    void onStateTimer();
    void onSystemAudioInterrupted();

private:
    void sendJson(const QJsonObject &obj);
    void sendClientHello();
    void sendClientTime();
    void sendClientState();
    void handleStreamStart(const QJsonObject &payload);
    void handleStreamClear();
    void handleStreamEnd();
    void handleServerCommand(const QJsonObject &payload);
    void handleServerState(const QJsonObject &payload);
    void handleServerTime(const QJsonObject &payload);
    void setStatusText(const QString &text);
    void setPlaying(bool playing);
    QUrl buildSendspinUrl() const;

    SettingsStore *m_settings = nullptr;
    SecretStore *m_secrets = nullptr;
    std::unique_ptr<SendspinWsTransport> m_transport;
    std::unique_ptr<QNetworkConfigurationManager> m_netConfig;

    ClockSyncFilter m_clockSync;
    JitterBuffer m_jitterBuffer;

    QThread m_decoderThread;
    QThread m_audioThread;
    SendspinDecoderWorker *m_decoderWorker = nullptr; // owned by m_decoderThread
    AudioOutputSink *m_audioSink = nullptr;           // owned by m_audioThread

    QUrl m_maBaseUrl;
    QString m_authToken;
    bool m_enabled = true;
    bool m_connected = false;
    bool m_playing = false;
    bool m_streamActive = false;
    QString m_statusText;
    QString m_activeCodecBadge;

    int m_volume = 100;
    bool m_muted = false;
    bool m_btActive = false;
    int m_btSyncOffsetMs = 0;
    std::atomic<qint64> m_totalPlayoutDelayUs{250000};

    QTimer m_clockTimer;
    QTimer m_stateTimer;
    QTimer m_reconnectTimer;
    int m_clockSamplesSent = 0;
};

} // namespace ma
