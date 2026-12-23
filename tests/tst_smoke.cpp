#include <QtTest/QtTest>

#include "AppVersion.h"
#include "app/AppController.h"
#include "app/SecretStore.h"
#include "app/SettingsStore.h"
#include "transport/TlsUtils.h"

#include <QQmlComponent>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QSslCertificate>

class SmokeTest : public QObject
{
    Q_OBJECT

private slots:
    void urlNormalizationAndCleartextChecks()
    {
        QCOMPARE(ma::AppController::normalizeServerUrl(QStringLiteral("192.168.1.5:8095")).toString(),
                 QStringLiteral("http://192.168.1.5:8095"));
        QVERIFY(!ma::AppController::normalizeServerUrl(QStringLiteral("file:///etc/passwd")).isValid());
        QVERIFY(!ma::AppController::normalizeServerUrl(QStringLiteral("http://user:pass@192.168.1.5:8095")).isValid());

        ma::AppController ctrl;
        QVERIFY(!ctrl.isCleartextRemoteUrl(QStringLiteral("http://192.168.1.5:8095")));
        QVERIFY(!ctrl.isCleartextRemoteUrl(QStringLiteral("http://music.local:8095")));
        QVERIFY(!ctrl.isCleartextRemoteUrl(QStringLiteral("https://ma.example.com")));
        QVERIFY(ctrl.isCleartextRemoteUrl(QStringLiteral("http://ma.example.com")));

        const QString sampleRemoteId = QStringLiteral("AAISRMYKKVTXXCEZVKV4ZXHO74");
        QCOMPARE(ma::AppController::normalizeServerUrl(sampleRemoteId).toString(),
                 QStringLiteral("webrtc://") + sampleRemoteId.toLower());
        QVERIFY(ctrl.isValidRemoteId(sampleRemoteId));
        QVERIFY(ctrl.isWebRtcUrl(QStringLiteral("webrtc://") + sampleRemoteId));
        QVERIFY(!ctrl.isCleartextRemoteUrl(QStringLiteral("webrtc://") + sampleRemoteId));

        ma::SettingsStore settings;
        QCOMPARE(settings.signalingUrl(), QStringLiteral("wss://signaling.music-assistant.io/ws"));
    }

    void qmlEngineInstantiatesWithoutSyntaxErrors()
    {
        QQmlEngine engine;
        QQmlComponent comp(&engine);
        comp.setData("import QtQuick 2.6\n"
                     "QtObject {\n"
                     "    property int ok: 1\n"
                     "    property string formatted: Number(12.3).toLocaleString(Qt.locale(), 'f', 1)\n"
                     "}",
                     QUrl());
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> obj(comp.create());
        QVERIFY(obj != nullptr);
        QVERIFY(!obj->property("formatted").toString().isEmpty());
    }

    void tlsFallbackStringsAreNonEmpty()
    {
        QCOMPARE(ma::TlsUtils::formatCertSubject(QSslCertificate()),
                 QStringLiteral("Unknown Certificate"));
    }

    void appVersionMatchesSemver()
    {
        const QString version = QStringLiteral(APP_VERSION);
        const QRegularExpression semverRe(QStringLiteral("^\\d+\\.\\d+\\.\\d+$"));
        QVERIFY2(semverRe.match(version).hasMatch(), qPrintable(version));
        QCOMPARE(version, QStringLiteral("%1.%2.%3")
                              .arg(APP_VERSION_MAJOR)
                              .arg(APP_VERSION_MINOR)
                              .arg(APP_VERSION_PATCH));
    }

    void secretCollectionNameMatchesSqlCipherRules()
    {
        const QString name = QString::fromLatin1(ma::SecretStore::kCollectionName);
        QVERIFY(!name.isEmpty());
        QVERIFY(name.size() <= 31);
        QVERIFY(name != QLatin1String("metadata"));
        QVERIFY(name != QLatin1String("metadata.db"));
        QVERIFY(name.compare(QLatin1String("standalone"), Qt::CaseInsensitive) != 0);
        for (const QChar ch : name) {
            const char c = ch.toLatin1();
            const bool isAsciiAlnum = (c >= '0' && c <= '9')
                                      || (c >= 'A' && c <= 'Z')
                                      || (c >= 'a' && c <= 'z');
            QVERIFY2(isAsciiAlnum, qPrintable(QStringLiteral("Invalid character in collection name: %1").arg(ch)));
        }
    }
};

QTEST_MAIN(SmokeTest)
#include "tst_smoke.moc"
