#pragma once

#include <QAudio>
#include <QAudioFormat>
#include <QIODevice>
#include <QObject>
#include <QTimer>

#include <atomic>
#include <memory>

class QAudioOutput;

namespace ma {

class ClockSyncFilter;
class JitterBuffer;

/**
 * @brief Pull-mode QIODevice reading synchronized PCM frames from JitterBuffer.
 */
class JitterIODevice : public QIODevice
{
    Q_OBJECT

public:
    JitterIODevice(JitterBuffer *jitter,
                   const ClockSyncFilter *clock,
                   QAudioOutput *ownerOutput,
                   QObject *parent = nullptr);

    void setBytesPerSecond(int bytesPerSec);
    qint64 bytesAvailable() const override;

protected:
    qint64 readData(char *data, qint64 maxlen) override;
    qint64 writeData(const char *data, qint64 len) override;

private:
    JitterBuffer *m_jitter = nullptr;
    const ClockSyncFilter *m_clock = nullptr;
    QAudioOutput *m_output = nullptr;
    int m_bytesPerSecond = 192000;
};

/**
 * @brief Dedicated Thread-3 QAudioOutput sink with PulseAudio format probing
 *        and Sailfish ohm call/alarm interruption detection.
 */
class AudioOutputSink : public QObject
{
    Q_OBJECT

public:
    AudioOutputSink(JitterBuffer *jitter,
                    const ClockSyncFilter *clock,
                    QObject *parent = nullptr);
    ~AudioOutputSink() override;

    static int negotiateOutputBits(int sampleRate, int channels, int requestedBits);
    bool supports32Bit() const;

public slots:
    void probeCapabilities();
    int negotiateOutputBitsForStream(int sampleRate, int channels, int requestedBits);
    void startStream(int sampleRate, int channels, int outputBits, int bufferMs);
    void stopStream();
    void setVolume(double linearVolume);
    void setMuted(bool muted);
    void setSoftwareVolumeBypass(bool bypass);

signals:
    void streamStarted(int sampleRate, int channels, int outputBits);
    void streamStopped();
    void interruptedBySystem();
    void audioError(const QString &error);

private slots:
    void onAudioStateChanged(QAudio::State state);
    void onSuspendDebounceTimeout();

private:
    void applyEffectiveVolume();

    JitterBuffer *m_jitter = nullptr;
    const ClockSyncFilter *m_clock = nullptr;
    std::unique_ptr<QAudioOutput> m_audioOutput;
    std::unique_ptr<JitterIODevice> m_ioDevice;
    QTimer m_suspendDebounceTimer;
    double m_linearVolume = 1.0;
    bool m_muted = false;
    bool m_softwareVolumeBypass = false;
    bool m_expectingStop = false;
    bool m_hasBeenActive = false;
    std::atomic<bool> m_supports32Bit{false};
};

} // namespace ma
