#include <QtTest/QtTest>

#include "sendspin/ClockSyncFilter.h"

#include <atomic>
#include <thread>

class ClockSyncTest : public QObject
{
    Q_OBJECT

private slots:
    void rejectsRttOutliersAndTracksOffsetAndDrift()
    {
        ma::ClockSyncFilter filter;
        QVERIFY(!filter.isSynchronized());

        // Simulate server clock ahead by +5,000,000 us with +100 ppm drift.
        const int64_t baseOffset = 5000000;
        for (int i = 0; i < 8; ++i) {
            const int64_t t1 = 1000000LL + i * 1000000LL; // 1s apart
            const int64_t rtt = 2000; // 2 ms
            const int64_t drift = i * 100; // +100 us/s = +100 ppm
            const int64_t midServer = t1 + (rtt / 2) + baseOffset + drift;
            const int64_t t2 = midServer - 50;
            const int64_t t3 = midServer + 50;
            const int64_t t4 = t1 + rtt + 100;
            QVERIFY(filter.addSample(t1, t2, t3, t4));
        }

        QVERIFY(filter.isSynchronized());
        QCOMPARE(filter.sampleCount(), 8);
        QVERIFY(qAbs(filter.driftPpm() - 100.0) < 5.0);

        // Inject huge 50 ms RTT spike with bogus offset; should be rejected.
        const int64_t spikeT1 = 9000000LL;
        QVERIFY(!filter.addSample(spikeT1, spikeT1 + 9999999, spikeT1 + 10000000, spikeT1 + 50000));
        QCOMPARE(filter.sampleCount(), 8);

        // Check roundtrip mapping accuracy.
        const int64_t localTest = 10000000LL;
        const int64_t mappedServer = filter.localToServerUs(localTest);
        const int64_t mappedBack = filter.serverToLocalUs(mappedServer);
        QVERIFY(qAbs(mappedBack - localTest) <= 2);
    }

    void concurrentReaderWriterStressTest()
    {
        ma::ClockSyncFilter filter;
        std::atomic<bool> stop{false};

        std::thread writer([&]() {
            for (int i = 0; i < 100000; ++i) {
                if (i % 5000 == 0) {
                    filter.reset();
                }
                const int64_t t1 = 1000000LL + static_cast<int64_t>(i) * 1000LL;
                const int64_t t2 = t1 + 5000000LL + 1000LL;
                const int64_t t3 = t2 + 100LL;
                const int64_t t4 = t1 + 2100LL;
                filter.addSample(t1, t2, t3, t4);
            }
            stop.store(true, std::memory_order_release);
        });

        std::thread reader([&]() {
            int64_t sink = 0;
            while (!stop.load(std::memory_order_acquire)) {
                sink ^= filter.serverToLocalUs(12345678LL);
                sink ^= filter.localToServerUs(filter.nowLocalUs());
                sink ^= filter.offsetUs();
            }
            Q_UNUSED(sink)
        });

        writer.join();
        reader.join();
        QVERIFY(true);
    }

    void resetsRegressionOnClockJumpAfterSleep()
    {
        ma::ClockSyncFilter filter;
        const int64_t initialOffset = 5000000LL;
        for (int i = 0; i < 12; ++i) {
            const int64_t t1 = 1000000LL + i * 1000000LL;
            const int64_t midServer = t1 + 1000 + initialOffset;
            QVERIFY(filter.addSample(t1, midServer - 50, midServer + 50, t1 + 2100));
        }

        // Simulate 300s deep sleep where local clock stalled at 13s while server clock advanced +300s.
        const int64_t wakeT1 = 13000000LL;
        const int64_t jumpedOffset = initialOffset + 300000000LL;
        const int64_t wakeServer = wakeT1 + 1000 + jumpedOffset;
        QVERIFY(filter.addSample(wakeT1, wakeServer - 50, wakeServer + 50, wakeT1 + 2100));
        QCOMPARE(filter.sampleCount(), 1);

        const int64_t mappedLocal = filter.serverToLocalUs(wakeT1 + jumpedOffset);
        QVERIFY(qAbs(mappedLocal - wakeT1) < 2000);
    }
};

QTEST_MAIN(ClockSyncTest)
#include "tst_clocksync.moc"
