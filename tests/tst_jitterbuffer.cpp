#include <QtTest/QtTest>

#include "sendspin/JitterBuffer.h"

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
};

QTEST_MAIN(JitterBufferTest)
#include "tst_jitterbuffer.moc"
