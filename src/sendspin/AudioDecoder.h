#pragma once

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <vector>

struct OpusDecoder;

namespace ma {

/**
 * @brief Decodes FLAC (dr_flac), Opus (libopus), and raw PCM chunks into
 *        interleaved PCM (16-bit or 32-bit signed LE) suitable for PulseAudio.
 */
class AudioDecoder
{
public:
    enum class Codec {
        None = 0,
        Flac,
        Opus,
        Pcm
    };

    static constexpr int kMinSampleRate = 8000;
    static constexpr int kMaxSampleRate = 384000;
    static constexpr int kMinChannels = 1;
    static constexpr int kMaxChannels = 8;
    static constexpr int kMaxDecodedChunkBytes = 4 * 1024 * 1024;

    AudioDecoder();
    ~AudioDecoder();

    AudioDecoder(const AudioDecoder &) = delete;
    AudioDecoder &operator=(const AudioDecoder &) = delete;

    /** @brief Configures decoder state for flac/opus/pcm and target PulseAudio sample width (16 or 32 bit). */
    bool configure(const QString &codecName,
                   int sampleRate,
                   int channels,
                   int inputBitDepth,
                   const QByteArray &codecHeader,
                   int targetOutputBits,
                   QString *errorOut = nullptr);

    /** @brief Tears down active codec handles and clears pending buffers. */
    void reset();

    /** @brief Drops incomplete FLAC frames without discarding codec configuration (e.g., on seek). */
    void flush();

    /** @brief Decodes one Sendspin audio payload into interleaved signed LE PCM bytes. */
    bool decodeChunk(const QByteArray &payload,
                     QByteArray &pcmOut,
                     QString *errorOut = nullptr);

    Codec codec() const;
    int sampleRate() const;
    int channels() const;
    int inputBitDepth() const;
    int outputBitDepth() const;

    /** @brief Synthesizes a minimal 42-byte fLaC+STREAMINFO header when stream/start omits one. */
    static QByteArray buildFlacStreamInfoHeader(int sampleRate, int channels, int bitDepth);

private:
    bool decodeFlacChunk(const QByteArray &payload, QByteArray &pcmOut, QString *errorOut);
    bool decodeOpusChunk(const QByteArray &payload, QByteArray &pcmOut, QString *errorOut);
    bool decodePcmChunk(const QByteArray &payload, QByteArray &pcmOut, QString *errorOut);

    static bool convertS32ToOutput(const int32_t *src,
                                   size_t sampleCount,
                                   int sourceBits,
                                   int targetBits,
                                   QByteArray &pcmOut);
    static bool convertS16ToOutput(const int16_t *src,
                                   size_t sampleCount,
                                   int targetBits,
                                   QByteArray &pcmOut);

    Codec m_codec = Codec::None;
    int m_sampleRate = 48000;
    int m_channels = 2;
    int m_inputBitDepth = 16;
    int m_outputBitDepth = 16;

    QByteArray m_flacHeader;
    QByteArray m_flacPending;
    QByteArray m_flacCombinedScratch;
    QByteArray m_chunkScratch;
    std::vector<int32_t> m_s32Scratch;
    std::vector<int16_t> m_s16Scratch;
    OpusDecoder *m_opus = nullptr;
};

} // namespace ma
