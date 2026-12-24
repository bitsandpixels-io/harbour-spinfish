#include "sendspin/AudioDecoder.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#include "dr_flac.h"

#include <QCoreApplication>
#include <QtEndian>
#include <opus.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace ma {

namespace {
constexpr int kMaxOpusFrameSamples = 5760; // 120 ms @ 48 kHz
constexpr size_t kFlacReadFrames = 4096;
constexpr int kMaxFlacPendingBytes = 512 * 1024;

bool isValidBitDepth(int bits)
{
    return bits == 16 || bits == 24 || bits == 32;
}

bool isFlacSyncAt(const QByteArray &buf, int offset)
{
    if (offset < 0 || offset + 2 > buf.size()) {
        return false;
    }
    const auto b0 = static_cast<unsigned char>(buf.at(offset));
    const auto b1 = static_cast<unsigned char>(buf.at(offset + 1));
    return b0 == 0xFF && (b1 & 0xFC) == 0xF8;
}
} // namespace

AudioDecoder::AudioDecoder() = default;

AudioDecoder::~AudioDecoder()
{
    reset();
}

void AudioDecoder::reset()
{
    if (m_opus) {
        opus_decoder_destroy(m_opus);
        m_opus = nullptr;
    }
    m_flacHeader.clear();
    m_flacPending.clear();
    m_flacCombinedScratch.clear();
    m_chunkScratch.clear();
    m_s32Scratch.clear();
    m_s16Scratch.clear();
    m_codec = Codec::None;
}

QByteArray AudioDecoder::buildFlacStreamInfoHeader(int sampleRate, int channels, int bitDepth)
{
    // 4-byte "fLaC" + 4-byte metadata block header (last=1, type=0 STREAMINFO, len=34) + 34-byte STREAMINFO
    QByteArray hdr(42, '\0');
    hdr[0] = 'f';
    hdr[1] = 'L';
    hdr[2] = 'a';
    hdr[3] = 'C';
    hdr[4] = static_cast<char>(0x80); // isLast=1, type=0 (STREAMINFO)
    hdr[5] = 0;
    hdr[6] = 0;
    hdr[7] = 34;

    // minBlockSize = 16, maxBlockSize = 65535
    hdr[8] = 0x00;
    hdr[9] = 0x10;
    hdr[10] = static_cast<char>(0xFF);
    hdr[11] = static_cast<char>(0xFF);

    // bytes 18..25: sampleRate (20b) | channels-1 (3b) | bps-1 (5b) | totalSamples (36b)
    const uint32_t sr = static_cast<uint32_t>(std::max(kMinSampleRate, std::min(kMaxSampleRate, sampleRate))) & 0xFFFFFU;
    const uint32_t chMinus1 = static_cast<uint32_t>(std::max(kMinChannels, std::min(kMaxChannels, channels)) - 1) & 0x7U;
    const uint32_t bpsMinus1 = static_cast<uint32_t>(std::max(4, std::min(32, bitDepth)) - 1) & 0x1FU;

    hdr[18] = static_cast<char>((sr >> 12) & 0xFF);
    hdr[19] = static_cast<char>((sr >> 4) & 0xFF);
    hdr[20] = static_cast<char>(((sr & 0x0F) << 4) | (chMinus1 << 1) | ((bpsMinus1 >> 4) & 0x01));
    hdr[21] = static_cast<char>((bpsMinus1 & 0x0F) << 4);
    return hdr;
}

bool AudioDecoder::configure(const QString &codecName,
                             int sampleRate,
                             int channels,
                             int inputBitDepth,
                             const QByteArray &codecHeader,
                             int targetOutputBits,
                             QString *errorOut)
{
    reset();

    if (sampleRate < kMinSampleRate || sampleRate > kMaxSampleRate) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Unsupported sample rate: %1").arg(sampleRate);
        }
        return false;
    }
    if (channels < kMinChannels || channels > kMaxChannels) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Unsupported channel count: %1").arg(channels);
        }
        return false;
    }
    if (!isValidBitDepth(inputBitDepth)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Unsupported input bit depth: %1").arg(inputBitDepth);
        }
        return false;
    }
    if (targetOutputBits != 16 && targetOutputBits != 32) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Unsupported output bit depth: %1").arg(targetOutputBits);
        }
        return false;
    }

    m_sampleRate = sampleRate;
    m_channels = channels;
    m_inputBitDepth = inputBitDepth;
    m_outputBitDepth = targetOutputBits;

    const QString lc = codecName.trimmed().toLower();
    if (lc == QLatin1String("flac")) {
        m_codec = Codec::Flac;
        if (!codecHeader.isEmpty()) {
            if (codecHeader.startsWith("fLaC")) {
                m_flacHeader = codecHeader;
                if (m_flacHeader.size() == 42) {
                    // Single STREAMINFO metadata block: ensure isLast bit is set before audio frames.
                    m_flacHeader[4] = static_cast<char>(static_cast<unsigned char>(m_flacHeader.at(4)) | 0x80U);
                }
            } else if (codecHeader.size() == 34) {
                m_flacHeader = QByteArrayLiteral("fLaC\x80\x00\x00\x22") + codecHeader;
            } else {
                m_flacHeader = buildFlacStreamInfoHeader(m_sampleRate, m_channels, m_inputBitDepth);
            }
        } else {
            m_flacHeader = buildFlacStreamInfoHeader(m_sampleRate, m_channels, m_inputBitDepth);
        }
        return true;
    }

    if (lc == QLatin1String("opus")) {
        m_codec = Codec::Opus;
        int opusErr = OPUS_OK;
        m_opus = opus_decoder_create(m_sampleRate, m_channels, &opusErr);
        if (!m_opus || opusErr != OPUS_OK) {
            if (errorOut) {
                *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Failed to create Opus decoder (%1)").arg(opusErr);
            }
            reset();
            return false;
        }
        return true;
    }

    if (lc == QLatin1String("pcm")) {
        m_codec = Codec::Pcm;
        return true;
    }

    if (errorOut) {
        *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Unsupported Sendspin codec '%1'").arg(codecName);
    }
    return false;
}

