#include "sendspin/JitterBuffer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace ma {

namespace {
constexpr int64_t kSlipThresholdUs = 15000;     // 15 ms
constexpr int64_t kHardResyncThresholdUs = 50000; // 50 ms

int64_t safeMulDivFrames(int64_t absUs, int sampleRate)
{
    if (absUs <= 0 || sampleRate <= 0) {
        return 0;
    }
    const int64_t maxBeforeOverflow = std::numeric_limits<int64_t>::max() / sampleRate;
    if (absUs > maxBeforeOverflow) {
        return (absUs / 1000000LL) * sampleRate;
    }
    return (absUs * sampleRate) / 1000000LL;
}
} // namespace

JitterBuffer::JitterBuffer()
    : m_ring(kRingCapacityBytes, 0)
    , m_anchors(kAnchorCapacity)
{
}

void JitterBuffer::setFormat(int sampleRate, int channels, int bytesPerSample)
{
    const int safeSr = std::max(8000, std::min(384000, sampleRate));
    const int safeCh = std::max(1, std::min(8, channels));
    const int safeBps = std::max(1, std::min(4, bytesPerSample));
    m_sampleRate.store(safeSr, std::memory_order_relaxed);
    m_channels.store(safeCh, std::memory_order_relaxed);
    m_bytesPerFrame.store(safeCh * safeBps, std::memory_order_release);
}

int JitterBuffer::sampleRate() const
{
    return m_sampleRate.load(std::memory_order_relaxed);
}

int JitterBuffer::channels() const
{
    return m_channels.load(std::memory_order_relaxed);
}

int JitterBuffer::bytesPerFrame() const
{
    return m_bytesPerFrame.load(std::memory_order_acquire);
}

size_t JitterBuffer::push(const uint8_t *pcmData, size_t byteCount, int64_t targetPlayLocalUs)
{
    if (!pcmData || byteCount == 0) {
        return 0;
    }

    const int bpf = m_bytesPerFrame.load(std::memory_order_acquire);
    if (bpf <= 0) {
        return 0;
    }
    const uint64_t r = m_readPos.load(std::memory_order_acquire);
    const uint64_t w = m_writePos.load(std::memory_order_relaxed);
    const size_t used = static_cast<size_t>(w - r);
    const size_t freeBytes = (used < kRingCapacityBytes) ? (kRingCapacityBytes - used) : 0;

    size_t toWrite = std::min(byteCount, freeBytes);
    toWrite = (toWrite / static_cast<size_t>(bpf)) * static_cast<size_t>(bpf);
    if (toWrite == 0) {
        return 0;
    }

    const size_t mask = kRingCapacityBytes - 1;
    const size_t startIdx = static_cast<size_t>(w) & mask;
    const size_t firstPart = std::min(toWrite, kRingCapacityBytes - startIdx);
    std::memcpy(m_ring.data() + startIdx, pcmData, firstPart);
    if (toWrite > firstPart) {
        std::memcpy(m_ring.data(), pcmData + firstPart, toWrite - firstPart);
    }

    // Record timestamp anchor if anchor ring has room.
    const uint64_t ar = m_anchorRead.load(std::memory_order_acquire);
    const uint64_t aw = m_anchorWrite.load(std::memory_order_relaxed);
    if (aw - ar < kAnchorCapacity) {
        m_anchors[static_cast<size_t>(aw) & (kAnchorCapacity - 1)] = Anchor{w, targetPlayLocalUs};
        m_anchorWrite.store(aw + 1, std::memory_order_release);
    }

    m_writePos.store(w + toWrite, std::memory_order_release);
    return toWrite;
}

void JitterBuffer::flushFromProducer()
{
    // Lock-free SPSC flush: producer only records the watermark it wants dropped up to
    // and bumps m_flushVersion; consumer jumps m_readPos on the next pull() without mutexes.
    const uint64_t w = m_writePos.load(std::memory_order_relaxed);
    const uint64_t aw = m_anchorWrite.load(std::memory_order_relaxed);
    m_dropToBytePos.store(w, std::memory_order_release);
    m_dropToAnchorPos.store(aw, std::memory_order_release);
    m_flushVersion.fetch_add(1, std::memory_order_release);
}

