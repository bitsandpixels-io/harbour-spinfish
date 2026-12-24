#include <QtTest/QtTest>

#include "sendspin/JitterBuffer.h"

#include <limits>
#include <vector>

class JitterBufferTest : public QObject
{
    Q_OBJECT

private slots:
    void waitsUntilTargetTimeAndStreamsCleanly()
    {
        ma::JitterBuffer jb;
        jb.setFormat(48000, 2, 2); // 4 bytes per frame, 192000 B/s

        // Push 4800 frames (100 ms = 19200 bytes) scheduled for t = 200,000 us.
        std::vector<uint8_t> pcm(19200);
        for (size_t i = 0; i < pcm.size(); ++i) {
            pcm[i] = static_cast<uint8_t>((i % 200) + 1);
        }
        QCOMPARE(jb.push(pcm.data(), pcm.size(), 200000), size_t(19200));
        QCOMPARE(jb.bufferedMs(), 100);

        // Pull at t = 100,000 us (100 ms early): should output silence without consuming PCM.
        std::vector<uint8_t> out(1920, 0xAA); // 10 ms
        QCOMPARE(jb.pull(out.data(), out.size(), 100000, 0), size_t(1920));
        for (uint8_t b : out) {
            QCOMPARE(b, uint8_t(0));
        }
        QCOMPARE(jb.availableBytes(), size_t(19200));

        // Pull at exact playout time t = 200,000 us: should receive exact PCM bytes.
        QCOMPARE(jb.pull(out.data(), out.size(), 200000, 0), size_t(1920));
        for (size_t i = 0; i < out.size(); ++i) {
            QCOMPARE(out[i], pcm[i]);
        }
        QCOMPARE(jb.availableBytes(), size_t(19200 - 1920));
    }

    void flushDropsBufferedSamples()
    {
        ma::JitterBuffer jb;
        jb.setFormat(48000, 2, 2);
        std::vector<uint8_t> pcm(4800, 0x55);
        jb.push(pcm.data(), pcm.size(), 100000);
        QCOMPARE(jb.availableBytes(), size_t(4800));

        jb.flushFromProducer();
        std::vector<uint8_t> out(960, 0xFF);
        jb.pull(out.data(), out.size(), 100000, 0);
        QCOMPARE(jb.availableBytes(), size_t(0));
        for (uint8_t b : out) {
            QCOMPARE(b, uint8_t(0));
        }
    }

    void handlesExtremeFormatBoundsAndHardResyncWithoutOverflow()
    {
        ma::JitterBuffer jb;
        jb.setFormat(0, 1000000000, 99);
        QVERIFY(jb.sampleRate() >= 8000);
        QVERIFY(jb.channels() <= 8);
        QVERIFY(jb.bytesPerFrame() > 0 && jb.bytesPerFrame() <= 32);

        jb.setFormat(48000, 2, 2);
        std::vector<uint8_t> pcm(19200, 0x42); // 100 ms
        QCOMPARE(jb.push(pcm.data(), pcm.size(), 100000), size_t(19200));

        // Extreme future timestamp (INT64_MAX) must pad silence safely without overflow/SIGFPE.
        jb.flushFromProducer();
        QCOMPARE(jb.push(pcm.data(), pcm.size(), std::numeric_limits<int64_t>::max()), size_t(19200));
        std::vector<uint8_t> out(1920, 0xAA);
        QCOMPARE(jb.pull(out.data(), out.size(), 0, 0), size_t(1920));
        for (uint8_t b : out) {
            QCOMPARE(b, uint8_t(0));
        }

        // Far behind (>50 ms) triggers hard resync skip forward cleanly.
        jb.flushFromProducer();
        QCOMPARE(jb.push(pcm.data(), pcm.size(), 0), size_t(19200));
        QCOMPARE(jb.pull(out.data(), out.size(), 0, 0), size_t(1920)); // starts playing
        QCOMPARE(jb.pull(out.data(), out.size(), 80000, 0), size_t(1920)); // 80ms late -> hard resync
        QVERIFY(jb.stats().hardResyncs >= 1);
    }

    void recoversFromBogusFutureAnchorToValidAnchor()
    {
        ma::JitterBuffer jb;
        jb.setFormat(48000, 2, 2); // 192000 B/s

        std::vector<uint8_t> bogus(1920, 0x11);
        std::vector<uint8_t> valid(1920, 0x77);

        // First chunk pushed with bogus far-future timestamp (1000s ahead), then a valid chunk at t=0.
        QCOMPARE(jb.push(bogus.data(), bogus.size(), 1000000000LL), size_t(1920));
        QCOMPARE(jb.push(valid.data(), valid.size(), 0), size_t(1920));

        std::vector<uint8_t> out(1920, 0x00);
        QCOMPARE(jb.pull(out.data(), out.size(), 0, 0), size_t(1920));
        QCOMPARE(out[0], uint8_t(0x77));
        QVERIFY(jb.stats().hardResyncs >= 1);
    }

    void breaksFullRingDeadlockWhenStalledInFarFuture()
    {
        ma::JitterBuffer jb;
        jb.setFormat(48000, 2, 2); // 192000 B/s

        // Fill >= half the ring capacity with far-future audio (300s ahead) and no valid anchors.
        const size_t chunkBytes = 192000;
        std::vector<uint8_t> futureChunk(chunkBytes, 0x11);
        for (int i = 0; i < 6; ++i) {
            QCOMPARE(jb.push(futureChunk.data(), futureChunk.size(), 300000000LL + i * 1000000LL), chunkBytes);
        }
        QVERIFY(jb.availableBytes() >= ma::JitterBuffer::kRingCapacityBytes / 2);

        std::vector<uint8_t> out(1920, 0xAA);
        QCOMPARE(jb.pull(out.data(), out.size(), 0, 0), size_t(1920));
        for (uint8_t b : out) {
            QCOMPARE(b, uint8_t(0));
        }
        // Stalled buffer must be drained so newly arriving audio can play immediately.
        QCOMPARE(jb.availableBytes(), size_t(0));
        QVERIFY(jb.stats().hardResyncs >= 1);

        std::vector<uint8_t> valid(1920, 0x5A);
        QCOMPARE(jb.push(valid.data(), valid.size(), 0), size_t(1920));
        QCOMPARE(jb.pull(out.data(), out.size(), 0, 0), size_t(1920));
        QCOMPARE(out[0], uint8_t(0x5A));
    }
};

QTEST_MAIN(JitterBufferTest)
#include "tst_jitterbuffer.moc"
