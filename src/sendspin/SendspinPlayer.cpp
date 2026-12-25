#include "sendspin/SendspinPlayer.h"

#include "AppVersion.h"

#include "app/DebugLog.h"
#include "app/SecretStore.h"
#include "app/SettingsStore.h"
#include "platform/SystemVolumeController.h"
#include "sendspin/AudioOutputSink.h"
#include "sendspin/NoiseSession.h"
#include "sendspin/SendspinWsTransport.h"
#include "sendspin/WebRtcSendspinTransport.h"
#include "transport/WebRtcSession.h"
#include "transport/WebRtcUtils.h"

#include <opus.h>

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QPointer>
#include <QSysInfo>
#include <QtEndian>

#include <openssl/crypto.h>
#include <openssl/rand.h>

namespace ma {

namespace {
constexpr quint8 kSendspinMsgPlayerAudio = 4;
constexpr quint8 kSendspinMsgArtworkMin = 8;
constexpr quint8 kSendspinMsgArtworkMax = 11;
constexpr quint32 kMaxPlausibleSendAheadUs = 60000000U;
constexpr int kFastClockBurstSamples = 8;
constexpr int kFastClockIntervalMs = 250;
constexpr int kStreamingClockIntervalMs = 5000;
constexpr int kIdleForegroundClockIntervalMs = 30000;
constexpr int kInitialReconnectBackoffMs = 1500;
constexpr int kMaxReconnectBackoffMs = 30000;
constexpr int kPauseQuiesceDelayMs = 1500;

bool isFlacSyncAtOffset(const QByteArray &frame, int offset)
{
    if (offset < 0 || offset + 2 > frame.size()) {
        return false;
    }
    const auto b0 = static_cast<unsigned char>(frame.at(offset));
    const auto b1 = static_cast<unsigned char>(frame.at(offset + 1));
    return b0 == 0xFF && (b1 & 0xFC) == 0xF8;
}

qint64 parseServerMicros(const QJsonValue &val)
{
    bool ok = false;
    const qint64 asInt = val.toVariant().toLongLong(&ok);
    if (ok && asInt > 0) {
        return asInt;
    }
    const double asDouble = val.toDouble(0.0);
    return (asDouble > 0.0) ? static_cast<qint64>(asDouble) : 0;
}

void cleanseByteArray(QByteArray &buf)
{
    if (!buf.isEmpty()) {
        OPENSSL_cleanse(buf.data(), static_cast<size_t>(buf.size()));
    }
    buf.clear();
}

QString formatSampleRateKhz(int sampleRate)
{
    if (sampleRate % 1000 == 0) {
        return QCoreApplication::translate("ma::SendspinPlayer", "%1kHz").arg(sampleRate / 1000);
    }
    return QCoreApplication::translate("ma::SendspinPlayer", "%1kHz")
        .arg(QLocale().toString(static_cast<double>(sampleRate) / 1000.0, 'f', 1));
}
} // namespace

SendspinDecoderWorker::SendspinDecoderWorker(JitterBuffer *jitter,
                                             const ClockSyncFilter *clock,
                                             std::atomic<int> *inFlightFrames,
                                             QObject *parent)
    : QObject(parent)
    , m_jitter(jitter)
    , m_clock(clock)
    , m_inFlightFrames(inFlightFrames)
{
}

void SendspinDecoderWorker::configureStream(const QString &codec,
                                            int sampleRate,
                                            int channels,
                                            int inputBitDepth,
                                            const QByteArray &codecHeader,
                                            int outputBitDepth)
{
    if (m_jitter) {
        m_jitter->flushFromProducer();
        m_jitter->setFormat(sampleRate, channels, outputBitDepth / 8);
    }
    QString err;
    if (!m_decoder.configure(codec, sampleRate, channels, inputBitDepth, codecHeader, outputBitDepth, &err)) {
        emit decoderError(err);
    }
}

void SendspinDecoderWorker::decodeAndPush(const QByteArray &payload,
                                          qint64 serverTimestampUs,
                                          qint64 extraDelayUs)
{
    if (m_inFlightFrames) {
        m_inFlightFrames->fetch_sub(1, std::memory_order_acq_rel);
    }
    if (!m_jitter || !m_clock) {
        return;
    }
    QString err;
    if (!m_decoder.decodeChunk(payload, m_pcmScratch, &err)) {
        emit decoderError(err);
        return;
    }
    if (m_pcmScratch.isEmpty()) {
        return;
    }
    const int64_t targetLocalUs = m_clock->isSynchronized()
                                      ? (m_clock->serverToLocalUs(serverTimestampUs) + extraDelayUs)
                                      : (m_clock->nowLocalUs() + extraDelayUs);
    m_jitter->push(reinterpret_cast<const uint8_t *>(m_pcmScratch.constData()),
                   static_cast<size_t>(m_pcmScratch.size()),
                   targetLocalUs);
}

void SendspinDecoderWorker::flushStream()
{
    m_decoder.flush();
    if (m_jitter) {
        m_jitter->flushFromProducer();
    }
}

void SendspinDecoderWorker::stopStream()
{
    m_decoder.reset();
    m_pcmScratch.clear();
    if (m_jitter) {
        m_jitter->flushFromProducer();
    }
}

SendspinPlayer::SendspinPlayer(SettingsStore *settings,
                               SecretStore *secrets,
                               QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_secrets(secrets)
    , m_systemVolume(new SystemVolumeController(this))
    , m_wsTransport(new SendspinWsTransport(settings, this))
    , m_activeTransport(m_wsTransport.get())
{
    m_enabled = m_settings ? m_settings->sendspinEnabled() : true;
    const int bufMs = m_settings ? m_settings->bufferMs() : 250;
    m_totalPlayoutDelayUs.store(static_cast<qint64>(bufMs) * 1000LL, std::memory_order_relaxed);

    m_systemVolume->initialize();
    if (m_systemVolume->isAvailable()) {
        m_volume = m_systemVolume->volumePercent();
    }
    connect(m_systemVolume, &SystemVolumeController::availableChanged,
            this, &SendspinPlayer::onSystemVolumeAvailableChanged);
    connect(m_systemVolume, &SystemVolumeController::systemVolumeChanged,
            this, &SendspinPlayer::onSystemVolumeChanged);

    m_decoderWorker = new SendspinDecoderWorker(&m_jitterBuffer, &m_clockSync, &m_inFlightDecoderFrames);
    m_decoderWorker->moveToThread(&m_decoderThread);
    connect(&m_decoderThread, &QThread::finished, m_decoderWorker, &QObject::deleteLater);
    connect(m_decoderWorker, &SendspinDecoderWorker::decoderError,
            this, [this](const QString &err) {
        ++m_decoderErrorCount;
        qCDebug(lcSpinfishSendspin) << "Decoder error:" << err;
        emit errorOccurred(err);
    });
    m_decoderThread.start(QThread::HighPriority);

    m_audioSink = new AudioOutputSink(&m_jitterBuffer, &m_clockSync, this);
    connect(m_audioSink, &AudioOutputSink::interruptedBySystem,
            this, &SendspinPlayer::onSystemAudioInterrupted);
    connect(m_audioSink, &AudioOutputSink::audioError,
            this, &SendspinPlayer::errorOccurred);
    QMetaObject::invokeMethod(m_audioSink, "probeCapabilities", Qt::QueuedConnection);
    m_audioSink->setSoftwareVolumeBypass(m_systemVolume->isAvailable());
    if (!m_systemVolume->isAvailable()) {
        m_audioSink->setVolume(static_cast<double>(m_volume) / 100.0);
    }

    connect(m_wsTransport.get(), &ISendspinTransport::connected,
            this, &SendspinPlayer::onTransportConnected);
    connect(m_wsTransport.get(), &ISendspinTransport::disconnected,
            this, &SendspinPlayer::onTransportDisconnected);
    connect(m_wsTransport.get(), &ISendspinTransport::textReceived,
            this, &SendspinPlayer::onTransportText);
    connect(m_wsTransport.get(), &ISendspinTransport::binaryReceived,
            this, &SendspinPlayer::onTransportBinary);
    connect(m_wsTransport.get(), &ISendspinTransport::transportError,
            this, &SendspinPlayer::onTransportError);
    connect(m_wsTransport.get(), &ISendspinTransport::tlsCertificateUntrusted,
            this, &SendspinPlayer::tlsCertificateUntrusted);

    m_clockTimer.setTimerType(Qt::CoarseTimer);
    m_clockTimer.setInterval(kFastClockIntervalMs);
    connect(&m_clockTimer, &QTimer::timeout, this, &SendspinPlayer::onClockTimer);

    m_reconnectTimer.setTimerType(Qt::CoarseTimer);
    m_reconnectTimer.setSingleShot(true);
    m_reconnectTimer.setInterval(kInitialReconnectBackoffMs);
    connect(&m_reconnectTimer, &QTimer::timeout, this, &SendspinPlayer::reconnect);

    m_initialStateFallbackTimer.setSingleShot(true);
    m_initialStateFallbackTimer.setInterval(750);
    connect(&m_initialStateFallbackTimer, &QTimer::timeout,
            this, &SendspinPlayer::onInitialStateFallbackTimeout);

    m_pauseQuiesceTimer.setTimerType(Qt::CoarseTimer);
    m_pauseQuiesceTimer.setSingleShot(true);
    m_pauseQuiesceTimer.setInterval(kPauseQuiesceDelayMs);
    connect(&m_pauseQuiesceTimer, &QTimer::timeout,
            this, &SendspinPlayer::onPauseQuiesceTimeout);

    refreshDirectKeySummary();
}

SendspinPlayer::~SendspinPlayer()
{
    m_shouldBeConnected = false;
    m_clockTimer.stop();
    m_reconnectTimer.stop();
    m_initialStateFallbackTimer.stop();
    m_pauseQuiesceTimer.stop();
    if (m_wsTransport) {
        disconnect(m_wsTransport.get(), nullptr, this, nullptr);
    }
    if (m_webrtcTransport) {
        disconnect(m_webrtcTransport.get(), nullptr, this, nullptr);
    }
    m_authToken.fill(QChar(0));
    m_authToken.clear();
    if (m_audioSink) {
        m_audioSink->stopStream();
    }
    m_decoderThread.quit();
    m_decoderThread.wait();
}

bool SendspinPlayer::enabled() const { return m_enabled; }

void SendspinPlayer::setEnabled(bool enabled)
{
    if (m_enabled == enabled) {
        return;
    }
    m_enabled = enabled;
    if (m_settings) {
        m_settings->setSendspinEnabled(enabled);
    }
    emit enabledChanged();
    if (m_enabled) {
        m_shouldBeConnected = m_maBaseUrl.isValid();
        reconnect();
    } else {
        m_shouldBeConnected = false;
        stopTransport(false);
    }
}

bool SendspinPlayer::connected() const { return m_connected; }
bool SendspinPlayer::playing() const { return m_playing; }
QString SendspinPlayer::statusText() const { return m_statusText; }
QString SendspinPlayer::activeCodecBadge() const { return m_activeCodecBadge; }
int SendspinPlayer::volume() const { return m_volume; }
bool SendspinPlayer::muted() const { return m_muted; }
int SendspinPlayer::clockRttMs() const { return static_cast<int>(m_clockSync.lastRttUs() / 1000LL); }
int SendspinPlayer::clockOffsetMs() const { return static_cast<int>(m_clockSync.offsetUs() / 1000LL); }
int SendspinPlayer::bufferMs() const { return m_jitterBuffer.bufferedMs(); }
int SendspinPlayer::btSyncOffsetMs() const { return m_btSyncOffsetMs; }
bool SendspinPlayer::btAudioActive() const { return m_btActive; }
QString SendspinPlayer::localPublicKeyBase64() const { return m_localPublicKeyBase64; }
bool SendspinPlayer::hasDirectPairing() const { return m_hasDirectPairing; }
bool SendspinPlayer::systemVolumeSynced() const { return m_systemVolume && m_systemVolume->isAvailable(); }
SystemVolumeController *SendspinPlayer::systemVolumeController() const { return m_systemVolume; }

void SendspinPlayer::setWebRtcSession(WebRtcSession *session)
{
    if (m_webrtcTransport) {
        m_webrtcTransport->disconnectFromEndpoint();
        m_webrtcTransport.reset();
    }
    if (!session) {
        return;
    }
    m_webrtcTransport.reset(new WebRtcSendspinTransport(session, this));
    connect(m_webrtcTransport.get(), &ISendspinTransport::connected,
            this, &SendspinPlayer::onTransportConnected);
    connect(m_webrtcTransport.get(), &ISendspinTransport::disconnected,
            this, &SendspinPlayer::onTransportDisconnected);
    connect(m_webrtcTransport.get(), &ISendspinTransport::textReceived,
            this, &SendspinPlayer::onTransportText);
    connect(m_webrtcTransport.get(), &ISendspinTransport::binaryReceived,
            this, &SendspinPlayer::onTransportBinary);
    connect(m_webrtcTransport.get(), &ISendspinTransport::transportError,
            this, &SendspinPlayer::onTransportError);
}

void SendspinPlayer::setServerEndpoint(const QUrl &maBaseUrl, const QString &authToken)
{
    const bool sameEndpoint = (m_maBaseUrl == maBaseUrl && m_authToken == authToken);
    m_maBaseUrl = maBaseUrl;
    m_authToken = authToken;
    m_shouldBeConnected = m_enabled && m_maBaseUrl.isValid();
    if (!m_shouldBeConnected) {
        return;
    }
    if (m_secrets && m_directPubLoaded && m_localPublicKeyBase64.isEmpty()) {
        if (!m_generatingUnifiedKey && generateAndSaveDirectKeysInternal(false, true)) {
            return;
        }
    }
    if (!m_generatingUnifiedKey) {
        resetReconnectBackoff();
        if (sameEndpoint && m_connected) {
            onAppActivated();
        } else {
            reconnect();
        }
    }
}

void SendspinPlayer::disconnectSession()
{
    stopTransport(true);
}

void SendspinPlayer::stopTransport(bool clearEndpoint)
{
    ++m_connectGeneration;
    m_shouldBeConnected = false;
    m_reconnectTimer.stop();
    m_clockTimer.stop();
    m_pauseQuiesceTimer.stop();
    resetReconnectBackoff();
    handleStreamEnd();
    if (clearEndpoint) {
        m_maBaseUrl = QUrl();
        m_authToken.fill(QChar(0));
        m_authToken.clear();
        m_reconnectCount = 0;
        m_droppedDecoderFrames = 0;
        m_decoderErrorCount = 0;
    }
    m_wsTransport->disconnectFromEndpoint();
    if (m_webrtcTransport) {
        m_webrtcTransport->disconnectFromEndpoint();
    }
    if (m_connected) {
        m_connected = false;
    }
    setPlaying(false);
    setStatusText(tr("Disconnected"));
    emit connectionStateChanged();
}

void SendspinPlayer::clearDirectKeyState()
{
    const bool changed = !m_localPublicKeyBase64.isEmpty() || m_hasDirectPairing;
    m_localPublicKeyBase64.clear();
    m_hasDirectPairing = false;
    m_directPubLoaded = true;
    m_generatingUnifiedKey = false;
    if (m_wsTransport) {
        m_wsTransport->setNoiseCredentials(QByteArray(), QByteArray(), QByteArray(), QByteArray());
    }
    if (changed) {
        emit directKeysChanged();
    }
}

QVariantMap SendspinPlayer::diagnosticsInfo() const
{
    QVariantMap info;
    const JitterBuffer::Stats jb = m_jitterBuffer.stats();
    const int targetBufMs = m_settings ? m_settings->bufferMs() : 250;
    const int bufferedMs = m_jitterBuffer.bufferedMs();
    const int totalDelayMs = static_cast<int>(m_totalPlayoutDelayUs.load(std::memory_order_relaxed) / 1000LL);

    QString modeLabel = QStringLiteral("MA Proxy");
    QString endpointUrl;
    if (WebRtcUtils::isWebRtcUrl(m_maBaseUrl)) {
        modeLabel = QStringLiteral("WebRTC DataChannel");
        endpointUrl = m_maBaseUrl.toString(QUrl::RemoveUserInfo);
    } else if (effectiveDirectMode()) {
        modeLabel = QStringLiteral("Direct Noise_KKpsk2");
        endpointUrl = buildSendspinUrl().toString(QUrl::RemoveUserInfo);
    } else {
        endpointUrl = buildSendspinUrl().toString(QUrl::RemoveUserInfo);
    }

    QString headerLabel = QStringLiteral("Auto");
    if (m_detectedAudioHeaderBytes == 13) {
        headerLabel = QStringLiteral("13-byte");
    } else if (m_detectedAudioHeaderBytes == 9) {
        headerLabel = QStringLiteral("9-byte legacy");
    }

    int fillPercent = 0;
    if (targetBufMs > 0) {
        fillPercent = qBound(0, (bufferedMs * 100) / targetBufMs, 100);
    }

    info.insert(QStringLiteral("enabled"), m_enabled);
    info.insert(QStringLiteral("connected"), m_connected);
    info.insert(QStringLiteral("playing"), m_playing);
    info.insert(QStringLiteral("streamActive"), m_streamActive);
    info.insert(QStringLiteral("statusText"), m_statusText);
    info.insert(QStringLiteral("modeLabel"), modeLabel);
    info.insert(QStringLiteral("endpointUrl"), endpointUrl);
    info.insert(QStringLiteral("codecBadge"), m_activeCodecBadge);
    info.insert(QStringLiteral("headerFormat"), headerLabel);
    info.insert(QStringLiteral("reconnectCount"), m_reconnectCount);
    info.insert(QStringLiteral("unansweredPings"), m_unansweredTimePings);

    info.insert(QStringLiteral("clockSynchronized"), m_clockSync.isSynchronized());
    info.insert(QStringLiteral("clockSource"),
                m_clockSync.usingBootTime() ? QStringLiteral("CLOCK_BOOTTIME")
                                            : QStringLiteral("QElapsedTimer"));
    info.insert(QStringLiteral("clockRttMs"), static_cast<int>(m_clockSync.lastRttUs() / 1000LL));
    info.insert(QStringLiteral("clockMinRttMs"), static_cast<int>(m_clockSync.minRttUs() / 1000LL));
    info.insert(QStringLiteral("clockMedianRttMs"), static_cast<int>(m_clockSync.medianRttUs() / 1000LL));
    info.insert(QStringLiteral("clockOffsetMs"), static_cast<int>(m_clockSync.offsetUs() / 1000LL));
    info.insert(QStringLiteral("clockDriftPpm"), m_clockSync.driftPpm());
    info.insert(QStringLiteral("clockSamples"), m_clockSync.sampleCount());
    info.insert(QStringLiteral("clockRejectedSamples"), m_clockSync.rejectedCount());

    info.insert(QStringLiteral("bufferedMs"), bufferedMs);
    info.insert(QStringLiteral("targetBufferMs"), targetBufMs);
    info.insert(QStringLiteral("btSyncOffsetMs"), m_btSyncOffsetMs);
    info.insert(QStringLiteral("totalPlayoutDelayMs"), totalDelayMs);
    info.insert(QStringLiteral("bufferFillPercent"), fillPercent);
    info.insert(QStringLiteral("bufferedBytes"), static_cast<qulonglong>(jb.bufferedBytes));
    info.insert(QStringLiteral("bufferCapacityBytes"), static_cast<qulonglong>(jb.capacityBytes));
    info.insert(QStringLiteral("jitterDriftMs"), static_cast<double>(jb.driftUs) / 1000.0);
    info.insert(QStringLiteral("underruns"), static_cast<qulonglong>(jb.underruns));
    info.insert(QStringLiteral("slipCorrections"), static_cast<qulonglong>(jb.slipCorrections));
    info.insert(QStringLiteral("hardResyncs"), static_cast<qulonglong>(jb.hardResyncs));

    info.insert(QStringLiteral("decoderQueueDepth"),
                m_inFlightDecoderFrames.load(std::memory_order_acquire));
    info.insert(QStringLiteral("decoderQueueMax"), kMaxDecoderQueueDepth);
    info.insert(QStringLiteral("droppedDecoderFrames"), static_cast<qulonglong>(m_droppedDecoderFrames));
    info.insert(QStringLiteral("decoderErrors"), static_cast<qulonglong>(m_decoderErrorCount));

    if (m_audioSink) {
        info.insert(QStringLiteral("audioSinkState"), m_audioSink->audioStateLabel());
        info.insert(QStringLiteral("supports32Bit"), m_audioSink->supports32Bit());
        info.insert(QStringLiteral("audioNeedsRecovery"), m_audioSink->needsRecovery());
        info.insert(QStringLiteral("audioSinkLatencyMs"),
                    static_cast<int>(m_audioSink->lastOutputLatencyUs() / 1000LL));
        info.insert(QStringLiteral("audioOutputBits"), m_audioSink->activeOutputBits());
        info.insert(QStringLiteral("audioDeviceBufferBytes"), m_audioSink->deviceBufferBytes());
        info.insert(QStringLiteral("audioDevicePeriodBytes"), m_audioSink->devicePeriodBytes());
    }
    return info;
}

void SendspinPlayer::setBluetoothAudioActive(bool active, int syncOffsetMs)
{
    const int effectiveOffset = active ? syncOffsetMs : 0;
    if (m_btActive == active && m_btSyncOffsetMs == effectiveOffset) {
        return;
    }
    m_btActive = active;
    m_btSyncOffsetMs = effectiveOffset;
    const int bufMs = m_settings ? m_settings->bufferMs() : 250;
    m_totalPlayoutDelayUs.store(static_cast<qint64>(bufMs + m_btSyncOffsetMs) * 1000LL,
                                std::memory_order_relaxed);
    emit btSyncOffsetChanged();
}

void SendspinPlayer::setBluetoothSyncOffsetMs(int syncOffsetMs)
{
    setBluetoothAudioActive(m_btActive, syncOffsetMs);
}

void SendspinPlayer::updateBufferTargetMs(int bufferMs)
{
    const int clamped = qBound(80, bufferMs, 2000);
    m_totalPlayoutDelayUs.store(static_cast<qint64>(clamped + m_btSyncOffsetMs) * 1000LL,
                                std::memory_order_relaxed);
}

void SendspinPlayer::reconnect()
{
    if (!m_enabled || !m_maBaseUrl.isValid()) {
        return;
    }
    m_shouldBeConnected = true;
    m_reconnectTimer.stop();
    if (WebRtcUtils::isWebRtcUrl(m_maBaseUrl)) {
        if (!m_webrtcTransport) {
            m_shouldBeConnected = false;
            const QString msg = tr("WebRTC Sendspin transport is not initialized.");
            setStatusText(msg);
            emit errorOccurred(msg);
            return;
        }
        m_wsTransport->disconnectFromEndpoint();
        m_activeTransport = m_webrtcTransport.get();
        setStatusText(tr("Connecting Sendspin WebRTC..."));
        m_webrtcTransport->connectToEndpoint(m_maBaseUrl, m_authToken, ISendspinTransport::Mode::Proxy);
        return;
    }

    if (m_webrtcTransport) {
        m_webrtcTransport->disconnectFromEndpoint();
    }
    m_activeTransport = m_wsTransport.get();

    const QUrl url = buildSendspinUrl();
    if (!url.isValid()) {
        return;
    }
    const quint64 connGen = ++m_connectGeneration;
    const bool directMode = effectiveDirectMode();
    setStatusText(directMode ? tr("Connecting direct Sendspin...")
                             : tr("Connecting Sendspin proxy..."));
    if (directMode) {
        if (!m_secrets) {
            m_shouldBeConnected = false;
            const QString msg = tr("Direct Sendspin requires Sailfish Secrets key storage.");
            setStatusText(msg);
            emit errorOccurred(msg);
            return;
        }
        loadDirectCredentialsAndConnect(url, connGen);
        return;
    }
    m_wsTransport->connectToEndpoint(url, m_authToken, ISendspinTransport::Mode::Proxy);
}

void SendspinPlayer::loadDirectCredentialsAndConnect(const QUrl &url, quint64 connGen)
{
    struct LoadedCreds {
        QByteArray priv;
        QByteArray pub;
        QByteArray rpub;
        QByteArray psk;
        bool privFound = false;
        bool pubFound = false;
        bool rpubFound = false;
        bool pskFound = false;
        QString error;
        int remaining = 4;

        ~LoadedCreds()
        {
            cleanseByteArray(priv);
            cleanseByteArray(psk);
        }
    };

    auto creds = std::make_shared<LoadedCreds>();
    QPointer<SendspinPlayer> guard(this);

    auto onStepDone = [guard, creds, url, connGen]() {
        if (--creds->remaining > 0) {
            return;
        }
        if (!guard || connGen != guard->m_connectGeneration || !guard->m_shouldBeConnected) {
            return;
        }
        if (!creds->error.isEmpty()) {
            guard->m_shouldBeConnected = false;
            guard->setStatusText(creds->error);
            emit guard->errorOccurred(creds->error);
            return;
        }
        if (!creds->privFound || !creds->pubFound || !creds->rpubFound
            || creds->priv.size() != NoiseSession::kKeySize
            || creds->pub.size() != NoiseSession::kKeySize
            || creds->rpub.size() != NoiseSession::kKeySize) {
            guard->m_shouldBeConnected = false;
            const QString msg = tr("Direct Sendspin keys or paired server key are missing. "
                                   "Generate keys and import the server public key in Settings.");
            guard->setStatusText(msg);
            emit guard->errorOccurred(msg);
            return;
        }
        const QByteArray effectivePsk = (creds->pskFound && creds->psk.size() == NoiseSession::kKeySize)
                                            ? creds->psk
                                            : NoiseSession::defaultSentinelPsk();
        guard->m_wsTransport->setNoiseCredentials(creds->priv, creds->pub, creds->rpub, effectivePsk);
        guard->m_wsTransport->connectToEndpoint(url, guard->m_authToken, ISendspinTransport::Mode::Direct);
    };

    m_secrets->loadSecret(QString::fromLatin1(SecretStore::kKeySendspinPriv),
                          [creds, onStepDone](const QByteArray &val, bool found, const QString &err) {
        creds->priv = val;
        creds->privFound = found;
        if (!err.isEmpty() && creds->error.isEmpty()) {
            creds->error = err;
        }
        onStepDone();
    });
    m_secrets->loadSecret(QString::fromLatin1(SecretStore::kKeySendspinPub),
                          [creds, onStepDone](const QByteArray &val, bool found, const QString &err) {
        creds->pub = val;
        creds->pubFound = found;
        if (!err.isEmpty() && creds->error.isEmpty()) {
            creds->error = err;
        }
        onStepDone();
    });
    m_secrets->loadSecret(QString::fromLatin1(SecretStore::kKeySendspinRemotePub),
                          [creds, onStepDone](const QByteArray &val, bool found, const QString &err) {
        creds->rpub = val;
        creds->rpubFound = found;
        if (!err.isEmpty() && creds->error.isEmpty()) {
            creds->error = err;
        }
        onStepDone();
    });
    m_secrets->loadSecret(QString::fromLatin1(SecretStore::kKeySendspinPsk),
                          [creds, onStepDone](const QByteArray &val, bool found, const QString &err) {
        creds->psk = val;
        creds->pskFound = found;
        if (!err.isEmpty() && creds->error.isEmpty()) {
            creds->error = err;
        }
        onStepDone();
    });
}

void SendspinPlayer::refreshDirectKeySummary()
{
    if (!m_secrets) {
        m_directPubLoaded = true;
        return;
    }
    QPointer<SendspinPlayer> guard(this);
    m_secrets->loadSecret(QString::fromLatin1(SecretStore::kKeySendspinPub),
                          [guard](const QByteArray &pub, bool found, const QString &) {
        if (!guard) {
            return;
        }
        guard->m_directPubLoaded = true;
        const bool validKey = found && pub.size() == NoiseSession::kKeySize;
        const QString b64 = validKey
                                ? QString::fromLatin1(pub.toBase64())
                                : QString();
        if (validKey && guard->m_settings) {
            const QString unifiedCid = clientIdFromPublicKey(pub);
            if (!unifiedCid.isEmpty() && guard->m_settings->clientId() != unifiedCid) {
                guard->m_settings->setClientId(unifiedCid);
                if (guard->m_shouldBeConnected && guard->m_connected) {
                    guard->reconnect();
                }
            }
        }
        if (guard->m_localPublicKeyBase64 != b64) {
            guard->m_localPublicKeyBase64 = b64;
            emit guard->directKeysChanged();
        }
        if (!validKey && guard->m_shouldBeConnected && !guard->m_generatingUnifiedKey) {
            guard->generateAndSaveDirectKeysInternal(false, true);
        }
    });
    m_secrets->loadSecret(QString::fromLatin1(SecretStore::kKeySendspinRemotePub),
                          [guard](const QByteArray &rpub, bool found, const QString &) {
        if (!guard) {
            return;
        }
        const bool paired = found && rpub.size() == NoiseSession::kKeySize;
        if (guard->m_hasDirectPairing != paired) {
            guard->m_hasDirectPairing = paired;
            emit guard->directKeysChanged();
        }
    });
}

void SendspinPlayer::setLocalVolume(int volumePercent)
{
    const int clamped = qBound(0, volumePercent, 100);
    const bool changed = (m_volume != clamped);
    applyVolumeToOutput(clamped, true);
    if (changed) {
        emit volumeChanged();
    }
    // Avoid waking WiFi/radio on hardware volume presses from other apps while Spinfish is idle in background.
    if (!m_appActive && !m_streamActive && !m_playing) {
        if (changed) {
            m_pendingVolumeSync = true;
        }
        return;
    }
    m_pendingVolumeSync = false;
    if (m_connected && m_initialStateSent) {
        sendClientState();
    }
    if (m_enabled) {
        emit localVolumeSyncRequested(m_volume);
    }
}

void SendspinPlayer::sendControllerCommand(const QString &command)
{
    if (!m_connected || command.isEmpty()) {
        return;
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("command"), command);
    QJsonObject msg;
    msg.insert(QStringLiteral("type"), QStringLiteral("client/command"));
    msg.insert(QStringLiteral("payload"), QJsonObject{{QStringLiteral("controller"), payload}});
    sendJson(msg);
}

bool SendspinPlayer::generateAndSaveDirectKeys()
{
    return generateAndSaveDirectKeysInternal(true, false);
}

bool SendspinPlayer::generateAndSaveDirectKeysInternal(bool emitUiFeedback, bool reconnectAfterSave)
{
    QByteArray priv;
    QByteArray pub;
    if (!NoiseSession::generateStaticKeyPair(priv, pub)) {
        if (emitUiFeedback) {
            emit directKeysSaved(false, tr("Failed to generate X25519 keypair"));
        }
        return false;
    }

    QByteArray psk(NoiseSession::kKeySize, '\0');
    if (RAND_bytes(reinterpret_cast<unsigned char *>(psk.data()), psk.size()) != 1) {
        cleanseByteArray(priv);
        cleanseByteArray(psk);
        if (emitUiFeedback) {
            emit directKeysSaved(false, tr("Failed to generate random pre-shared key"));
        }
        return false;
    }

    if (!m_secrets) {
        cleanseByteArray(priv);
        cleanseByteArray(psk);
        if (emitUiFeedback) {
            emit directKeysSaved(false, tr("Sailfish Secrets store is unavailable"));
        }
        return false;
    }

    m_generatingUnifiedKey = true;
    auto privHold = std::make_shared<QByteArray>(priv);
    auto pskHold = std::make_shared<QByteArray>(psk);
    cleanseByteArray(priv);
    cleanseByteArray(psk);

    QPointer<SendspinPlayer> guard(this);
    m_secrets->storeSecret(QString::fromLatin1(SecretStore::kKeySendspinPriv), *privHold,
                           [guard, privHold, pub, pskHold, emitUiFeedback, reconnectAfterSave](bool ok1, const QString &err1) {
        cleanseByteArray(*privHold);
        if (!guard) {
            cleanseByteArray(*pskHold);
            return;
        }
        if (!ok1) {
            cleanseByteArray(*pskHold);
            guard->m_generatingUnifiedKey = false;
            if (emitUiFeedback) {
                emit guard->errorOccurred(err1);
                emit guard->directKeysSaved(false, err1);
            } else if (reconnectAfterSave && guard->m_shouldBeConnected) {
                guard->reconnect();
            }
            return;
        }
        guard->m_secrets->storeSecret(QString::fromLatin1(SecretStore::kKeySendspinPub), pub,
                                      [guard, pub, pskHold, emitUiFeedback, reconnectAfterSave](bool ok2, const QString &err2) {
            if (!guard) {
                cleanseByteArray(*pskHold);
                return;
            }
            if (!ok2) {
                cleanseByteArray(*pskHold);
                guard->m_generatingUnifiedKey = false;
                if (emitUiFeedback) {
                    emit guard->errorOccurred(err2);
                    emit guard->directKeysSaved(false, err2);
                } else if (reconnectAfterSave && guard->m_shouldBeConnected) {
                    guard->reconnect();
                }
                return;
            }
            guard->m_secrets->storeSecret(QString::fromLatin1(SecretStore::kKeySendspinPsk), *pskHold,
                                          [guard, pub, pskHold, emitUiFeedback, reconnectAfterSave](bool ok3, const QString &err3) {
                cleanseByteArray(*pskHold);
                if (!guard) {
                    return;
                }
                guard->m_generatingUnifiedKey = false;
                if (!ok3) {
                    if (emitUiFeedback) {
                        emit guard->errorOccurred(err3);
                        emit guard->directKeysSaved(false, err3);
                    } else if (reconnectAfterSave && guard->m_shouldBeConnected) {
                        guard->reconnect();
                    }
                    return;
                }
                const QString unifiedCid = clientIdFromPublicKey(pub);
                const bool cidChanged = guard->m_settings && !unifiedCid.isEmpty()
                                        && guard->m_settings->clientId() != unifiedCid;
                if (cidChanged) {
                    guard->m_settings->setClientId(unifiedCid);
                }
                guard->m_localPublicKeyBase64 = QString::fromLatin1(pub.toBase64());
                emit guard->directKeysChanged();
                if (emitUiFeedback) {
                    emit guard->directKeysSaved(true, QString());
                }
                if ((reconnectAfterSave || cidChanged) && guard->m_shouldBeConnected) {
                    guard->reconnect();
                }
            });
        });
    });
    return true;
}

bool SendspinPlayer::importDirectPeerPairing(const QString &remotePubBase64,
                                             const QString &pskBase64)
{
    const QByteArray rpub = QByteArray::fromBase64(remotePubBase64.trimmed().toLatin1());
    if (rpub.size() != NoiseSession::kKeySize) {
        emit errorOccurred(tr("Invalid remote public key (expected 32-byte base64 key)."));
        return false;
    }

    QByteArray psk;
    if (!pskBase64.trimmed().isEmpty()) {
        psk = QByteArray::fromBase64(pskBase64.trimmed().toLatin1());
        if (psk.size() != NoiseSession::kKeySize) {
            cleanseByteArray(psk);
            emit errorOccurred(tr("Invalid pre-shared key (expected 32-byte base64 key)."));
            return false;
        }
    }

    if (!m_secrets) {
        cleanseByteArray(psk);
        emit errorOccurred(tr("Sailfish Secrets store is unavailable"));
        return false;
    }

    auto pskHold = std::make_shared<QByteArray>(psk);
    cleanseByteArray(psk);

    QPointer<SendspinPlayer> guard(this);
    m_secrets->storeSecret(QString::fromLatin1(SecretStore::kKeySendspinRemotePub), rpub,
                           [guard, pskHold](bool ok, const QString &err) {
        if (!guard) {
            cleanseByteArray(*pskHold);
            return;
        }
        if (!ok) {
            cleanseByteArray(*pskHold);
            emit guard->errorOccurred(err);
            emit guard->directKeysSaved(false, err);
            return;
        }
        if (pskHold->isEmpty()) {
            guard->m_hasDirectPairing = true;
            emit guard->directKeysChanged();
            emit guard->directKeysSaved(true, QString());
            return;
        }
        guard->m_secrets->storeSecret(QString::fromLatin1(SecretStore::kKeySendspinPsk), *pskHold,
                                      [guard, pskHold](bool ok2, const QString &err2) {
            cleanseByteArray(*pskHold);
            if (!guard) {
                return;
            }
            if (!ok2) {
                emit guard->errorOccurred(err2);
                emit guard->directKeysSaved(false, err2);
                return;
            }
            guard->m_hasDirectPairing = true;
            emit guard->directKeysChanged();
            emit guard->directKeysSaved(true, QString());
        });
    });
    return true;
}

bool SendspinPlayer::parseAudioBinaryFrame(const QByteArray &frame,
                                           qint64 &serverTimestampUsOut,
                                           quint32 &sendAheadUsOut,
                                           QByteArray &payloadOut,
                                           int headerSizeHint)
{
    if (frame.isEmpty()) {
        return false;
    }
    const quint8 msgType = static_cast<quint8>(frame.at(0));
    if (msgType != kSendspinMsgPlayerAudio) {
        return false;
    }
    if (headerSizeHint == 9) {
        if (frame.size() < 9) {
            return false;
        }
        serverTimestampUsOut = qFromBigEndian<qint64>(reinterpret_cast<const uchar *>(frame.constData() + 1));
        sendAheadUsOut = 0;
        payloadOut = frame.mid(9);
        return true;
    }
    if (headerSizeHint == 13) {
        if (frame.size() < 13) {
            return false;
        }
        serverTimestampUsOut = qFromBigEndian<qint64>(reinterpret_cast<const uchar *>(frame.constData() + 1));
        sendAheadUsOut = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(frame.constData() + 9));
        payloadOut = frame.mid(13);
        return true;
    }
    if (frame.size() >= 13) {
        serverTimestampUsOut = qFromBigEndian<qint64>(reinterpret_cast<const uchar *>(frame.constData() + 1));
        sendAheadUsOut = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(frame.constData() + 9));
        payloadOut = frame.mid(13);
        return true;
    }
    if (frame.size() >= 9) {
        // Legacy 9-byte header fallback
        serverTimestampUsOut = qFromBigEndian<qint64>(reinterpret_cast<const uchar *>(frame.constData() + 1));
        sendAheadUsOut = 0;
        payloadOut = frame.mid(9);
        return true;
    }
    return false;
}

