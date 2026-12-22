#include <QtTest/QtTest>
#include "app/PlatformProbe.h"

class SmokeTest : public QObject
{
    Q_OBJECT

private slots:
    void probeSummaryNonEmpty()
    {
        ma::PlatformProbe probe;
        QVERIFY(!probe.summary().isEmpty());
    }
};

QTEST_MAIN(SmokeTest)
#include "tst_smoke.moc"