void JitterBuffer::handleConsumerFlush()
{
    const uint64_t v = m_flushVersion.load(std::memory_order_acquire);
    if (v == m_consumerSeenFlushVersion) {
        return;
    }
    const uint64_t dropBytes = m_dropToBytePos.load(std::memory_order_acquire);
    const uint64_t dropAnchors = m_dropToAnchorPos.load(std::memory_order_acquire);
    m_readPos.store(dropBytes, std::memory_order_release);
    m_anchorRead.store(dropAnchors, std::memory_order_release);
    m_consumerSeenFlushVersion = v;
    m_playing = false;
    m_hasAnchor = false;
    m_slipCooldownCallbacks = 0;
}

size_t JitterBuffer::pull(uint8_t *outBuffer,
                          size_t maxBytes,
                          int64_t nowLocalUs,
                          int64_t outputLatencyUs)
{
    if (!outBuffer || maxBytes == 0) {
        return 0;
    }

    handleConsumerFlush();

    const int bpf = m_bytesPerFrame.load(std::memory_order_acquire);
    const int sr = m_sampleRate.load(std::memory_order_relaxed);
    if (bpf <= 0 || sr <= 0) {
        std::memset(outBuffer, 0, maxBytes);
        return maxBytes;
    }
    const size_t alignedMax = (maxBytes / static_cast<size_t>(bpf)) * static_cast<size_t>(bpf);
    if (alignedMax == 0) {
        std::memset(outBuffer, 0, maxBytes);
        return maxBytes;
    }

    uint64_t r = m_readPos.load(std::memory_order_relaxed);
    const uint64_t w = m_writePos.load(std::memory_order_acquire);
    size_t avail = static_cast<size_t>(w - r);

    // Consume any anchors at or behind current read position to keep timing fresh.
    uint64_t ar = m_anchorRead.load(std::memory_order_relaxed);
    const uint64_t aw = m_anchorWrite.load(std::memory_order_acquire);
    while (ar < aw) {
        const Anchor &anc = m_anchors[static_cast<size_t>(ar) & (kAnchorCapacity - 1)];
        if (anc.byteOffset <= r || !m_hasAnchor) {
            m_lastAnchorByte = static_cast<int64_t>(anc.byteOffset);
            m_lastAnchorTimeUs = anc.targetPlayLocalUs;
            m_hasAnchor = true;
            ++ar;
        } else {
            break;
        }
    }
    m_anchorRead.store(ar, std::memory_order_release);

    if (avail < static_cast<size_t>(bpf)) {
        if (m_playing) {
            m_underruns.fetch_add(1, std::memory_order_relaxed);
        }
        m_playing = false;
        std::memset(outBuffer, 0, alignedMax);
        return alignedMax;
    }

    const int64_t effectivePlayTimeUs = nowLocalUs + std::max<int64_t>(0, outputLatencyUs);

    // Expected playout timestamp of the sample currently at `r`.
    int64_t expectedSampleTimeUs = effectivePlayTimeUs;
    if (m_hasAnchor) {
        const int64_t deltaBytes = static_cast<int64_t>(r) - m_lastAnchorByte;
        const int64_t deltaFrames = deltaBytes / bpf;
        const int64_t maxFrames = std::numeric_limits<int64_t>::max() / 1000000LL;
        int64_t deltaUs = 0;
        if (deltaFrames > maxFrames) {
            deltaUs = (deltaFrames / sr) * 1000000LL;
        } else if (deltaFrames < -maxFrames) {
            deltaUs = (deltaFrames / sr) * 1000000LL;
        } else {
            deltaUs = (deltaFrames * 1000000LL) / sr;
        }
        if (deltaUs > 0 && m_lastAnchorTimeUs > std::numeric_limits<int64_t>::max() - deltaUs) {
            expectedSampleTimeUs = std::numeric_limits<int64_t>::max();
        } else if (deltaUs < 0 && m_lastAnchorTimeUs < std::numeric_limits<int64_t>::min() - deltaUs) {
            expectedSampleTimeUs = std::numeric_limits<int64_t>::min();
        } else {
            expectedSampleTimeUs = m_lastAnchorTimeUs + deltaUs;
        }
    }

    // Positive drift means audio at `r` is scheduled in the FUTURE (we are ahead / early).
    // Negative drift means audio at `r` is scheduled in the PAST (we are behind / late).
    int64_t driftUs = 0;
    if (expectedSampleTimeUs >= 0 && effectivePlayTimeUs < expectedSampleTimeUs - std::numeric_limits<int64_t>::max()) {
        driftUs = std::numeric_limits<int64_t>::max();
    } else if (expectedSampleTimeUs < 0 && effectivePlayTimeUs > expectedSampleTimeUs - std::numeric_limits<int64_t>::min()) {
        driftUs = std::numeric_limits<int64_t>::min();
    } else {
        driftUs = expectedSampleTimeUs - effectivePlayTimeUs;
    }
    m_lastDriftUs.store(driftUs, std::memory_order_relaxed);

    // If an earlier unsynchronized anchor landed far in the future (> 5s), recover to any newer valid anchor.
    if (driftUs > 5000000LL) {
        bool recovered = false;
        if (ar < aw) {
            uint64_t scan = ar;
            while (scan < aw) {
                const Anchor &cand = m_anchors[static_cast<size_t>(scan) & (kAnchorCapacity - 1)];
                if (cand.byteOffset >= r && cand.byteOffset <= w) {
                    const int64_t candDrift = cand.targetPlayLocalUs - effectivePlayTimeUs;
                    if (candDrift <= 5000000LL) {
                        const size_t skipBytes = static_cast<size_t>(cand.byteOffset - r);
                        if (skipBytes > 0) {
                            advanceRing(skipBytes);
                            r = m_readPos.load(std::memory_order_relaxed);
                            avail = static_cast<size_t>(w - r);
                        }
                        m_lastAnchorByte = static_cast<int64_t>(cand.byteOffset);
                        m_lastAnchorTimeUs = cand.targetPlayLocalUs;
                        m_hasAnchor = true;
                        m_anchorRead.store(scan + 1, std::memory_order_release);
                        driftUs = candDrift;
                        m_lastDriftUs.store(driftUs, std::memory_order_relaxed);
                        m_hardResyncs.fetch_add(1, std::memory_order_relaxed);
                        recovered = true;
                        break;
                    }
                }
                ++scan;
            }
        }
        // Prevent full-ring deadlock if stalled future-timestamped frames filled the buffer.
        if (!recovered && avail >= kRingCapacityBytes / 2) {
            advanceRing(avail);
            m_anchorRead.store(aw, std::memory_order_release);
            m_hasAnchor = false;
            m_playing = false;
            m_hardResyncs.fetch_add(1, std::memory_order_relaxed);
            std::memset(outBuffer, 0, alignedMax);
            return alignedMax;
        }
    }

    if (!m_playing) {
        if (driftUs > 0) {
            // Wait for playout start time by outputting silence (partial if within this buffer).
            const int64_t maxWaitFrames = static_cast<int64_t>(alignedMax / static_cast<size_t>(bpf));
            const int64_t waitFrames = std::min(safeMulDivFrames(driftUs, sr), maxWaitFrames);
            const size_t waitBytes = static_cast<size_t>(waitFrames) * static_cast<size_t>(bpf);
            if (waitBytes >= alignedMax) {
                std::memset(outBuffer, 0, alignedMax);
                return alignedMax;
            }
            if (waitBytes > 0) {
                std::memset(outBuffer, 0, waitBytes);
                const size_t audioNeed = alignedMax - waitBytes;
                const size_t readCount = std::min(audioNeed, avail);
                readRing(outBuffer + waitBytes, readCount);
                if (readCount < audioNeed) {
                    std::memset(outBuffer + waitBytes + readCount, 0, audioNeed - readCount);
                }
                m_playing = true;
                return alignedMax;
            }
        }
        m_playing = true;
    }

    // Hard resync if drift exceeds 50 ms.
    const bool driftTooLarge = (driftUs == std::numeric_limits<int64_t>::min())
                               || (std::abs(driftUs) > kHardResyncThresholdUs);
    if (driftTooLarge && m_hasAnchor) {
        m_hardResyncs.fetch_add(1, std::memory_order_relaxed);
        if (driftUs < -kHardResyncThresholdUs) {
            // Behind: skip forward in ring to catch up.
            const int64_t absDrift = (driftUs == std::numeric_limits<int64_t>::min())
                                         ? std::numeric_limits<int64_t>::max()
                                         : -driftUs;
            const int64_t availFrames = static_cast<int64_t>(avail / static_cast<size_t>(bpf));
            const int64_t skipFrames = std::min(safeMulDivFrames(absDrift, sr), availFrames);
            const size_t skipBytes = static_cast<size_t>(skipFrames) * static_cast<size_t>(bpf);
            if (skipBytes > 0) {
                advanceRing(skipBytes);
                r = m_readPos.load(std::memory_order_relaxed);
                avail = static_cast<size_t>(w - r);
            }
        } else {
            // Ahead: pad silence.
            std::memset(outBuffer, 0, alignedMax);
            return alignedMax;
        }
    }

    // Gentle slip correction (+/- 1 frame) for drift between 15 ms and 50 ms.
    if (m_slipCooldownCallbacks > 0) {
        --m_slipCooldownCallbacks;
    } else if (std::abs(driftUs) > kSlipThresholdUs && m_hasAnchor && avail >= static_cast<size_t>(bpf) * 2) {
        m_slipCorrections.fetch_add(1, std::memory_order_relaxed);
        m_slipCooldownCallbacks = 3;
        if (driftUs < 0 && avail >= alignedMax + static_cast<size_t>(bpf)) {
            // Behind: drop 1 frame before reading.
            advanceRing(static_cast<size_t>(bpf));
            avail -= static_cast<size_t>(bpf);
        } else if (driftUs > 0 && alignedMax >= static_cast<size_t>(bpf) * 2) {
            // Ahead: duplicate first frame to slow down slightly.
            const size_t need = alignedMax - static_cast<size_t>(bpf);
            const size_t readCount = std::min(need, avail);
            readRing(outBuffer + bpf, readCount);
            std::memcpy(outBuffer, outBuffer + bpf, static_cast<size_t>(bpf));
            if (readCount < need) {
                std::memset(outBuffer + bpf + readCount, 0, need - readCount);
            }
            return alignedMax;
        }
    }

    const size_t toRead = std::min(alignedMax, avail);
    readRing(outBuffer, toRead);
    if (toRead < alignedMax) {
        m_underruns.fetch_add(1, std::memory_order_relaxed);
        std::memset(outBuffer + toRead, 0, alignedMax - toRead);
    }
    return alignedMax;
}