int SendspinPlayer::detectAudioHeaderBytes(const QByteArray &frame) const
{
    // Sendspin servers in the wild use either a 13-byte header (type + ts + send_ahead)
    // or a legacy 9-byte header (type + ts). Sniff codec sync markers once per stream
    // so we don't accidentally chew off 4 bytes of FLAC/Opus/PCM audio as "send_ahead".
    if (frame.size() < 9) {
        return 0;
    }
    if (frame.size() < 13) {
        return 9;
    }
    const quint32 candAhead = qFromBigEndian<quint32>(reinterpret_cast<const uchar *>(frame.constData() + 9));
    const bool plausibleAhead = (candAhead <= kMaxPlausibleSendAheadUs || candAhead == 0xFFFFFFFFU);

    if (m_activeCodec == QLatin1String("flac")) {
        const bool sync9 = isFlacSyncAtOffset(frame, 9);
        const bool sync13 = isFlacSyncAtOffset(frame, 13);
        if (sync9 && !sync13) {
            return 9;
        }
        if (sync13 && !sync9) {
            return 13;
        }
        if (sync9 && sync13) {
            return plausibleAhead ? 13 : 9;
        }
        return plausibleAhead ? 0 : 9;
    }

    if (m_activeCodec == QLatin1String("opus")) {
        const int nb9 = opus_packet_get_nb_frames(
            reinterpret_cast<const unsigned char *>(frame.constData() + 9), frame.size() - 9);
        const int nb13 = (frame.size() > 13)
                             ? opus_packet_get_nb_frames(
                                   reinterpret_cast<const unsigned char *>(frame.constData() + 13),
                                   frame.size() - 13)
                             : 0;
        if (!plausibleAhead && nb9 > 0) {
            return 9;
        }
        if (nb13 > 0) {
            return 13;
        }
        if (nb9 > 0) {
            return 9;
        }
        return 0;
    }

    // PCM: non-silent little-endian PCM samples at bytes 9..12 almost always exceed 60s when read as BE uint32.
    if (!plausibleAhead) {
        return 9;
    }
    if (candAhead > 0) {
        return 13;
    }
    return 0;
}

