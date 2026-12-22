#include "sendspin/AudioDecoder.h"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#include "dr_flac.h"

#include <opus.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace ma {

namespace {
constexpr int kMaxOpusFrameSamples = 5760; // 120 ms @ 48 kHz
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
    const uint32_t sr = static_cast<uint32_t>(std::max(8000, sampleRate)) & 0xFFFFFU;
    const uint32_t chMinus1 = static_cast<uint32_t>(std::max(1, std::min(8, channels)) - 1) & 0x7U;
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

    m_sampleRate = sampleRate > 0 ? sampleRate : 48000;
    m_channels = channels > 0 ? channels : 2;
    m_inputBitDepth = inputBitDepth > 0 ? inputBitDepth : 16;
    m_outputBitDepth = (targetOutputBits == 32) ? 32 : 16;

    const QString lc = codecName.trimmed().toLower();
    if (lc == QLatin1String("flac")) {
        m_codec = Codec::Flac;
        if (!codecHeader.isEmpty()) {
            if (codecHeader.startsWith("fLaC")) {
                m_flacHeader = codecHeader;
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
                *errorOut = QStringLiteral("Failed to create Opus decoder (%1)").arg(opusErr);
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
        *errorOut = QStringLiteral("Unsupported Sendspin codec '%1'").arg(codecName);
    }
    return false;
}

bool AudioDecoder::decodeChunk(const QByteArray &payload,
                               QByteArray &pcmOut,
                               QString *errorOut)
{
    pcmOut.clear();
    if (payload.isEmpty()) {
        return true;
    }

    switch (m_codec) {
    case Codec::Flac:
        return decodeFlacChunk(payload, pcmOut, errorOut);
    case Codec::Opus:
        return decodeOpusChunk(payload, pcmOut, errorOut);
    case Codec::Pcm:
        return decodePcmChunk(payload, pcmOut);
    case Codec::None:
        if (errorOut) {
            *errorOut = QStringLiteral("Decoder not configured");
        }
        return false;
    }
    return false;
}

bool AudioDecoder::decodeFlacChunk(const QByteArray &payload,
                                   QByteArray &pcmOut,
                                   QString *errorOut)
{
    QByteArray combined;
    if (payload.startsWith("fLaC")) {
        combined = payload;
    } else {
        combined.reserve(m_flacHeader.size() + payload.size());
        combined.append(m_flacHeader);
        combined.append(payload);
    }

    drflac *flac = drflac_open_memory(combined.constData(), static_cast<size_t>(combined.size()), nullptr);
    if (!flac) {
        if (errorOut) {
            *errorOut = QStringLiteral("dr_flac failed to parse FLAC chunk");
        }
        return false;
    }

    const int ch = static_cast<int>(flac->channels > 0 ? flac->channels : static_cast<unsigned>(m_channels));
    const int bps = static_cast<int>(flac->bitsPerSample > 0 ? flac->bitsPerSample : static_cast<unsigned>(m_inputBitDepth));
    m_channels = ch;
    m_inputBitDepth = bps;

    std::vector<int32_t> s32Buf(static_cast<size_t>(4096) * static_cast<size_t>(ch));
    QByteArray chunkOut;
    for (;;) {
        const drflac_uint64 readFrames = drflac_read_pcm_frames_s32(flac, 4096, s32Buf.data());
        if (readFrames == 0) {
            break;
        }
        convertS32ToOutput(s32Buf.data(),
                           static_cast<size_t>(readFrames) * static_cast<size_t>(ch),
                           32, // drflac_read_pcm_frames_s32 always outputs 32-bit MSB-aligned samples
                           m_outputBitDepth,
                           chunkOut);
        pcmOut.append(chunkOut);
        chunkOut.clear();
    }

    drflac_close(flac);
    return true;
}

bool AudioDecoder::decodeOpusChunk(const QByteArray &payload,
                                   QByteArray &pcmOut,
                                   QString *errorOut)
{
    if (!m_opus) {
        if (errorOut) {
            *errorOut = QStringLiteral("Opus decoder not initialized");
        }
        return false;
    }

    std::vector<opus_int16> decoded(static_cast<size_t>(kMaxOpusFrameSamples) * static_cast<size_t>(m_channels));
    const int frames = opus_decode(
        m_opus,
        reinterpret_cast<const unsigned char *>(payload.constData()),
        static_cast<opus_int32>(payload.size()),
        decoded.data(),
        kMaxOpusFrameSamples,
        0);

    if (frames < 0) {
        if (errorOut) {
            *errorOut = QStringLiteral("Opus decode error: %1").arg(QString::fromLatin1(opus_strerror(frames)));
        }
        return false;
    }

    convertS16ToOutput(decoded.data(),
                       static_cast<size_t>(frames) * static_cast<size_t>(m_channels),
                       m_outputBitDepth,
                       pcmOut);
    return true;
}

bool AudioDecoder::decodePcmChunk(const QByteArray &payload, QByteArray &pcmOut)
{
    if (m_inputBitDepth == 16) {
        const size_t sampleCount = static_cast<size_t>(payload.size()) / 2U;
        if (m_outputBitDepth == 16) {
            pcmOut = payload.left(static_cast<int>(sampleCount * 2U));
            return true;
        }
        convertS16ToOutput(reinterpret_cast<const int16_t *>(payload.constData()),
                           sampleCount,
                           m_outputBitDepth,
                           pcmOut);
        return true;
    }

    if (m_inputBitDepth == 24) {
        const size_t sampleCount = static_cast<size_t>(payload.size()) / 3U;
        const auto *src = reinterpret_cast<const uint8_t *>(payload.constData());
        std::vector<int32_t> s32(sampleCount);
        for (size_t i = 0; i < sampleCount; ++i) {
            const int32_t b0 = src[i * 3];
            const int32_t b1 = src[i * 3 + 1];
            const int32_t b2 = static_cast<int8_t>(src[i * 3 + 2]);
            s32[i] = (b2 << 24) | (b1 << 16) | (b0 << 8);
        }
        convertS32ToOutput(s32.data(), sampleCount, 32, m_outputBitDepth, pcmOut);
        return true;
    }

    if (m_inputBitDepth == 32) {
        const size_t sampleCount = static_cast<size_t>(payload.size()) / 4U;
        convertS32ToOutput(reinterpret_cast<const int32_t *>(payload.constData()),
                           sampleCount,
                           32,
                           m_outputBitDepth,
                           pcmOut);
        return true;
    }

    pcmOut = payload;
    return true;
}

void AudioDecoder::convertS32ToOutput(const int32_t *src,
                                      size_t sampleCount,
                                      int sourceBits,
                                      int targetBits,
                                      QByteArray &pcmOut)
{
    Q_UNUSED(sourceBits)
    if (targetBits == 32) {
        pcmOut.resize(static_cast<int>(sampleCount * sizeof(int32_t)));
        std::memcpy(pcmOut.data(), src, sampleCount * sizeof(int32_t));
        return;
    }
    pcmOut.resize(static_cast<int>(sampleCount * sizeof(int16_t)));
    auto *dst = reinterpret_cast<int16_t *>(pcmOut.data());
    for (size_t i = 0; i < sampleCount; ++i) {
        dst[i] = static_cast<int16_t>(src[i] >> 16);
    }
}

void AudioDecoder::convertS16ToOutput(const int16_t *src,
                                      size_t sampleCount,
                                      int targetBits,
                                      QByteArray &pcmOut)
{
    if (targetBits == 16) {
        pcmOut.resize(static_cast<int>(sampleCount * sizeof(int16_t)));
        std::memcpy(pcmOut.data(), src, sampleCount * sizeof(int16_t));
        return;
    }
    pcmOut.resize(static_cast<int>(sampleCount * sizeof(int32_t)));
    auto *dst = reinterpret_cast<int32_t *>(pcmOut.data());
    for (size_t i = 0; i < sampleCount; ++i) {
        dst[i] = static_cast<int32_t>(src[i]) << 16;
    }
}

AudioDecoder::Codec AudioDecoder::codec() const { return m_codec; }
int AudioDecoder::sampleRate() const { return m_sampleRate; }
int AudioDecoder::channels() const { return m_channels; }
int AudioDecoder::inputBitDepth() const { return m_inputBitDepth; }
int AudioDecoder::outputBitDepth() const { return m_outputBitDepth; }

} // namespace ma
