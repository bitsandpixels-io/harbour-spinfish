#include "sendspin/AudioOutputSink.h"

#include "sendspin/ClockSyncFilter.h"
#include "sendspin/JitterBuffer.h"

#include <QAudioDeviceInfo>
#include <QAudioOutput>

#include <algorithm>
#include <cstring>

namespace ma {

JitterIODevice::JitterIODevice(JitterBuffer *jitter,
                               const ClockSyncFilter *clock,
                               QAudioOutput *ownerOutput,
                               QObject *parent)
    : QIODevice(parent)
    , m_jitter(jitter)
    , m_clock(clock)
    , m_output(ownerOutput)
{
}

void JitterIODevice::setBytesPerSecond(int bytesPerSec)
{
    m_bytesPerSecond = std::max(8000, bytesPerSec);
}

qint64 JitterIODevice::bytesAvailable() const
{
    return 65536 + QIODevice::bytesAvailable();
}

qint64 JitterIODevice::readData(char *data, qint64 maxlen)
{
    if (!data || maxlen <= 0) {
        return 0;
    }
    if (!m_jitter || !m_clock) {
        std::memset(data, 0, static_cast<size_t>(maxlen));
        return maxlen;
    }

    // Compute hardware/PulseAudio queued latency from bufferSize - bytesFree instead of
    // QAudioOutput::processedUSecs(), which drifts badly on Qt 5.6 PulseAudio backends.
    int64_t outputLatencyUs = 0;
    if (m_output && m_bytesPerSecond > 0) {
        const int bufSz = m_output->bufferSize();
        const int freeBytes = m_output->bytesFree();
        const int queuedBytes = std::max(0, bufSz - freeBytes);
        outputLatencyUs = (static_cast<int64_t>(queuedBytes) * 1000000LL) / m_bytesPerSecond;
        const int periodBytes = m_output->periodSize();
        if (periodBytes > 0) {
            outputLatencyUs += (static_cast<int64_t>(periodBytes) * 1000000LL) / (m_bytesPerSecond * 2LL);
        }
    }

    const size_t readCount = m_jitter->pull(reinterpret_cast<uint8_t *>(data),
                                            static_cast<size_t>(maxlen),
                                            m_clock->nowLocalUs(),
                                            outputLatencyUs);
    return static_cast<qint64>(readCount);
}

qint64 JitterIODevice::writeData(const char *, qint64)
{
    return -1;
}

AudioOutputSink::AudioOutputSink(JitterBuffer *jitter,
                                 const ClockSyncFilter *clock,
                                 QObject *parent)
    : QObject(parent)
    , m_jitter(jitter)
    , m_clock(clock)
    , m_suspendDebounceTimer(this)
    , m_resumeCheckTimer(this)
{
    m_suspendDebounceTimer.setSingleShot(true);
    m_suspendDebounceTimer.setInterval(400);
    connect(&m_suspendDebounceTimer, &QTimer::timeout,
            this, &AudioOutputSink::onSuspendDebounceTimeout);

    m_resumeCheckTimer.setSingleShot(true);
    m_resumeCheckTimer.setInterval(300);
    connect(&m_resumeCheckTimer, &QTimer::timeout,
            this, &AudioOutputSink::onResumeCheckTimeout);
}

AudioOutputSink::~AudioOutputSink()
{
    stopStream();
}

int AudioOutputSink::negotiateOutputBits(int sampleRate, int channels, int requestedBits)
{
    const QAudioDeviceInfo dev = QAudioDeviceInfo::defaultOutputDevice();
    if (dev.isNull()) {
        return (requestedBits >= 24) ? 32 : 16;
    }

    auto supports = [&](int bits) {
        QAudioFormat fmt;
        fmt.setSampleRate(sampleRate > 0 ? sampleRate : 48000);
        fmt.setChannelCount(channels > 0 ? channels : 2);
        fmt.setSampleSize(bits);
        fmt.setCodec(QStringLiteral("audio/pcm"));
        fmt.setByteOrder(QAudioFormat::LittleEndian);
        fmt.setSampleType(QAudioFormat::SignedInt);
        return dev.isFormatSupported(fmt);
    };

    if (requestedBits >= 24 && supports(32)) {
        return 32;
    }
    if (supports(16)) {
        return 16;
    }
    return 16;
}

bool AudioOutputSink::supports32Bit() const
{
    return m_supports32Bit.load(std::memory_order_acquire);
}

bool AudioOutputSink::needsRecovery() const
{
    return m_needsRecovery.load(std::memory_order_acquire);
}

void AudioOutputSink::probeCapabilities()
{
    const bool sup32 = (negotiateOutputBits(48000, 2, 32) == 32);
    m_supports32Bit.store(sup32, std::memory_order_release);
}

int AudioOutputSink::negotiateOutputBitsForStream(int sampleRate, int channels, int requestedBits)
{
    const int bits = negotiateOutputBits(sampleRate, channels, requestedBits);
    m_supports32Bit.store(bits == 32, std::memory_order_release);
    return bits;
}

void AudioOutputSink::startStream(int sampleRate, int channels, int outputBits, int bufferMs)
{
    stopStream();

    const int sr = std::max(8000, std::min(384000, sampleRate));
    const int ch = std::max(1, std::min(8, channels));
    int bits = (outputBits == 32) ? 32 : 16;

    QAudioFormat fmt;
    fmt.setSampleRate(sr);
    fmt.setChannelCount(ch);
    fmt.setSampleSize(bits);
    fmt.setCodec(QStringLiteral("audio/pcm"));
    fmt.setByteOrder(QAudioFormat::LittleEndian);
    fmt.setSampleType(QAudioFormat::SignedInt);

    QAudioDeviceInfo dev = QAudioDeviceInfo::defaultOutputDevice();
    if (dev.isNull()) {
        emit audioError(tr("No audio output device available"));
        return;
    }
    if (!dev.isFormatSupported(fmt)) {
        if (bits == 32) {
            fmt.setSampleSize(16);
            bits = 16;
        }
        if (!dev.isFormatSupported(fmt)) {
            const QAudioFormat nearest = dev.nearestFormat(fmt);
            if (nearest.sampleRate() != sr || nearest.channelCount() != ch
                || (nearest.sampleSize() != 16 && nearest.sampleSize() != 32)) {
                emit audioError(tr("Audio device does not support %1 Hz / %2 ch")
                                    .arg(sr)
                                    .arg(ch));
                return;
            }
            fmt = nearest;
            bits = fmt.sampleSize();
        }
    }
    m_supports32Bit.store(bits == 32, std::memory_order_release);
    if (m_jitter) {
        m_jitter->setFormat(fmt.sampleRate(), fmt.channelCount(), fmt.sampleSize() / 8);
    }

    m_streamSampleRate = fmt.sampleRate();
    m_streamChannels = fmt.channelCount();
    m_streamOutputBits = fmt.sampleSize();
    m_streamBufferMs = bufferMs;
    m_streamConfigured = true;
    m_needsRecovery.store(false, std::memory_order_release);

    m_expectingStop = false;
    m_hasBeenActive = false;
    m_suspendDebounceTimer.stop();
    m_resumeCheckTimer.stop();
    m_audioOutput.reset(new QAudioOutput(dev, fmt, this));
    // Keep PulseAudio internal buffer sized so larger user jitter buffers allow longer CPU sleep
    // intervals between pull callbacks while JitterIODevice tracks exact queued latency.
    const int deviceBufferMs = std::max(50, std::min(200, bufferMs / 2));
    const int bytesPerSec = fmt.sampleRate() * fmt.channelCount() * (fmt.sampleSize() / 8);
    m_audioOutput->setBufferSize((bytesPerSec * deviceBufferMs) / 1000);

    connect(m_audioOutput.get(), &QAudioOutput::stateChanged,
            this, &AudioOutputSink::onAudioStateChanged);

    m_ioDevice.reset(new JitterIODevice(m_jitter, m_clock, m_audioOutput.get(), this));
    m_ioDevice->setBytesPerSecond(bytesPerSec);
    m_ioDevice->open(QIODevice::ReadOnly | QIODevice::Unbuffered);

    applyEffectiveVolume();
    m_audioOutput->start(m_ioDevice.get());

    if (m_audioOutput->error() != QAudio::NoError) {
        m_needsRecovery.store(true, std::memory_order_release);
        emit audioError(tr("Audio output start error (%1)")
                            .arg(static_cast<int>(m_audioOutput->error())));
        return;
    }

    emit streamStarted(fmt.sampleRate(), fmt.channelCount(), fmt.sampleSize());
}

void AudioOutputSink::stopStream()
{
    m_expectingStop = true;
    m_streamConfigured = false;
    m_hasBeenActive = false;
    m_needsRecovery.store(false, std::memory_order_release);
    m_suspendDebounceTimer.stop();
    m_resumeCheckTimer.stop();
    if (m_audioOutput) {
        disconnect(m_audioOutput.get(), &QAudioOutput::stateChanged,
                   this, &AudioOutputSink::onAudioStateChanged);
        m_audioOutput->stop();
        m_audioOutput.reset();
    }
    if (m_ioDevice) {
        m_ioDevice->close();
        m_ioDevice.reset();
    }
    emit streamStopped();
}

void AudioOutputSink::quiesceForPause()
{
    if (!m_streamConfigured) {
        return;
    }
    m_expectingStop = true;
    m_hasBeenActive = false;
    m_needsRecovery.store(true, std::memory_order_release);
    m_suspendDebounceTimer.stop();
    m_resumeCheckTimer.stop();
    if (m_audioOutput) {
        disconnect(m_audioOutput.get(), &QAudioOutput::stateChanged,
                   this, &AudioOutputSink::onAudioStateChanged);
        m_audioOutput->stop();
        m_audioOutput.reset();
    }
    if (m_ioDevice) {
        m_ioDevice->close();
        m_ioDevice.reset();
    }
}

void AudioOutputSink::ensureActive()
{
    if (!m_streamConfigured) {
        return;
    }
    if (!m_audioOutput) {
        startStream(m_streamSampleRate, m_streamChannels, m_streamOutputBits, m_streamBufferMs);
        return;
    }
    const QAudio::State st = m_audioOutput->state();
    if (st == QAudio::ActiveState || st == QAudio::IdleState) {
        m_needsRecovery.store(false, std::memory_order_release);
        return;
    }
    if (st == QAudio::SuspendedState && m_audioOutput->error() == QAudio::NoError) {
        m_audioOutput->resume();
        if (m_audioOutput->error() == QAudio::NoError) {
            if (m_audioOutput->state() == QAudio::ActiveState
                || m_audioOutput->state() == QAudio::IdleState) {
                m_needsRecovery.store(false, std::memory_order_release);
            } else {
                m_resumeCheckTimer.start();
            }
            return;
        }
    }
    startStream(m_streamSampleRate, m_streamChannels, m_streamOutputBits, m_streamBufferMs);
}

void AudioOutputSink::setVolume(double linearVolume)
{
    m_linearVolume = std::max(0.0, std::min(1.0, linearVolume));
    applyEffectiveVolume();
}

void AudioOutputSink::setMuted(bool muted)
{
    m_muted = muted;
    applyEffectiveVolume();
}

void AudioOutputSink::setSoftwareVolumeBypass(bool bypass)
{
    m_softwareVolumeBypass = bypass;
    applyEffectiveVolume();
}

void AudioOutputSink::applyEffectiveVolume()
{
    if (!m_audioOutput) {
        return;
    }
    if (m_muted) {
        m_audioOutput->setVolume(0.0);
    } else if (m_softwareVolumeBypass) {
        m_audioOutput->setVolume(1.0);
    } else {
        m_audioOutput->setVolume(m_linearVolume);
    }
}

void AudioOutputSink::onAudioStateChanged(QAudio::State state)
{
    if (m_expectingStop) {
        return;
    }
    if (state == QAudio::ActiveState) {
        m_hasBeenActive = true;
        m_suspendDebounceTimer.stop();
        m_resumeCheckTimer.stop();
        m_needsRecovery.store(false, std::memory_order_release);
        return;
    }
    // Note: Sailfish PulseAudio/ohm can bounce briefly through SuspendedState during
    // route switches (e.g., speaker -> BT); debounce 400ms before treating it as a
    // real interruption like an incoming phone call or alarm.
    if (state == QAudio::SuspendedState) {
        if (m_hasBeenActive && !m_suspendDebounceTimer.isActive()) {
            m_suspendDebounceTimer.start();
        }
        return;
    }
    if (state == QAudio::StoppedState && m_hasBeenActive) {
        m_suspendDebounceTimer.stop();
        m_resumeCheckTimer.stop();
        m_needsRecovery.store(true, std::memory_order_release);
        if (m_audioOutput
            && m_audioOutput->error() != QAudio::NoError
            && m_audioOutput->error() != QAudio::UnderrunError) {
            emit interruptedBySystem();
        }
    }
}

void AudioOutputSink::onSuspendDebounceTimeout()
{
    if (m_expectingStop || !m_hasBeenActive || !m_audioOutput) {
        return;
    }
    if (m_audioOutput->state() == QAudio::SuspendedState) {
        m_needsRecovery.store(true, std::memory_order_release);
        emit interruptedBySystem();
    }
}

void AudioOutputSink::onResumeCheckTimeout()
{
    if (!m_streamConfigured || m_expectingStop) {
        return;
    }
    if (!m_audioOutput
        || (m_audioOutput->state() != QAudio::ActiveState
            && m_audioOutput->state() != QAudio::IdleState)) {
        startStream(m_streamSampleRate, m_streamChannels, m_streamOutputBits, m_streamBufferMs);
    }
}

} // namespace ma