void SendspinPlayer::onTransportConnected()
{
    if (sender() && sender() != m_activeTransport) {
        return;
    }
    qCDebug(lcSpinfishSendspin) << "Sendspin transport connected:"
                                << (WebRtcUtils::isWebRtcUrl(m_maBaseUrl) ? "WebRTC" : buildSendspinUrl().toString());
    m_reconnectTimer.stop();
    resetReconnectBackoff();
    m_connected = true;
    m_serverHelloReceived = false;
    m_initialStateSent = false;
    m_pendingVolumeSync = false;
    m_initialStateFallbackTimer.stop();
    m_clockSync.reset();
    m_clockSamplesSent = 0;
    m_unansweredTimePings = 0;
    m_lastServerActivityUs = m_clockSync.nowLocalUs();
    m_lastClockTickUs = m_lastServerActivityUs;
    setStatusText(tr("Handshaking Sendspin..."));
    emit connectionStateChanged();

    sendClientHello();
    updateClockTimerCadence();
    sendClientTime();
}

void SendspinPlayer::onTransportDisconnected(const QString &reason)
{
    if (sender() && sender() != m_activeTransport) {
        return;
    }
    qCDebug(lcSpinfishSendspin) << "Sendspin transport disconnected:" << reason;
    m_clockTimer.stop();
    m_initialStateFallbackTimer.stop();
    m_pauseQuiesceTimer.stop();
    m_serverHelloReceived = false;
    m_initialStateSent = false;
    handleStreamEnd();
    m_connected = false;
    setPlaying(false);
    setStatusText(reason.isEmpty() ? tr("Disconnected") : reason);
    emit connectionStateChanged();

    if (m_shouldBeConnected && m_enabled && m_maBaseUrl.isValid() && m_isOnline) {
        scheduleReconnect();
    }
}

