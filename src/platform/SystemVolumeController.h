#pragma once

#include <QDBusConnection>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

namespace ma {

/**
 * @brief Bidirectional synchronization with Sailfish OS PulseAudio system volume
 *        via the com.Meego.MainVolume2 D-Bus interface on PulseAudio's peer socket.
 */
class SystemVolumeController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ isAvailable NOTIFY availableChanged)
    Q_PROPERTY(int volumePercent READ volumePercent NOTIFY systemVolumeChanged)

public:
    explicit SystemVolumeController(QObject *parent = nullptr);
    ~SystemVolumeController() override;

    /** @brief Connects to PulseAudio's peer D-Bus socket, queries StepCount, and subscribes to StepsUpdated. */
    void initialize();

    bool isAvailable() const;
    int volumePercent() const;
    uint stepCount() const;
    uint currentStep() const;

    /** @brief Writes a 0..100% volume target to com.Meego.MainVolume2.CurrentStep. */
    void setVolumePercent(int percent);

    /** @brief Converts discrete PulseAudio steps [0..stepCount-1] <-> percentage [0..100]. */
    static int stepToPercent(uint step, uint stepCount);
    static uint percentToStep(int percent, uint stepCount);

signals:
    void availableChanged();
    void systemVolumeChanged(int percent);

private slots:
    void onStepsUpdated(uint stepCount, uint currentStep);
    void onReconnectTimer();

private:
    QString resolvePulseDBusAddress() const;
    bool connectToPulsePeer(const QString &address);
    void queryInitialState();
    void subscribeSignals();
    void applyStepUpdate(uint stepCount, uint currentStep, bool emitSignal);

    QDBusConnection m_pulseConn;
    QString m_connectionName;
    bool m_initialized = false;
    bool m_available = false;
    uint m_stepCount = 0;
    uint m_currentStep = 0;
    int m_volumePercent = 100;

    int m_pendingEchoStep = -1;
    QElapsedTimer m_lastWriteTimer;
    QTimer m_reconnectTimer;
    int m_reconnectAttempts = 0;
};

} // namespace ma
