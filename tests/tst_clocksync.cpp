#include <QtTest/QtTest>

#include "sendspin/ClockSyncFilter.h"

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
};

QTEST_MAIN(ClockSyncTest)
#include "tst_clocksync.moc"