void SendspinPlayer::onTransportText(const QString &json)
{
    if (sender() && sender() != m_activeTransport) {
        return;
    }
    m_unansweredTimePings = 0;
    m_lastServerActivityUs = m_clockSync.nowLocalUs();
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject obj = doc.object();
    const QString type = obj.value(QStringLiteral("type")).toString();
    const QJsonObject payload = obj.value(QStringLiteral("payload")).toObject();

    if (type == QLatin1String("server/hello")) {
        m_serverHelloReceived = true;
        setStatusText(tr("Ready"));
        emit connectionStateChanged();
        emit playerRegistered();
        maybeSendInitialClientState();
        if (!m_initialStateSent) {
            m_initialStateFallbackTimer.start();
        }
    } else if (type == QLatin1String("server/time")) {
        handleServerTime(payload);
    } else if (type == QLatin1String("stream/start")) {
        handleStreamStart(payload);
    } else if (type == QLatin1String("stream/clear")) {
        handleStreamClear();
    } else if (type == QLatin1String("stream/end")) {
        handleStreamEnd();
    } else if (type == QLatin1String("server/command")) {
        handleServerCommand(payload);
    } else if (type == QLatin1String("server/state") || type == QLatin1String("group/update")) {
        handleServerState(payload);
    }
}

