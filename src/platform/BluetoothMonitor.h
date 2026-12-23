#pragma once

#include <QObject>
#include <QString>

namespace ma {

class SendspinPlayer;
class SettingsStore;

/**
 * @brief Tracks Sailfish.Bluetooth CurrentBluetoothAudioDevice state,
 *        applies A2DP sync latency offset to SendspinPlayer, and emits
 *        autoPauseRequested() when an active Bluetooth audio stream disconnects.
 */
class BluetoothMonitor : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY stateChanged)
    Q_PROPERTY(QString address READ address NOTIFY stateChanged)
    Q_PROPERTY(QString iconName READ iconName NOTIFY stateChanged)
    Q_PROPERTY(bool audioPlaying READ audioPlaying NOTIFY stateChanged)
    Q_PROPERTY(int syncOffsetMs READ syncOffsetMs WRITE setSyncOffsetMs NOTIFY syncOffsetChanged)
    Q_PROPERTY(bool autoPauseOnDisconnect READ autoPauseOnDisconnect WRITE setAutoPauseOnDisconnect NOTIFY autoPauseChanged)

public:
    explicit BluetoothMonitor(SettingsStore *settings,
                              SendspinPlayer *sendspin = nullptr,
                              QObject *parent = nullptr);
    ~BluetoothMonitor() override;

    bool available() const;
    QString address() const;
    QString iconName() const;
    bool audioPlaying() const;
    int syncOffsetMs() const;
    bool autoPauseOnDisconnect() const;

    void setSyncOffsetMs(int ms);
    void setAutoPauseOnDisconnect(bool enabled);

    /** @brief Syncs QML CurrentBluetoothAudioDevice properties into Sendspin A2DP latency. */
    Q_INVOKABLE void updateDeviceState(bool available,
                                       const QString &address,
                                       const QString &iconName,
                                       bool audioPlaying);

    /** @brief Resets A2DP offset to 0ms and requests auto-pause when BT audio drops. */
    Q_INVOKABLE void handleAudioStreamDisconnected();

signals:
    void stateChanged();
    void syncOffsetChanged();
    void autoPauseChanged();
    void autoPauseRequested();

private:
    void applyOffsetToPlayer();

    SettingsStore *m_settings = nullptr;
    SendspinPlayer *m_sendspin = nullptr;
    bool m_available = false;
    QString m_address;
    QString m_iconName;
    bool m_audioPlaying = false;
    bool m_disconnectHandled = false;
};

} // namespace ma