bool AudioDecoder::decodeChunk(const QByteArray &payload,
                               QByteArray &pcmOut,
                               QString *errorOut)
{
    // resize(0) preserves allocated heap capacity across chunks (unlike clear() in Qt 5).
    pcmOut.resize(0);
    if (payload.isEmpty()) {
        return true;
    }

    switch (m_codec) {
    case Codec::Flac:
        return decodeFlacChunk(payload, pcmOut, errorOut);
    case Codec::Opus:
        return decodeOpusChunk(payload, pcmOut, errorOut);
    case Codec::Pcm:
        return decodePcmChunk(payload, pcmOut, errorOut);
    case Codec::None:
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Decoder not configured");
        }
        return false;
    }
    return false;
}

void AudioDecoder::flush()
{
    m_flacPending.clear();
}

bool AudioDecoder::decodeFlacChunk(const QByteArray &payload,
                                   QByteArray &pcmOut,
                                   QString *errorOut)
{
    QByteArray input;
    const QByteArray *activePayload = &payload;
    if (!m_flacPending.isEmpty()) {
        if (m_flacPending.size() + payload.size() > kMaxFlacPendingBytes) {
            m_flacPending.clear();
            if (errorOut) {
                *errorOut = QCoreApplication::translate("ma::AudioDecoder", "FLAC pending buffer overflow");
            }
            return false;
        }
        input = m_flacPending + payload;
        activePayload = &input;
    }

    // Sendspin splits FLAC into per-frame/chunk messages without repeating the "fLaC"
    // container header, so we stitch our saved STREAMINFO header in front of every
    // chunk and let dr_flac chew through it in memory. If a frame spans two chunks,
    // dr_flac returns null and we park the partial bytes in m_flacPending until next chunk.
    const char *srcPtr = activePayload->constData();
    size_t srcSize = static_cast<size_t>(activePayload->size());
    if (!activePayload->startsWith("fLaC")) {
        m_flacCombinedScratch.resize(0);
        m_flacCombinedScratch.reserve(m_flacHeader.size() + activePayload->size());
        m_flacCombinedScratch.append(m_flacHeader);
        m_flacCombinedScratch.append(*activePayload);
        srcPtr = m_flacCombinedScratch.constData();
        srcSize = static_cast<size_t>(m_flacCombinedScratch.size());
    }

    drflac *flac = drflac_open_memory(srcPtr, srcSize, nullptr);
    if (!flac) {
        if (activePayload->size() < kMaxFlacPendingBytes / 2) {
            m_flacPending = *activePayload;
            // Re-align to the next FLAC frame sync if residual garbage accumulated.
            if (m_flacPending.size() > 65536 && !isFlacSyncAt(m_flacPending, 0)) {
                int syncPos = -1;
                for (int i = 1; i + 1 < m_flacPending.size(); ++i) {
                    if (isFlacSyncAt(m_flacPending, i)) {
                        syncPos = i;
                        break;
                    }
                }
                if (syncPos > 0) {
                    m_flacPending = m_flacPending.mid(syncPos);
                }
            }
            return true;
        }
        m_flacPending.clear();
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "dr_flac failed to parse FLAC chunk");
        }
        return false;
    }

    const int ch = static_cast<int>(flac->channels);
    if (ch < kMinChannels || ch > kMaxChannels || ch != m_channels) {
        drflac_close(flac);
        m_flacPending.clear();
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "FLAC stream channel mismatch (%1 vs %2)")
                            .arg(ch)
                            .arg(m_channels);
        }
        return false;
    }

    const size_t neededSamples = kFlacReadFrames * static_cast<size_t>(ch);
    if (m_s32Scratch.size() < neededSamples) {
        m_s32Scratch.resize(neededSamples);
    }

    for (;;) {
        const drflac_uint64 readFrames = drflac_read_pcm_frames_s32(flac, kFlacReadFrames, m_s32Scratch.data());
        if (readFrames == 0) {
            break;
        }
        const size_t totalSamples = static_cast<size_t>(readFrames) * static_cast<size_t>(ch);
        if (!convertS32ToOutput(m_s32Scratch.data(), totalSamples, 32, m_outputBitDepth, m_chunkScratch)) {
            drflac_close(flac);
            m_flacPending.clear();
            pcmOut.resize(0);
            if (errorOut) {
                *errorOut = QCoreApplication::translate("ma::AudioDecoder", "FLAC output buffer overflow");
            }
            return false;
        }
        if (pcmOut.size() + m_chunkScratch.size() > kMaxDecodedChunkBytes) {
            drflac_close(flac);
            m_flacPending.clear();
            pcmOut.resize(0);
            if (errorOut) {
                *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Decoded FLAC chunk exceeds safety limit");
            }
            return false;
        }
        pcmOut.append(m_chunkScratch);
    }

    drflac_close(flac);
    if (pcmOut.isEmpty() && activePayload->size() < kMaxFlacPendingBytes / 2) {
        m_flacPending = *activePayload;
    } else {
        m_flacPending.clear();
    }
    return true;
}