void SendspinPlayer::onTransportBinary(const QByteArray &data)
{
    if (sender() && sender() != m_activeTransport) {
        return;
    }
    m_unansweredTimePings = 0;
    m_lastServerActivityUs = m_clockSync.nowLocalUs();
    if (data.isEmpty()) {
        return;
    }
    const quint8 msgType = static_cast<quint8>(data.at(0));
    if (msgType == kSendspinMsgPlayerAudio) {
        if (m_streamActive) {
            if (!m_playing && m_pauseQuiesceTimer.isActive()) {
                m_pauseQuiesceTimer.start();
            }
            if (m_audioSink && m_audioSink->needsRecovery()) {
                m_audioSink->ensureActive();
            }
        }
        if (m_detectedAudioHeaderBytes == 0) {
            m_detectedAudioHeaderBytes = detectAudioHeaderBytes(data);
        }
        const int headerHint = (m_detectedAudioHeaderBytes != 0) ? m_detectedAudioHeaderBytes : 13;
        qint64 serverTsUs = 0;
        quint32 sendAheadUs = 0;
        QByteArray payload;
        if (!parseAudioBinaryFrame(data, serverTsUs, sendAheadUs, payload, headerHint)) {
            return;
        }
        const int queued = m_inFlightDecoderFrames.load(std::memory_order_acquire);
        if (queued >= kMaxDecoderQueueDepth) {
            // Backpressure guard: if the decoder thread ever falls > 64 frames behind,
            // drop excess frames rather than letting queued QMetaObject events eat RAM.
            ++m_droppedDecoderFrames;
            qCDebug(lcSpinfishSendspin) << "Dropped audio frame due to decoder queue backpressure:"
                                        << m_droppedDecoderFrames;
            return;
        }
        m_inFlightDecoderFrames.fetch_add(1, std::memory_order_acq_rel);
        const qint64 delayUs = m_totalPlayoutDelayUs.load(std::memory_order_relaxed);
        QMetaObject::invokeMethod(m_decoderWorker,
                                  "decodeAndPush",
                                  Qt::QueuedConnection,
                                  Q_ARG(QByteArray, payload),
                                  Q_ARG(qint64, serverTsUs),
                                  Q_ARG(qint64, delayUs));
        return;
    }

    if (msgType >= kSendspinMsgArtworkMin && msgType <= kSendspinMsgArtworkMax && data.size() > 9) {
        const int channel = static_cast<int>(msgType - kSendspinMsgArtworkMin);
        emit artworkFrameReceived(data.mid(9), channel);
    }
}

