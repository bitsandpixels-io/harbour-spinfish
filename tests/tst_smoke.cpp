#include <QtTest/QtTest>

#include "AppVersion.h"
#include "app/AppController.h"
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
};

QTEST_MAIN(SmokeTest)
#include "tst_smoke.moc"