bool AudioDecoder::decodeOpusChunk(const QByteArray &payload,
                                   QByteArray &pcmOut,
                                   QString *errorOut)
{
    if (!m_opus) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Opus decoder not initialized");
        }
        return false;
    }

    const size_t needed = static_cast<size_t>(kMaxOpusFrameSamples) * static_cast<size_t>(m_channels);
    if (m_s16Scratch.size() < needed) {
        m_s16Scratch.resize(needed);
    }
    const int frames = opus_decode(
        m_opus,
        reinterpret_cast<const unsigned char *>(payload.constData()),
        static_cast<opus_int32>(payload.size()),
        m_s16Scratch.data(),
        kMaxOpusFrameSamples,
        0);

    if (frames < 0) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Opus decode error: %1")
                            .arg(QString::fromLatin1(opus_strerror(frames)));
        }
        return false;
    }

    if (!convertS16ToOutput(m_s16Scratch.data(),
                            static_cast<size_t>(frames) * static_cast<size_t>(m_channels),
                            m_outputBitDepth,
                            pcmOut)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Opus output buffer overflow");
        }
        return false;
    }
    return true;
}

bool AudioDecoder::decodePcmChunk(const QByteArray &payload, QByteArray &pcmOut, QString *errorOut)
{
    if (m_inputBitDepth == 16) {
        const size_t sampleCount = static_cast<size_t>(payload.size()) / 2U;
        if (m_outputBitDepth == 16) {
            const int byteCount = static_cast<int>(sampleCount * 2U);
            pcmOut.resize(byteCount);
            if (byteCount > 0) {
                std::memcpy(pcmOut.data(), payload.constData(), static_cast<size_t>(byteCount));
            }
            return true;
        }
        if (m_s16Scratch.size() < sampleCount) {
            m_s16Scratch.resize(sampleCount);
        }
        const auto *src = reinterpret_cast<const uchar *>(payload.constData());
        for (size_t i = 0; i < sampleCount; ++i) {
            m_s16Scratch[i] = qFromLittleEndian<qint16>(src + i * 2U);
        }
        if (!convertS16ToOutput(m_s16Scratch.data(), sampleCount, m_outputBitDepth, pcmOut)) {
            if (errorOut) {
                *errorOut = QCoreApplication::translate("ma::AudioDecoder", "PCM output buffer overflow");
            }
            return false;
        }
        return true;
    }

    if (m_inputBitDepth == 24) {
        const size_t sampleCount = static_cast<size_t>(payload.size()) / 3U;
        if (m_s32Scratch.size() < sampleCount) {
            m_s32Scratch.resize(sampleCount);
        }
        const auto *src = reinterpret_cast<const uint8_t *>(payload.constData());
        for (size_t i = 0; i < sampleCount; ++i) {
            const uint32_t b0 = src[i * 3];
            const uint32_t b1 = src[i * 3 + 1];
            const uint32_t b2 = src[i * 3 + 2];
            const uint32_t u = (b2 << 24) | (b1 << 16) | (b0 << 8);
            m_s32Scratch[i] = static_cast<int32_t>(u);
        }
        if (!convertS32ToOutput(m_s32Scratch.data(), sampleCount, 32, m_outputBitDepth, pcmOut)) {
            if (errorOut) {
                *errorOut = QCoreApplication::translate("ma::AudioDecoder", "PCM output buffer overflow");
            }
            return false;
        }
        return true;
    }

    if (m_inputBitDepth == 32) {
        const size_t sampleCount = static_cast<size_t>(payload.size()) / 4U;
        if (m_s32Scratch.size() < sampleCount) {
            m_s32Scratch.resize(sampleCount);
        }
        const auto *src = reinterpret_cast<const uchar *>(payload.constData());
        for (size_t i = 0; i < sampleCount; ++i) {
            m_s32Scratch[i] = qFromLittleEndian<qint32>(src + i * 4U);
        }
        if (!convertS32ToOutput(m_s32Scratch.data(), sampleCount, 32, m_outputBitDepth, pcmOut)) {
            if (errorOut) {
                *errorOut = QCoreApplication::translate("ma::AudioDecoder", "PCM output buffer overflow");
            }
            return false;
        }
        return true;
    }

    if (errorOut) {
        *errorOut = QCoreApplication::translate("ma::AudioDecoder", "Unsupported PCM bit depth: %1").arg(m_inputBitDepth);
    }
    return false;
}