void SendspinPlayer::onTransportError(const QString &error)
{
    if (sender() && sender() != m_activeTransport) {
        return;
    }
    setStatusText(error);
    emit errorOccurred(error);
}

void SendspinPlayer::onOnlineStateChanged(bool isOnline)
{
    m_isOnline = isOnline;
    if (!isOnline) {
        m_reconnectTimer.stop();
        return;
    }
    resetReconnectBackoff();
    if (!m_connected) {
        m_clockSync.reset();
    }
    if (m_shouldBeConnected && m_enabled && !m_connected && m_maBaseUrl.isValid()) {
        reconnect();
    } else if (m_connected) {
        m_clockSamplesSent = 0;
        m_lastClockTickUs = m_clockSync.nowLocalUs();
        updateClockTimerCadence();
        sendClientTime();
    }
}

void SendspinPlayer::setAppActive(bool active)
{
    if (m_appActive == active) {
        return;
    }
    m_appActive = active;
    if (m_appActive) {
        if (m_pendingVolumeSync) {
            m_pendingVolumeSync = false;
            if (m_connected && m_initialStateSent) {
                sendClientState();
            }
            if (m_enabled) {
                emit localVolumeSyncRequested(m_volume);
            }
        }
        onAppActivated();
        if (m_connected) {
            emit telemetryChanged();
        }
    } else {
        updateClockTimerCadence();
    }
}

void SendspinPlayer::onAppActivated()
{
    if (!m_enabled || !m_shouldBeConnected || !m_maBaseUrl.isValid()) {
        return;
    }
    resetReconnectBackoff();
    if (!m_connected) {
        if (!m_activeTransport || m_activeTransport->state() == ISendspinTransport::State::Disconnected) {
            reconnect();
        }
        return;
    }
    m_clockSamplesSent = 0;
    m_lastClockTickUs = m_clockSync.nowLocalUs();
    updateClockTimerCadence();
    sendClientTime();
    if (m_streamActive && m_playing && m_audioSink && m_audioSink->needsRecovery()) {
        m_audioSink->ensureActive();
    }
}

void SendspinPlayer::onClockTimer()
{
    const qint64 nowUs = m_clockSync.nowLocalUs();
    if (m_lastClockTickUs > 0 && (nowUs - m_lastClockTickUs) > 60000000LL) {
        // Woke after long CPU sleep/stall: re-run fast clock sync burst.
        m_clockSamplesSent = 0;
    }
    m_lastClockTickUs = nowUs;

    ++m_unansweredTimePings;
    if (m_unansweredTimePings >= 3
        && m_lastServerActivityUs > 0
        && (nowUs - m_lastServerActivityUs) >= 15000000LL) {
        // Connection has gone silent / half-open; force a clean reconnect.
        qCDebug(lcSpinfishSendspin) << "Sendspin connection silent/half-open ("
                                    << m_unansweredTimePings << "pings); reconnecting";
        m_unansweredTimePings = 0;
        reconnect();
        return;
    }

    sendClientTime();
    ++m_clockSamplesSent;
    updateClockTimerCadence();
}

void SendspinPlayer::onPauseQuiesceTimeout()
{
    if (!m_streamActive || m_playing || !m_audioSink) {
        return;
    }
    if (m_jitterBuffer.availableBytes() > 0) {
        m_pauseQuiesceTimer.start();
        return;
    }
    m_audioSink->quiesceForPause();
}

void SendspinPlayer::onSystemAudioInterrupted()
{
    if (m_playing) {
        sendControllerCommand(QStringLiteral("pause"));
        setPlaying(false);
        emit interruptedBySystem();
    }
}

void SendspinPlayer::onSystemVolumeAvailableChanged()
{
    const bool avail = m_systemVolume && m_systemVolume->isAvailable();
    if (m_audioSink) {
        m_audioSink->setSoftwareVolumeBypass(avail);
    }
    if (avail) {
        const int sysVol = m_systemVolume->volumePercent();
        if (m_volume != sysVol) {
            m_volume = sysVol;
            emit volumeChanged();
        }
        if (m_connected && m_initialStateSent) {
            sendClientState();
        }
    }
    emit systemVolumeSyncedChanged();
}

void SendspinPlayer::onSystemVolumeChanged(int percent)
{
    const int clamped = qBound(0, percent, 100);
    bool changed = (m_volume != clamped);
    m_volume = clamped;
    if (m_muted && clamped > 0) {
        m_muted = false;
        if (m_audioSink) {
            m_audioSink->setMuted(false);
        }
        changed = true;
    }
    if (changed) {
        emit volumeChanged();
    }
    // Avoid waking WiFi/radio on hardware volume presses from other apps while Spinfish is idle in background.
    if (!m_appActive && !m_streamActive && !m_playing) {
        if (changed) {
            m_pendingVolumeSync = true;
        }
        return;
    }
    m_pendingVolumeSync = false;
    if (m_connected && m_initialStateSent) {
        sendClientState();
    }
    if (m_enabled) {
        emit localVolumeSyncRequested(m_volume);
    }
}

void SendspinPlayer::onInitialStateFallbackTimeout()
{
    if (m_connected && m_serverHelloReceived && !m_initialStateSent) {
        m_initialStateSent = true;
        sendClientState();
    }
}

void SendspinPlayer::maybeSendInitialClientState()
{
    if (!m_connected || !m_serverHelloReceived || m_initialStateSent) {
        return;
    }
    if (m_clockSync.isSynchronized()) {
        m_initialStateFallbackTimer.stop();
        m_initialStateSent = true;
        sendClientState();
    }
}

