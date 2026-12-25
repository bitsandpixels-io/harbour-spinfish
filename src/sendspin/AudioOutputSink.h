#pragma once

#include <QAudio>
#include <QAudioFormat>
#include <QIODevice>
#include <QObject>
#include <QString>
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
                   std::atomic<qint64> *outputLatencyUsOut = nullptr,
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
    std::atomic<qint64> *m_outputLatencyUsOut = nullptr;
    int m_bytesPerSecond = 192000;
};

/**
 * @brief Pull-mode QAudioOutput sink with PulseAudio format probing
 *        and Sailfish ohm call/alarm interruption detection.
 *
 * Kept on the main Qt thread so QAudioOutput shares thread affinity with
 * Sailfish's ResourcePolicyPlugin while heavy audio decoding remains offloaded
 * to SendspinDecoderWorker.
 */
class AudioOutputSink : public QObject
{
    Q_OBJECT

public:
    AudioOutputSink(JitterBuffer *jitter,
                    const ClockSyncFilter *clock,
                    QObject *parent = nullptr);
    ~AudioOutputSink() override;

    /** @brief Probes whether 32-bit S32LE output is supported (PulseAudio on Sailfish hates packed 24-bit). */
    static int negotiateOutputBits(int sampleRate, int channels, int requestedBits);
    bool supports32Bit() const;
    bool needsRecovery() const;

    QString audioStateLabel() const;
    int activeSampleRate() const;
    int activeChannels() const;
    int activeOutputBits() const;
    int deviceBufferBytes() const;
    int devicePeriodBytes() const;
    qint64 lastOutputLatencyUs() const;

public slots:
    /** @brief Probes default PulseAudio sink for 32-bit PCM support (run on Thread 3). */
    void probeCapabilities();
    int negotiateOutputBitsForStream(int sampleRate, int channels, int requestedBits);

    /** @brief Stops any active stream and opens QAudioOutput with pull-mode JitterIODevice. */
    void startStream(int sampleRate, int channels, int outputBits, int bufferMs);

    /** @brief Cleanly stops QAudioOutput without tripping the ohm interruption signal. */
    void stopStream();

    /** @brief Releases QAudioOutput while paused so PulseAudio can suspend hardware sinks. */
    void quiesceForPause();

    /** @brief Resumes or recreates QAudioOutput if suspended/stopped by system audio policy. */
    void ensureActive();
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
    void onResumeCheckTimeout();

private:
    void applyEffectiveVolume();

    JitterBuffer *m_jitter = nullptr;
    const ClockSyncFilter *m_clock = nullptr;
    std::unique_ptr<QAudioOutput> m_audioOutput;
    std::unique_ptr<JitterIODevice> m_ioDevice;
    QTimer m_suspendDebounceTimer;
    QTimer m_resumeCheckTimer;
    double m_linearVolume = 1.0;
    bool m_muted = false;
    bool m_softwareVolumeBypass = false;
    bool m_expectingStop = false;
    bool m_hasBeenActive = false;
    bool m_streamConfigured = false;
    int m_streamSampleRate = 48000;
    int m_streamChannels = 2;
    int m_streamOutputBits = 16;
    int m_streamBufferMs = 250;
    std::atomic<bool> m_supports32Bit{false};
    std::atomic<bool> m_needsRecovery{false};
    std::atomic<int> m_telemetryAudioState{0}; // 0=Stopped, 1=Active, 2=Idle, 3=Suspended, 4=Quiesced
    std::atomic<int> m_telemetrySampleRate{0};
    std::atomic<int> m_telemetryChannels{0};
    std::atomic<int> m_telemetryOutputBits{0};
    std::atomic<int> m_telemetryBufferBytes{0};
    std::atomic<int> m_telemetryPeriodBytes{0};
    std::atomic<qint64> m_telemetryOutputLatencyUs{0};
};

} // namespace ma