bool AudioDecoder::convertS32ToOutput(const int32_t *src,
                                      size_t sampleCount,
                                      int sourceBits,
                                      int targetBits,
                                      QByteArray &pcmOut)
{
    Q_UNUSED(sourceBits)
    const size_t elemSize = (targetBits == 32) ? sizeof(int32_t) : sizeof(int16_t);
    if (sampleCount > static_cast<size_t>(std::numeric_limits<int>::max()) / elemSize) {
        return false;
    }
    if (targetBits == 32) {
        const size_t byteCount = sampleCount * sizeof(int32_t);
        pcmOut.resize(static_cast<int>(byteCount));
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
        if (byteCount > 0) {
            std::memcpy(pcmOut.data(), src, byteCount);
        }
#else
        auto *dst = reinterpret_cast<uchar *>(pcmOut.data());
        for (size_t i = 0; i < sampleCount; ++i) {
            qToLittleEndian<qint32>(src[i], dst + i * 4U);
        }
#endif
        return true;
    }
    pcmOut.resize(static_cast<int>(sampleCount * sizeof(int16_t)));
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
    auto *dst = reinterpret_cast<int16_t *>(pcmOut.data());
    for (size_t i = 0; i < sampleCount; ++i) {
        dst[i] = static_cast<int16_t>(src[i] >> 16);
    }
#else
    auto *dst = reinterpret_cast<uchar *>(pcmOut.data());
    for (size_t i = 0; i < sampleCount; ++i) {
        qToLittleEndian<qint16>(static_cast<int16_t>(src[i] >> 16), dst + i * 2U);
    }
#endif
    return true;
}

bool AudioDecoder::convertS16ToOutput(const int16_t *src,
                                      size_t sampleCount,
                                      int targetBits,
                                      QByteArray &pcmOut)
{
    const size_t elemSize = (targetBits == 16) ? sizeof(int16_t) : sizeof(int32_t);
    if (sampleCount > static_cast<size_t>(std::numeric_limits<int>::max()) / elemSize) {
        return false;
    }
    if (targetBits == 16) {
        const size_t byteCount = sampleCount * sizeof(int16_t);
        pcmOut.resize(static_cast<int>(byteCount));
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
        if (byteCount > 0) {
            std::memcpy(pcmOut.data(), src, byteCount);
        }
#else
        auto *dst = reinterpret_cast<uchar *>(pcmOut.data());
        for (size_t i = 0; i < sampleCount; ++i) {
            qToLittleEndian<qint16>(src[i], dst + i * 2U);
        }
#endif
        return true;
    }
    pcmOut.resize(static_cast<int>(sampleCount * sizeof(int32_t)));
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
    auto *dst = reinterpret_cast<int32_t *>(pcmOut.data());
    for (size_t i = 0; i < sampleCount; ++i) {
        dst[i] = static_cast<int32_t>(static_cast<uint32_t>(static_cast<uint16_t>(src[i])) << 16);
    }
#else
    auto *dst = reinterpret_cast<uchar *>(pcmOut.data());
    for (size_t i = 0; i < sampleCount; ++i) {
        qToLittleEndian<qint32>(static_cast<qint32>(static_cast<uint32_t>(static_cast<uint16_t>(src[i])) << 16),
                                dst + i * 4U);
    }
#endif
    return true;
}

AudioDecoder::Codec AudioDecoder::codec() const { return m_codec; }
int AudioDecoder::sampleRate() const { return m_sampleRate; }
int AudioDecoder::channels() const { return m_channels; }
int AudioDecoder::inputBitDepth() const { return m_inputBitDepth; }
int AudioDecoder::outputBitDepth() const { return m_outputBitDepth; }

} // namespace ma