size_t JitterBuffer::readRing(uint8_t *dst, size_t bytes)
{
    if (bytes == 0) {
        return 0;
    }
    const uint64_t r = m_readPos.load(std::memory_order_relaxed);
    const size_t mask = kRingCapacityBytes - 1;
    const size_t startIdx = static_cast<size_t>(r) & mask;
    const size_t firstPart = std::min(bytes, kRingCapacityBytes - startIdx);
    std::memcpy(dst, m_ring.data() + startIdx, firstPart);
    if (bytes > firstPart) {
        std::memcpy(dst + firstPart, m_ring.data(), bytes - firstPart);
    }
    m_readPos.store(r + bytes, std::memory_order_release);
    return bytes;
}

void JitterBuffer::advanceRing(size_t bytes)
{
    const uint64_t r = m_readPos.load(std::memory_order_relaxed);
    m_readPos.store(r + bytes, std::memory_order_release);
}

size_t JitterBuffer::availableBytes() const
{
    const uint64_t r = m_readPos.load(std::memory_order_acquire);
    const uint64_t w = m_writePos.load(std::memory_order_acquire);
    return (w >= r) ? static_cast<size_t>(w - r) : 0;
}

int JitterBuffer::bufferedMs() const
{
    const int sr = sampleRate();
    const int bpf = bytesPerFrame();
    if (sr <= 0 || bpf <= 0) {
        return 0;
    }
    const size_t frames = availableBytes() / static_cast<size_t>(bpf);
    return static_cast<int>((frames * 1000ULL) / static_cast<size_t>(sr));
}

JitterBuffer::Stats JitterBuffer::stats() const
{
    Stats s;
    s.driftUs = m_lastDriftUs.load(std::memory_order_relaxed);
    s.underruns = m_underruns.load(std::memory_order_relaxed);
    s.hardResyncs = m_hardResyncs.load(std::memory_order_relaxed);
    s.slipCorrections = m_slipCorrections.load(std::memory_order_relaxed);
    s.bufferedBytes = availableBytes();
    s.capacityBytes = kRingCapacityBytes;
    return s;
}

} // namespace ma
