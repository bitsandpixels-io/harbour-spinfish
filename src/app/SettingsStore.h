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

    QString serverUrl() const;
    void setServerUrl(const QString &url);

    QString lastPlayerId() const;
    void setLastPlayerId(const QString &playerId);

    QString trustedCertFingerprint(const QString &hostPort) const;
    void setTrustedCertFingerprint(const QString &hostPort, const QString &sha256Fingerprint);
    void clearTrustedCertFingerprint(const QString &hostPort);
    void clearAllTrustedCerts();

    QString clientId();
    QString clientName() const;
    void setClientName(const QString &name);

    bool sendspinEnabled() const;
    void setSendspinEnabled(bool enabled);

    QString sendspinMode() const;
    void setSendspinMode(const QString &mode);

    QString preferredCodec() const;
    void setPreferredCodec(const QString &codec);

    bool allow24BitAudio() const;
    void setAllow24BitAudio(bool allow);

    int bufferMs() const;
    void setBufferMs(int ms);

    int btSyncOffsetMs() const;
    void setBtSyncOffsetMs(int ms);

    bool autoPauseOnBtDisconnect() const;
    void setAutoPauseOnBtDisconnect(bool enabled);

    QString signalingUrl() const;
    void setSignalingUrl(const QString &url);

private:
    QString certSettingsKey(const QString &hostPort) const;

    mutable QSettings m_settings;
};

} // namespace ma
