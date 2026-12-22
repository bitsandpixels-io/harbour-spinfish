#include <QtTest/QtTest>

#include "sendspin/NoiseSession.h"

class NoiseSessionTest : public QObject
{
    Q_OBJECT

private slots:
    void handshakeAndTransportAesGcm()
    {
        runRoundTrip(ma::NoiseSession::CipherSuite::AesGcm);
    }

    void handshakeAndTransportChaChaPoly()
    {
        runRoundTrip(ma::NoiseSession::CipherSuite::ChaChaPoly);
    }

    void rejectsMismatchedPsk()
    {
        QByteArray iPriv, iPub, rPriv, rPub;
        QVERIFY(ma::NoiseSession::generateStaticKeyPair(iPriv, iPub));
        QVERIFY(ma::NoiseSession::generateStaticKeyPair(rPriv, rPub));

        const QByteArray pskA(32, 'A');
        const QByteArray pskB(32, 'B');

        ma::NoiseSession init;
        ma::NoiseSession resp;
        QVERIFY(init.initialize(ma::NoiseSession::Role::Initiator,
                                ma::NoiseSession::CipherSuite::AesGcm,
                                iPriv, iPub, rPub, pskA));
        QVERIFY(resp.initialize(ma::NoiseSession::Role::Responder,
                                ma::NoiseSession::CipherSuite::AesGcm,
                                rPriv, rPub, iPub, pskB));

        QByteArray m1, p1, m2, p2;
        QVERIFY(init.createHandshakeMessage1(QByteArray(), m1));
        QVERIFY(resp.processHandshakeMessage1(m1, p1));
        QVERIFY(resp.createHandshakeMessage2(QByteArray(), m2));
        QVERIFY(!init.processHandshakeMessage2(m2, p2));
    }

    void sentinelPskMatchesSpecificationAndRejectsAllZeroPeerKey()
    {
        QCOMPARE(ma::NoiseSession::defaultSentinelPsk().toHex(),
                 QByteArray("1b5e24dbc1aed95fc2a5a338a90c05df44bd10f5ec1f4cd66cbf86272767b9d3"));

        QByteArray iPriv, iPub;
        QVERIFY(ma::NoiseSession::generateStaticKeyPair(iPriv, iPub));
        const QByteArray zeroPub(ma::NoiseSession::kKeySize, '\0');
        const QByteArray psk = ma::NoiseSession::defaultSentinelPsk();

        ma::NoiseSession init;
        QVERIFY(init.initialize(ma::NoiseSession::Role::Initiator,
                                ma::NoiseSession::CipherSuite::AesGcm,
                                iPriv, iPub, zeroPub, psk));
        QByteArray m1;
        QString err;
        QVERIFY(!init.createHandshakeMessage1(QByteArray(), m1, &err));
        QVERIFY(!err.isEmpty());
    }

private:
    void runRoundTrip(ma::NoiseSession::CipherSuite suite)
    {
        QByteArray iPriv, iPub, rPriv, rPub;
        QVERIFY(ma::NoiseSession::generateStaticKeyPair(iPriv, iPub));
        QVERIFY(ma::NoiseSession::generateStaticKeyPair(rPriv, rPub));
        const QByteArray psk = ma::NoiseSession::defaultSentinelPsk();

        ma::NoiseSession init;
        ma::NoiseSession resp;
        QVERIFY(init.initialize(ma::NoiseSession::Role::Initiator, suite, iPriv, iPub, rPub, psk));
        QVERIFY(resp.initialize(ma::NoiseSession::Role::Responder, suite, rPriv, rPub, iPub, psk));

        QByteArray m1, p1, m2, p2;
        QString err;
        QVERIFY2(init.createHandshakeMessage1(QByteArrayLiteral("hello"), m1, &err), qPrintable(err));
        QVERIFY2(resp.processHandshakeMessage1(m1, p1, &err), qPrintable(err));
        QCOMPARE(p1, QByteArrayLiteral("hello"));

        QVERIFY2(resp.createHandshakeMessage2(QByteArrayLiteral("world"), m2, &err), qPrintable(err));
        QVERIFY2(init.processHandshakeMessage2(m2, p2, &err), qPrintable(err));
        QCOMPARE(p2, QByteArrayLiteral("world"));

        QVERIFY(init.isHandshakeComplete());
        QVERIFY(resp.isHandshakeComplete());
        QCOMPARE(init.handshakeHash(), resp.handshakeHash());

        QByteArray ct, pt;
        QVERIFY(init.encryptTransport(QByteArrayLiteral("{\"type\":\"client/hello\"}"), ct, &err));
        QVERIFY(resp.decryptTransport(ct, pt, &err));
        QCOMPARE(pt, QByteArrayLiteral("{\"type\":\"client/hello\"}"));

        QVERIFY(resp.encryptTransport(QByteArrayLiteral("\x04audio-frame"), ct, &err));
        QVERIFY(init.decryptTransport(ct, pt, &err));
        QCOMPARE(pt, QByteArrayLiteral("\x04audio-frame"));
    }
};

QTEST_MAIN(NoiseSessionTest)
#include "tst_noise.moc"
