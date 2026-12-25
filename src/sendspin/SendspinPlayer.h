#pragma once

#include "sendspin/AudioDecoder.h"
#include "sendspin/ClockSyncFilter.h"
#include "sendspin/ISendspinTransport.h"
#include "sendspin/JitterBuffer.h"

#include <QObject>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

#include <atomic>
#include <memory>

namespace ma {

class AudioOutputSink;
class SecretStore;
class SendspinWsTransport;
class SettingsStore;
class SystemVolumeController;
class WebRtcSendspinTransport;
class WebRtcSession;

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
                          std::atomic<int> *inFlightFrames,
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
    std::atomic<int> *m_inFlightFrames = nullptr;
    AudioDecoder m_decoder;
    QByteArray m_pcmScratch;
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
    Q_PROPERTY(QString localPublicKeyBase64 READ localPublicKeyBase64 NOTIFY directKeysChanged)
    Q_PROPERTY(bool hasDirectPairing READ hasDirectPairing NOTIFY directKeysChanged)
    Q_PROPERTY(bool systemVolumeSynced READ systemVolumeSynced NOTIFY systemVolumeSyncedChanged)

public:
    static constexpr int kMaxDecoderQueueDepth = 64;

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
    QString localPublicKeyBase64() const;
    bool hasDirectPairing() const;
    bool systemVolumeSynced() const;
    SystemVolumeController *systemVolumeController() const;

    /** @brief Wires the shared WebRTC session so webrtc:// servers use the "sendspin" DataChannel. */
    void setWebRtcSession(WebRtcSession *session);

    /** @brief Updates the target MA server endpoint and (re)connects Sendspin if enabled. */
    void setServerEndpoint(const QUrl &maBaseUrl, const QString &authToken);

    /** @brief Tears down active Sendspin transport, stops decoder/audio, and scrubs auth token. */
    void disconnectSession();

    /** @brief Updates BT A2DP playout delay compensation (applied immediately to future frames). */
    void setBluetoothAudioActive(bool active, int syncOffsetMs);
    void setBluetoothSyncOffsetMs(int syncOffsetMs);
    void updateBufferTargetMs(int bufferMs);

    /** @brief (Re)connects Sendspin using WebRTC, MA Proxy, or Direct Noise_KKpsk2 mode. */
    Q_INVOKABLE void reconnect();
    Q_INVOKABLE void setLocalVolume(int volumePercent);

    /** @brief Sends a local controller@v1 command (play/pause/next/previous) to the Sendspin group. */
    Q_INVOKABLE void sendControllerCommand(const QString &command);

    /** @brief Generates and stores an X25519 keypair in Sailfish Secrets for Direct mode. */
    Q_INVOKABLE bool generateAndSaveDirectKeys();

    /** @brief Saves the paired Direct Sendspin server public key (and optional PSK) in Sailfish Secrets. */
    Q_INVOKABLE bool importDirectPeerPairing(const QString &remotePubBase64,
                                             const QString &pskBase64 = QString());

    /** @brief Resets cached Direct mode key status after clearing Sailfish Secrets. */
    void clearDirectKeyState();

    /** @brief Returns a live snapshot of Sendspin, clock sync, buffer, and audio sink telemetry. */
    QVariantMap diagnosticsInfo() const;

    /** @brief Parses a type-4 binary audio frame (supporting both 13-byte and legacy 9-byte headers). */
    static bool parseAudioBinaryFrame(const QByteArray &frame,
                                      qint64 &serverTimestampUsOut,
                                      quint32 &sendAheadUsOut,
                                      QByteArray &payloadOut,
                                      int headerSizeHint = 0);

    /** @brief Encodes a 32-byte X25519 public key into a 43-char unpadded base64url client_id. */
    static QString clientIdFromPublicKey(const QByteArray &pubKey);

