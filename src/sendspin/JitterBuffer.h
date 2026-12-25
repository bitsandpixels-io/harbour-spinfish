#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ma {

/**
 * @brief Lock-free SPSC PCM ring buffer with sample-accurate local playout timestamps.
 *
 * Producer (Decoder thread) pushes decoded PCM frames with target local playout
 * timestamps (us). Consumer (Audio output thread) pulls PCM bytes synchronized
 * against the monotonic local clock + audio output buffer latency.
 */
class JitterBuffer
{
public:
    static constexpr size_t kRingCapacityBytes = 2U * 1024U * 1024U; // 2 MB (~5.4s @ 48kHz 2ch 32-bit)
    static constexpr size_t kAnchorCapacity = 1024U;

    struct Stats {
        int64_t driftUs = 0;
        uint64_t underruns = 0;
        uint64_t hardResyncs = 0;
        uint64_t slipCorrections = 0;
        size_t bufferedBytes = 0;
        size_t capacityBytes = kRingCapacityBytes;
    };

    JitterBuffer();

    void setFormat(int sampleRate, int channels, int bytesPerSample);
    int sampleRate() const;
    int channels() const;
    int bytesPerFrame() const;

    /**
     * @brief Producer-side push of interleaved PCM bytes + target local playout time (us).
     * @return Number of bytes written (truncated to whole frames if ring is full).
     */
    size_t push(const uint8_t *pcmData, size_t byteCount, int64_t targetPlayLocalUs);

    /**
     * @brief Producer-side flush (e.g. on stream/clear). Lock-free handoff to consumer.
     */
    void flushFromProducer();

    /**
     * @brief Consumer-side synchronized read into QAudioOutput pull buffer.
     *
     * Pads silence until target playout time arrives, applies gentle +/- 1 frame
     * slip correction for drift > 15 ms, and hard-resyncs for drift > 50 ms.
     */
    size_t pull(uint8_t *outBuffer,
                size_t maxBytes,
                int64_t nowLocalUs,
                int64_t outputLatencyUs);

    size_t availableBytes() const;
    int bufferedMs() const;
    Stats stats() const;

private:
    struct Anchor {
        uint64_t byteOffset = 0;
        int64_t targetPlayLocalUs = 0;
    };

    void handleConsumerFlush();
    size_t readRing(uint8_t *dst, size_t bytes);
    void advanceRing(size_t bytes);

    std::vector<uint8_t> m_ring;
    std::vector<Anchor> m_anchors;

    std::atomic<uint64_t> m_writePos{0};
    std::atomic<uint64_t> m_readPos{0};
    std::atomic<uint64_t> m_anchorWrite{0};
    std::atomic<uint64_t> m_anchorRead{0};

    std::atomic<uint64_t> m_flushVersion{0};
    std::atomic<uint64_t> m_dropToBytePos{0};
    std::atomic<uint64_t> m_dropToAnchorPos{0};
    uint64_t m_consumerSeenFlushVersion = 0;

    std::atomic<int> m_sampleRate{48000};
    std::atomic<int> m_channels{2};
    std::atomic<int> m_bytesPerFrame{4};

    // Consumer-only state
    bool m_playing = false;
    int64_t m_lastAnchorByte = 0;
    int64_t m_lastAnchorTimeUs = 0;
    bool m_hasAnchor = false;
    int m_slipCooldownCallbacks = 0;

    // Telemetry
    std::atomic<int64_t> m_lastDriftUs{0};
    std::atomic<uint64_t> m_underruns{0};
    std::atomic<uint64_t> m_hardResyncs{0};
    std::atomic<uint64_t> m_slipCorrections{0};
};

} // namespace ma
