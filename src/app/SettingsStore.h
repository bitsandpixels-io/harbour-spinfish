#pragma once

#include <QObject>
#include <QSettings>
#include <QString>

namespace ma {

/**
 * @brief Persistent non-secret application settings backed by QSettings.
 */
class SettingsStore : public QObject
{
    Q_OBJECT

public:
    explicit SettingsStore(QObject *parent = nullptr);

    /** @brief Last connected server URL (http/https/webrtc). */
    QString serverUrl() const;
    void setServerUrl(const QString &url);

    /** @brief Last active Music Assistant player ID across restarts. */
    QString lastPlayerId() const;
    void setLastPlayerId(const QString &playerId);

    /** @brief Returns the user-pinned SHA-256 certificate fingerprint for host:port, or empty. */
    QString trustedCertFingerprint(const QString &hostPort) const;
    void setTrustedCertFingerprint(const QString &hostPort, const QString &sha256Fingerprint);
    void clearTrustedCertFingerprint(const QString &hostPort);
    void clearAllTrustedCerts();

    /** @brief Persistent identifier identifying this device as a Sendspin player. */
    QString clientId();
    void setClientId(const QString &clientId);
    QString clientName() const;
    void setClientName(const QString &name);

    bool sendspinEnabled() const;
    void setSendspinEnabled(bool enabled);

    /** @brief Sendspin transport mode: "proxy" (:8095/sendspin) or "direct" (:8927 Noise_KKpsk2). */
    QString sendspinMode() const;
    void setSendspinMode(const QString &mode);

    /** @brief Codec preference: "auto", "flac", "opus", or "pcm". */
    QString preferredCodec() const;
    void setPreferredCodec(const QString &codec);

    bool allow24BitAudio() const;
    void setAllow24BitAudio(bool allow);

    /** @brief Target playout jitter buffer depth in ms (clamped to 80..2000). */
    int bufferMs() const;
    void setBufferMs(int ms);

    /** @brief Manual Bluetooth A2DP latency compensation in ms (clamped to 0..500). */
    int btSyncOffsetMs() const;
    void setBtSyncOffsetMs(int ms);

    bool autoPauseOnBtDisconnect() const;
    void setAutoPauseOnBtDisconnect(bool enabled);

    /** @brief WebRTC signaling WebSocket URL (defaults to wss://signaling.music-assistant.io/ws). */
    QString signalingUrl() const;
    void setSignalingUrl(const QString &url);

    /** @brief Enables live verbose debug logging to the system journal. */
    bool journalLoggingEnabled() const;
    void setJournalLoggingEnabled(bool enabled);

private:
    QString certSettingsKey(const QString &hostPort) const;

    mutable QSettings m_settings;
};

} // namespace ma