    /** @brief Resolves the Sendspin WebSocket URL for the active endpoint and effective mode. */
    QUrl buildSendspinUrl() const;
    bool effectiveDirectMode() const;

signals:
    void enabledChanged();
    void connectionStateChanged();
    void playerRegistered();
    void playbackStateChanged();
    void streamInfoChanged();
    void volumeChanged();
    void localVolumeSyncRequested(int volumePercent);
    void systemVolumeSyncedChanged();
    void telemetryChanged();
    void btSyncOffsetChanged();
    void directKeysChanged();
    void directKeysSaved(bool ok, const QString &error);
    void artworkFrameReceived(const QByteArray &imageData, int channel);
    void interruptedBySystem();
    void errorOccurred(const QString &error);
    void tlsCertificateUntrusted(const QString &hostPort,
                                 const QString &sha256Fingerprint,
                                 const QString &subjectInfo,
                                 const QString &errorSummary);

public slots:
    void onOnlineStateChanged(bool isOnline);
    void onAppActivated();
    void setAppActive(bool active);

private slots:
    void onTransportConnected();
    void onTransportDisconnected(const QString &reason);
    void onTransportText(const QString &json);
    void onTransportBinary(const QByteArray &data);
    void onTransportError(const QString &error);
    void onClockTimer();
    void onPauseQuiesceTimeout();
    void onSystemAudioInterrupted();
    void onSystemVolumeAvailableChanged();
    void onSystemVolumeChanged(int percent);
    void onInitialStateFallbackTimeout();

private:
    void loadDirectCredentialsAndConnect(const QUrl &url, quint64 connGen);
    void refreshDirectKeySummary();
    bool generateAndSaveDirectKeysInternal(bool emitUiFeedback, bool reconnectAfterSave);
    void stopTransport(bool clearEndpoint);
    void sendJson(const QJsonObject &obj);
    void sendClientHello();
    void sendClientTime();
    void sendClientState();
    void maybeSendInitialClientState();
    void updateClockTimerCadence();
    void scheduleReconnect();
    void resetReconnectBackoff();
    int detectAudioHeaderBytes(const QByteArray &frame) const;
    void applyVolumeToOutput(int volumePercent, bool updateSystem);
    void handleStreamStart(const QJsonObject &payload);
    void handleStreamClear();
    void handleStreamEnd();
    void handleServerCommand(const QJsonObject &payload);
    void handleServerState(const QJsonObject &payload);
    void handleServerTime(const QJsonObject &payload);
    void setStatusText(const QString &text);
    void setPlaying(bool playing);

    SettingsStore *m_settings = nullptr;
    SecretStore *m_secrets = nullptr;
    SystemVolumeController *m_systemVolume = nullptr;
    std::unique_ptr<SendspinWsTransport> m_wsTransport;
    std::unique_ptr<WebRtcSendspinTransport> m_webrtcTransport;
    ISendspinTransport *m_activeTransport = nullptr;

    ClockSyncFilter m_clockSync;
    JitterBuffer m_jitterBuffer;
    std::atomic<int> m_inFlightDecoderFrames{0};

    QThread m_decoderThread;
    SendspinDecoderWorker *m_decoderWorker = nullptr; // owned by m_decoderThread
    AudioOutputSink *m_audioSink = nullptr;           // owned by this (main thread for ResourcePolicyPlugin)

    QUrl m_maBaseUrl;
    QString m_authToken;
    bool m_enabled = true;
    bool m_shouldBeConnected = false;
    bool m_connected = false;
    bool m_playing = false;
    bool m_streamActive = false;
    bool m_serverHelloReceived = false;
    bool m_initialStateSent = false;
    quint64 m_connectGeneration = 0;
    QString m_statusText;
    QString m_activeCodec;
    QString m_activeCodecBadge;
    QString m_localPublicKeyBase64;
    bool m_hasDirectPairing = false;
    bool m_directPubLoaded = false;
    bool m_generatingUnifiedKey = false;
    int m_detectedAudioHeaderBytes = 0;

    int m_volume = 100;
    bool m_muted = false;
    bool m_btActive = false;
    int m_btSyncOffsetMs = 0;
    std::atomic<qint64> m_totalPlayoutDelayUs{250000};

    QTimer m_clockTimer;
    QTimer m_reconnectTimer;
    QTimer m_initialStateFallbackTimer;
    QTimer m_pauseQuiesceTimer;
    int m_clockSamplesSent = 0;
    int m_reconnectBackoffMs = 1500;
    qint64 m_lastClockTickUs = 0;
    qint64 m_lastServerActivityUs = 0;
    int m_unansweredTimePings = 0;
    bool m_appActive = true;
    bool m_isOnline = true;
    bool m_pendingVolumeSync = false;
    int m_reconnectCount = 0;
    quint64 m_droppedDecoderFrames = 0;
    quint64 m_decoderErrorCount = 0;
};

} // namespace ma