void SendspinPlayer::applyVolumeToOutput(int volumePercent, bool updateSystem)
{
    const int clamped = qBound(0, volumePercent, 100);
    m_volume = clamped;
    if (m_systemVolume && m_systemVolume->isAvailable()) {
        if (updateSystem) {
            m_systemVolume->setVolumePercent(clamped);
        }
        if (m_audioSink) {
            m_audioSink->setSoftwareVolumeBypass(true);
        }
    } else if (m_audioSink) {
        m_audioSink->setVolume(static_cast<double>(clamped) / 100.0);
    }
}

void SendspinPlayer::sendJson(const QJsonObject &obj)
{
    if (!m_connected) {
        return;
    }
    if (m_activeTransport) {
        m_activeTransport->sendText(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    }
}

void SendspinPlayer::sendClientHello()
{
    const QString clientId = m_settings ? m_settings->clientId() : QStringLiteral("sailfish-sendspin");
    const QString clientName = m_settings ? m_settings->clientName() : QStringLiteral("Sailfish OS");
    const QString prefCodec = m_settings ? m_settings->preferredCodec() : QStringLiteral("auto");
    const bool allow24 = m_settings ? m_settings->allow24BitAudio() : false;
    const int bufMs = m_settings ? m_settings->bufferMs() : 250;

    auto makeFmt = [](const QString &codec, int sr, int ch, int bits) {
        QJsonObject f;
        f.insert(QStringLiteral("codec"), codec);
        f.insert(QStringLiteral("sample_rate"), sr);
        f.insert(QStringLiteral("channels"), ch);
        f.insert(QStringLiteral("bit_depth"), bits);
        return f;
    };

    QJsonArray formats;
    if (prefCodec == QLatin1String("flac")) {
        if (allow24) {
            formats.append(makeFmt(QStringLiteral("flac"), 48000, 2, 24));
            formats.append(makeFmt(QStringLiteral("flac"), 44100, 2, 24));
        }
        formats.append(makeFmt(QStringLiteral("flac"), 48000, 2, 16));
        formats.append(makeFmt(QStringLiteral("flac"), 44100, 2, 16));
    } else if (prefCodec == QLatin1String("opus")) {
        formats.append(makeFmt(QStringLiteral("opus"), 48000, 2, 16));
    } else if (prefCodec == QLatin1String("pcm")) {
        if (allow24) {
            formats.append(makeFmt(QStringLiteral("pcm"), 48000, 2, 24));
        }
        formats.append(makeFmt(QStringLiteral("pcm"), 48000, 2, 16));
        formats.append(makeFmt(QStringLiteral("pcm"), 44100, 2, 16));
    } else {
        // Auto: FLAC -> Opus -> PCM
        if (allow24) {
            formats.append(makeFmt(QStringLiteral("flac"), 48000, 2, 24));
            formats.append(makeFmt(QStringLiteral("flac"), 44100, 2, 24));
        }
        formats.append(makeFmt(QStringLiteral("flac"), 48000, 2, 16));
        formats.append(makeFmt(QStringLiteral("flac"), 44100, 2, 16));
        formats.append(makeFmt(QStringLiteral("opus"), 48000, 2, 16));
        formats.append(makeFmt(QStringLiteral("pcm"), 48000, 2, 16));
        formats.append(makeFmt(QStringLiteral("pcm"), 44100, 2, 16));
    }

    QJsonObject playerSupport;
    playerSupport.insert(QStringLiteral("supported_formats"), formats);
    playerSupport.insert(QStringLiteral("buffer_capacity"), qMax(bufMs * 1024, 524288));
    playerSupport.insert(QStringLiteral("supported_commands"), QJsonArray{
        QStringLiteral("volume"), QStringLiteral("mute")
    });

    QJsonObject deviceInfo;
    deviceInfo.insert(QStringLiteral("product_name"), QSysInfo::prettyProductName());
    deviceInfo.insert(QStringLiteral("manufacturer"), QSysInfo::productType());
    deviceInfo.insert(QStringLiteral("software_version"), QStringLiteral(APP_VERSION));

    QJsonObject payload;
    payload.insert(QStringLiteral("client_id"), clientId);
    payload.insert(QStringLiteral("name"), clientName);
    payload.insert(QStringLiteral("version"), 1);
    payload.insert(QStringLiteral("device_info"), deviceInfo);
    payload.insert(QStringLiteral("supported_roles"), QJsonArray{
        QStringLiteral("player@v1"),
        QStringLiteral("controller@v1"),
        QStringLiteral("metadata@v1"),
        QStringLiteral("artwork@v1")
    });
    payload.insert(QStringLiteral("player@v1_support"), playerSupport);

    QJsonObject msg;
    msg.insert(QStringLiteral("type"), QStringLiteral("client/hello"));
    msg.insert(QStringLiteral("payload"), payload);
    sendJson(msg);
}

void SendspinPlayer::sendClientTime()
{
    QJsonObject payload;
    payload.insert(QStringLiteral("client_transmitted"), static_cast<qint64>(m_clockSync.nowLocalUs()));
    QJsonObject msg;
    msg.insert(QStringLiteral("type"), QStringLiteral("client/time"));
    msg.insert(QStringLiteral("payload"), payload);
    sendJson(msg);
}

void SendspinPlayer::sendClientState()
{
    QJsonObject playerObj;
    playerObj.insert(QStringLiteral("state"), QStringLiteral("synchronized"));
    playerObj.insert(QStringLiteral("volume"), m_volume);
    playerObj.insert(QStringLiteral("muted"), m_muted);

    QJsonObject payload;
    payload.insert(QStringLiteral("player"), playerObj);

    QJsonObject msg;
    msg.insert(QStringLiteral("type"), QStringLiteral("client/state"));
    msg.insert(QStringLiteral("payload"), payload);
    sendJson(msg);
}

void SendspinPlayer::handleStreamStart(const QJsonObject &payload)
{
    const QJsonObject playerStream = payload.contains(QStringLiteral("player"))
                                         ? payload.value(QStringLiteral("player")).toObject()
                                         : payload;
    const QString codec = playerStream.value(QStringLiteral("codec")).toString(QStringLiteral("pcm")).trimmed().toLower();
    const int sampleRate = playerStream.value(QStringLiteral("sample_rate")).toInt(48000);
    const int channels = playerStream.value(QStringLiteral("channels")).toInt(2);
    const int bitDepth = playerStream.value(QStringLiteral("bit_depth")).toInt(16);

    if (codec != QLatin1String("flac") && codec != QLatin1String("opus") && codec != QLatin1String("pcm")) {
        emit errorOccurred(tr("Unsupported Sendspin stream codec: %1").arg(codec));
        return;
    }
    if (sampleRate < AudioDecoder::kMinSampleRate || sampleRate > AudioDecoder::kMaxSampleRate) {
        emit errorOccurred(tr("Unsupported Sendspin sample rate: %1").arg(sampleRate));
        return;
    }
    if (channels < AudioDecoder::kMinChannels || channels > AudioDecoder::kMaxChannels) {
        emit errorOccurred(tr("Unsupported Sendspin channel count: %1").arg(channels));
        return;
    }
    if (bitDepth != 16 && bitDepth != 24 && bitDepth != 32) {
        emit errorOccurred(tr("Unsupported Sendspin bit depth: %1").arg(bitDepth));
        return;
    }

    const QByteArray codecHeader = QByteArray::fromBase64(
        playerStream.value(QStringLiteral("codec_header")).toString().toLatin1());

    int outputBits = 16;
    if (m_audioSink) {
        outputBits = m_audioSink->negotiateOutputBitsForStream(sampleRate, channels, bitDepth);
    } else {
        outputBits = AudioOutputSink::negotiateOutputBits(sampleRate, channels, bitDepth);
    }
    const int bufMs = m_settings ? m_settings->bufferMs() : 250;
    m_totalPlayoutDelayUs.store(static_cast<qint64>(bufMs + m_btSyncOffsetMs) * 1000LL,
                                std::memory_order_relaxed);
    m_activeCodec = codec;
    m_detectedAudioHeaderBytes = 0;

    QMetaObject::invokeMethod(m_decoderWorker,
                              "configureStream",
                              Qt::QueuedConnection,
                              Q_ARG(QString, codec),
                              Q_ARG(int, sampleRate),
                              Q_ARG(int, channels),
                              Q_ARG(int, bitDepth),
                              Q_ARG(QByteArray, codecHeader),
                              Q_ARG(int, outputBits));

    if (m_audioSink) {
        m_audioSink->startStream(sampleRate, channels, outputBits, bufMs);
    }

    m_pauseQuiesceTimer.stop();
    m_streamActive = true;
    setPlaying(true);
    m_activeCodecBadge = tr("%1 %2 / %3-bit")
                             .arg(codec.toUpper(), formatSampleRateKhz(sampleRate))
                             .arg(bitDepth);
    qCDebug(lcSpinfishSendspin) << "Sendspin stream/start:" << m_activeCodecBadge
                                << "ch=" << channels << "outBits=" << outputBits
                                << "bufMs=" << bufMs << "btOffsetMs=" << m_btSyncOffsetMs;
    emit streamInfoChanged();

    if (m_pendingVolumeSync) {
        m_pendingVolumeSync = false;
        if (m_connected && m_initialStateSent) {
            sendClientState();
        }
        if (m_enabled) {
            emit localVolumeSyncRequested(m_volume);
        }
    }

    if (m_connected) {
        const qint64 nowUs = m_clockSync.nowLocalUs();
        if (m_lastClockTickUs == 0 || (nowUs - m_lastClockTickUs) > 2000000LL) {
            m_clockSamplesSent = 0;
            m_lastClockTickUs = nowUs;
            sendClientTime();
        }
        updateClockTimerCadence();
    }
}

void SendspinPlayer::handleStreamClear()
{
    qCDebug(lcSpinfishSendspin) << "Sendspin stream/clear";
    QMetaObject::invokeMethod(m_decoderWorker, "flushStream", Qt::QueuedConnection);
}

void SendspinPlayer::handleStreamEnd()
{
    m_pauseQuiesceTimer.stop();
    if (!m_streamActive) {
        return;
    }
    qCDebug(lcSpinfishSendspin) << "Sendspin stream/end";
    m_streamActive = false;
    m_activeCodec.clear();
    m_detectedAudioHeaderBytes = 0;
    setPlaying(false);
    m_activeCodecBadge.clear();
    emit streamInfoChanged();
    QMetaObject::invokeMethod(m_decoderWorker, "stopStream", Qt::QueuedConnection);
    if (m_audioSink) {
        m_audioSink->stopStream();
    }
    updateClockTimerCadence();
}

void SendspinPlayer::handleServerCommand(const QJsonObject &payload)
{
    const QJsonObject playerCmd = payload.value(QStringLiteral("player")).toObject();
    const QString cmd = playerCmd.value(QStringLiteral("command")).toString();
    bool changed = false;

    if (cmd == QLatin1String("volume")) {
        const QString volKey = playerCmd.contains(QStringLiteral("volume"))
                                   ? QStringLiteral("volume")
                                   : (playerCmd.contains(QStringLiteral("value")) ? QStringLiteral("value") : QString());
        if (!volKey.isEmpty()) {
            const int nextVol = qBound(0, playerCmd.value(volKey).toInt(m_volume), 100);
            if (nextVol != m_volume) {
                applyVolumeToOutput(nextVol, true);
                changed = true;
            }
        }
    } else if (cmd == QLatin1String("mute")) {
        const QString muteKey = playerCmd.contains(QStringLiteral("muted"))
                                    ? QStringLiteral("muted")
                                    : (playerCmd.contains(QStringLiteral("mute")) ? QStringLiteral("mute") : QString());
        if (!muteKey.isEmpty()) {
            m_muted = playerCmd.value(muteKey).toBool(m_muted);
            if (m_audioSink) {
                m_audioSink->setMuted(m_muted);
            }
            changed = true;
        }
    }

    if (changed) {
        emit volumeChanged();
        if (m_connected) {
            m_initialStateSent = true;
            sendClientState();
        }
    }
}

void SendspinPlayer::handleServerState(const QJsonObject &payload)
{
    const QString playbackState = payload.value(QStringLiteral("playback_state")).toString();
    if (!playbackState.isEmpty()) {
        const bool nowPlaying = (playbackState == QLatin1String("playing") && m_streamActive);
        setPlaying(nowPlaying);
        if (nowPlaying && m_audioSink && m_audioSink->needsRecovery()) {
            m_audioSink->ensureActive();
        }
    }
}

void SendspinPlayer::handleServerTime(const QJsonObject &payload)
{
    const int64_t t4 = m_clockSync.nowLocalUs();
    const int64_t t1 = parseServerMicros(payload.value(QStringLiteral("client_transmitted")));
    const int64_t t2 = parseServerMicros(payload.value(QStringLiteral("server_received")));
    const int64_t t3 = parseServerMicros(payload.value(QStringLiteral("server_transmitted")));
    if (t1 > 0 && t2 > 0 && t3 > 0) {
        m_clockSync.addSample(t1, t2, t3, t4);
        maybeSendInitialClientState();
        if (m_appActive) {
            emit telemetryChanged();
        }
    }
}

void SendspinPlayer::updateClockTimerCadence()
{
    if (!m_connected) {
        m_clockTimer.stop();
        return;
    }
    if (m_clockSamplesSent < kFastClockBurstSamples) {
        if (!m_clockTimer.isActive() || m_clockTimer.interval() != kFastClockIntervalMs) {
            m_clockTimer.start(kFastClockIntervalMs);
        }
        return;
    }
    if (m_streamActive) {
        if (!m_clockTimer.isActive() || m_clockTimer.interval() != kStreamingClockIntervalMs) {
            m_clockTimer.start(kStreamingClockIntervalMs);
        }
        return;
    }
    if (m_appActive) {
        if (!m_clockTimer.isActive() || m_clockTimer.interval() != kIdleForegroundClockIntervalMs) {
            m_clockTimer.start(kIdleForegroundClockIntervalMs);
        }
        return;
    }
    // Idle and in background: stop periodic wakeups so CPU & WiFi/modem enter deep sleep.
    m_clockTimer.stop();
}

void SendspinPlayer::scheduleReconnect()
{
    if (m_reconnectTimer.isActive() || !m_isOnline) {
        return;
    }
    ++m_reconnectCount;
    qCDebug(lcSpinfishSendspin) << "Scheduling Sendspin reconnect #" << m_reconnectCount
                                << "in" << m_reconnectBackoffMs << "ms";
    m_reconnectTimer.start(m_reconnectBackoffMs);
    m_reconnectBackoffMs = qMin(m_reconnectBackoffMs * 2, kMaxReconnectBackoffMs);
}

void SendspinPlayer::resetReconnectBackoff()
{
    m_reconnectBackoffMs = kInitialReconnectBackoffMs;
}

void SendspinPlayer::setStatusText(const QString &text)
{
    if (m_statusText == text) {
        return;
    }
    m_statusText = text;
    emit connectionStateChanged();
}

void SendspinPlayer::setPlaying(bool playing)
{
    if (playing) {
        m_pauseQuiesceTimer.stop();
    } else if (m_streamActive) {
        m_pauseQuiesceTimer.start();
    }
    if (m_playing == playing) {
        return;
    }
    m_playing = playing;
    emit playbackStateChanged();
}

QString SendspinPlayer::clientIdFromPublicKey(const QByteArray &pubKey)
{
    if (pubKey.size() != NoiseSession::kKeySize) {
        return QString();
    }
    QByteArray b64 = pubKey.toBase64();
    b64.replace('+', '-');
    b64.replace('/', '_');
    while (b64.endsWith('=')) {
        b64.chop(1);
    }
    return QString::fromLatin1(b64);
}

bool SendspinPlayer::effectiveDirectMode() const
{
    if (!m_settings || m_settings->sendspinMode() != QLatin1String("direct")) {
        return false;
    }
    if (!m_maBaseUrl.isValid()) {
        return false;
    }
    const QString scheme = m_maBaseUrl.scheme().toLower();
    // Direct Noise_KKpsk2 (:8927) uses unencrypted ws:// on LAN; external https://
    // reverse-proxy connections must route through wss://<host>/sendspin instead.
    return scheme == QLatin1String("http") || scheme == QLatin1String("ws");
}

QUrl SendspinPlayer::buildSendspinUrl() const
{
    if (!m_maBaseUrl.isValid() || m_maBaseUrl.host().isEmpty()) {
        return QUrl();
    }
    const bool directMode = effectiveDirectMode();
    QUrl url = m_maBaseUrl;
    if (directMode) {
        url.setScheme(QStringLiteral("ws"));
        url.setPort(8927);
        url.setPath(QStringLiteral("/sendspin"));
    } else {
        const QString scheme = url.scheme().toLower();
        url.setScheme((scheme == QLatin1String("https") || scheme == QLatin1String("wss"))
                          ? QStringLiteral("wss")
                          : QStringLiteral("ws"));
        QString path = url.path();
        while (path.endsWith(QLatin1Char('/'))) {
            path.chop(1);
        }
        if (!path.endsWith(QLatin1String("/sendspin"))) {
            path.append(QStringLiteral("/sendspin"));
        }
        url.setPath(path);
    }
    return url;
}

} // namespace ma
