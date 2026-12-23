#include <QtTest/QtTest>

#include "app/SettingsStore.h"
#include "ma/MaClient.h"
#include "sendspin/WebRtcSendspinTransport.h"
#include "transport/DirectWsTransport.h"
#include "transport/MaHttpClient.h"
#include "transport/MaImageProvider.h"
#include "transport/MaTransportRouter.h"
#include "transport/WebRtcSession.h"
#include "transport/WebRtcUtils.h"

#include <QCryptographicHash>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QTemporaryDir>
#include <QWebSocket>
#include <QWebSocketServer>

#include <rtc/rtc.hpp>

#include <memory>

namespace {

QString encodeBase32NoPad(const QByteArray &data)
{
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    QString out;
    quint32 buffer = 0;
    int bitsLeft = 0;
    for (int i = 0; i < data.size(); ++i) {
        buffer = (buffer << 8) | static_cast<quint8>(data.at(i));
        bitsLeft += 8;
        while (bitsLeft >= 5) {
            bitsLeft -= 5;
            out.append(QLatin1Char(kAlphabet[(buffer >> bitsLeft) & 0x1F]));
        }
    }
    if (bitsLeft > 0) {
        out.append(QLatin1Char(kAlphabet[(buffer << (5 - bitsLeft)) & 0x1F]));
    }
    return out;
}

QString remoteIdFromSha256Fingerprint(const QString &colonHex)
{
    QString clean = colonHex;
    clean.remove(QLatin1Char(':'));
    const QByteArray prefix16 = QByteArray::fromHex(clean.toLatin1()).left(16);
    QString b32 = encodeBase32NoPad(prefix16);
    b32.replace(QLatin1Char('2'), QLatin1Char('9'));
    return b32;
}

class SignalingRelay : public QObject
{
    Q_OBJECT

public:
    explicit SignalingRelay(QWebSocket *sock, QObject *parent = nullptr)
        : QObject(parent)
        , m_sock(sock)
    {
    }

public slots:
    void sendJsonText(const QString &text)
    {
        if (m_sock) {
            m_sock->sendTextMessage(text);
        }
    }

private:
    QWebSocket *m_sock = nullptr;
};

} // namespace

class WebRtcTest : public QObject
{
    Q_OBJECT

private slots:
    void remoteIdNormalizationAndDecoding()
    {
        const QByteArray raw16 = QByteArray::fromHex("00112233445566778899aabbccddeeff");
        QString expected = encodeBase32NoPad(raw16);
        expected.replace(QLatin1Char('2'), QLatin1Char('9'));
        QCOMPARE(expected.size(), 26);

        QCOMPARE(ma::WebRtcUtils::normalizeRemoteId(expected), expected);
        QCOMPARE(ma::WebRtcUtils::normalizeRemoteId(expected.toLower()), expected);

        const QString grouped = expected.left(6) + QLatin1Char('-')
                                + expected.mid(6, 6) + QLatin1Char(' ')
                                + expected.mid(12);
        QCOMPARE(ma::WebRtcUtils::normalizeRemoteId(grouped), expected);
        QCOMPARE(ma::WebRtcUtils::normalizeRemoteId(QStringLiteral("webrtc://") + expected), expected);
        QCOMPARE(ma::WebRtcUtils::normalizeRemoteId(QStringLiteral("ma-remote://") + expected), expected);

        QCOMPARE(ma::WebRtcUtils::decodeRemoteIdFingerprint(expected), raw16);
        const QUrl madeUrl = ma::WebRtcUtils::makeWebRtcUrl(expected);
        QCOMPARE(madeUrl.toString(), QStringLiteral("webrtc://") + expected.toLower());
        QCOMPARE(ma::WebRtcUtils::extractRemoteId(madeUrl), expected);

        // Invalid lengths and forbidden Base32/replaced chars ('0', '1', '2', '8')
        QVERIFY(ma::WebRtcUtils::normalizeRemoteId(QStringLiteral("TOO_SHORT")).isEmpty());
        QString withTwo = expected;
        withTwo[0] = QLatin1Char('2');
        QVERIFY(ma::WebRtcUtils::normalizeRemoteId(withTwo).isEmpty());
        QString withZero = expected;
        withZero[0] = QLatin1Char('0');
        QVERIFY(ma::WebRtcUtils::normalizeRemoteId(withZero).isEmpty());
    }

    void sdpFingerprintPinningAndSanitization()
    {
        const QByteArray fpBytes = QByteArray::fromHex(
            "0123456789abcdef0123456789abcdef"
            "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        QString colonFp;
        for (int i = 0; i < fpBytes.size(); ++i) {
            if (i > 0) {
                colonFp.append(QLatin1Char(':'));
            }
            colonFp.append(QString::fromLatin1(fpBytes.mid(i, 1).toHex().toUpper()));
        }
        const QString remoteId = remoteIdFromSha256Fingerprint(colonFp);
        QCOMPARE(remoteId.size(), 26);

        const QString sdpWithMixedAlgs = QStringLiteral(
            "v=0\r\n"
            "o=- 1 2 IN IP4 127.0.0.1\r\n"
            "s=-\r\n"
            "a=fingerprint:sha-512 AA:BB:CC\r\n"
            "a=fingerprint:sha-256 %1\r\n"
            "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n"
            "a=fingerprint:sha-384 11:22:33\r\n"
            "a=fingerprint:sha-256 %1\r\n").arg(colonFp);

        QString sanitized;
        QString err;
        QVERIFY2(ma::WebRtcUtils::verifyAndSanitizeSdp(sdpWithMixedAlgs, remoteId, &sanitized, &err),
                 qPrintable(err));
        QVERIFY(!sanitized.contains(QStringLiteral("sha-512"), Qt::CaseInsensitive));
        QVERIFY(!sanitized.contains(QStringLiteral("sha-384"), Qt::CaseInsensitive));
        QVERIFY(sanitized.contains(QStringLiteral("a=fingerprint:sha-256")));

        // Split-fingerprint attack: first matches, second does not
        QString wrongFp = colonFp;
        wrongFp[0] = (wrongFp[0] == QLatin1Char('F')) ? QLatin1Char('0') : QLatin1Char('F');
        const QString splitAttackSdp = QStringLiteral(
            "v=0\r\n"
            "a=fingerprint:sha-256 %1\r\n"
            "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n"
            "a=fingerprint:sha-256 %2\r\n").arg(colonFp, wrongFp);
        QVERIFY(!ma::WebRtcUtils::verifyAndSanitizeSdp(splitAttackSdp, remoteId, &sanitized, &err));
        QVERIFY(!err.isEmpty());

        // Missing SHA-256 fingerprint
        const QString noSha256 = QStringLiteral("v=0\r\na=fingerprint:sha-512 AA:BB\r\n");
        QVERIFY(!ma::WebRtcUtils::verifyAndSanitizeSdp(noSha256, remoteId, &sanitized, &err));
    }

    void chunkFramingAndReassembly()
    {
        const QByteArray small("{\"hello\":1}");
        const QStringList smallFrames = ma::WebRtcUtils::buildChunkFrames(small, 65536, 1);
        QCOMPARE(smallFrames.size(), 1);
        QCOMPARE(smallFrames.first().toUtf8(), small);

        QByteArray large;
        for (int i = 0; i < 1200; ++i) {
            large.append("zażółć gęślą jaźń 0123456789 ");
        }
        const QStringList frames = ma::WebRtcUtils::buildChunkFrames(large, 4096, 7);
        QVERIFY(frames.size() > 3);

        ma::DataChannelChunkAssembler assembler;
        QString reassembled;
        QString err;
        for (int i = 0; i < frames.size(); ++i) {
            QVERIFY(frames.at(i).toUtf8().size() <= 4096);
            const QJsonObject obj = QJsonDocument::fromJson(frames.at(i).toUtf8()).object();
            QCOMPARE(obj.value(QStringLiteral("type")).toString(), QStringLiteral("__chunk__"));
            const auto status = assembler.processFrame(
                obj.value(QStringLiteral("id")).toInt(),
                obj.value(QStringLiteral("seq")).toInt(),
                obj.value(QStringLiteral("count")).toInt(),
                obj.value(QStringLiteral("b64")).toString(),
                &reassembled,
                &err);
            if (i + 1 < frames.size()) {
                QCOMPARE(status, ma::DataChannelChunkAssembler::Status::Incomplete);
            } else {
                QCOMPARE(status, ma::DataChannelChunkAssembler::Status::Complete);
            }
        }
        QCOMPARE(reassembled.toUtf8(), large);

        // Out-of-order rejection
        QCOMPARE(assembler.processFrame(1, 0, 2, QStringLiteral("AAAA"), &reassembled, &err),
                 ma::DataChannelChunkAssembler::Status::Incomplete);
        QCOMPARE(assembler.processFrame(1, 0, 2, QStringLiteral("AAAA"), &reassembled, &err),
                 ma::DataChannelChunkAssembler::Status::Error);

        // Invalid base64 rejection
        QCOMPARE(assembler.processFrame(2, 0, 1, QStringLiteral("not*b64!"), &reassembled, &err),
                 ma::DataChannelChunkAssembler::Status::Error);
    }

    void loopbackWebRtcSignalingApiHttpProxyAndSendspin()
    {
        QWebSocketServer sigServer(QStringLiteral("MockSignaling"), QWebSocketServer::NonSecureMode);
        QVERIFY(sigServer.listen(QHostAddress::LocalHost, 0));

        QString serverRemoteId;
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString certPath = tempDir.path() + QStringLiteral("/cert.pem");
        const QString keyPath = tempDir.path() + QStringLiteral("/key.pem");

        // Use openssl CLI (available in SDK / Linux) or OpenSSL C API; OpenSSL C API has zero
        // external process dependency. Let's check if `openssl` CLI is in PATH:
        QProcess sslGen;
        sslGen.start(QStringLiteral("openssl"),
                     {QStringLiteral("req"), QStringLiteral("-x509"),
                      QStringLiteral("-newkey"), QStringLiteral("ec"),
                      QStringLiteral("-pkeyopt"), QStringLiteral("ec_paramgen_curve:prime256v1"),
                      QStringLiteral("-keyout"), keyPath,
                      QStringLiteral("-out"), certPath,
                      QStringLiteral("-days"), QStringLiteral("1"),
                      QStringLiteral("-nodes"),
                      QStringLiteral("-subj"), QStringLiteral("/CN=MA-WebRTC-Test")});
        if (!sslGen.waitForFinished(5000) || sslGen.exitCode() != 0) {
            QSKIP("openssl CLI unavailable for generating loopback DTLS test certificate");
        }

        rtc::Configuration pinnedCfg;
        pinnedCfg.certificatePemFile = certPath.toStdString();
        pinnedCfg.keyPemFile = keyPath.toStdString();
        auto serverPc = std::make_shared<rtc::PeerConnection>(pinnedCfg);

        // Extract SHA-256 fingerprint of certPath to compute exact Remote ID
        QFile certFile(certPath);
        QVERIFY(certFile.open(QIODevice::ReadOnly));
        const QList<QSslCertificate> certs = QSslCertificate::fromDevice(&certFile, QSsl::Pem);
        QCOMPARE(certs.size(), 1);
        const QByteArray fp16 = certs.first().digest(QCryptographicHash::Sha256).left(16);
        QString b32 = encodeBase32NoPad(fp16);
        b32.replace(QLatin1Char('2'), QLatin1Char('9'));
        serverRemoteId = b32;
        QCOMPARE(ma::WebRtcUtils::normalizeRemoteId(serverRemoteId), serverRemoteId);

        QWebSocket *clientSigSock = nullptr;
        SignalingRelay *sigRelay = nullptr;
        std::shared_ptr<rtc::DataChannel> serverApiDc;
        std::shared_ptr<rtc::DataChannel> serverProxyDc;
        std::shared_ptr<rtc::DataChannel> serverSendspinDc;
        bool sawAuthLogin = false;
        bool sawAuthToken = false;
        bool sawServerInfo = false;
        bool sawSendspinAuth = false;
        bool sawSendspinPing = false;
        bool rejectSendspinAuthWithClose = false;
        bool rejectSendspinAuthWithError = false;
        int sendspinDirectHelloCount = 0;

        QObject::connect(&sigServer, &QWebSocketServer::newConnection, this, [&]() {
            clientSigSock = sigServer.nextPendingConnection();
            sigRelay = new SignalingRelay(clientSigSock, clientSigSock);
            QObject::connect(clientSigSock, &QWebSocket::textMessageReceived, this,
                             [&](const QString &msg) {
                const QJsonObject obj = QJsonDocument::fromJson(msg.toUtf8()).object();
                const QString type = obj.value(QStringLiteral("type")).toString();
                if (type == QLatin1String("connect-request")) {
                    QJsonObject resp;
                    resp.insert(QStringLiteral("type"), QStringLiteral("connected"));
                    resp.insert(QStringLiteral("remoteId"), serverRemoteId);
                    resp.insert(QStringLiteral("sessionId"), QStringLiteral("sess-1"));
                    resp.insert(QStringLiteral("iceServers"), QJsonArray());
                    clientSigSock->sendTextMessage(
                        QString::fromUtf8(QJsonDocument(resp).toJson(QJsonDocument::Compact)));
                } else if (type == QLatin1String("offer")) {
                    const QJsonObject data = obj.value(QStringLiteral("data")).toObject();
                    const QString sdp = data.value(QStringLiteral("sdp")).toString();
                    // libdatachannel auto-creates and sets the local Answer when auto-negotiation is enabled.
                    serverPc->setRemoteDescription(
                        rtc::Description(sdp.toStdString(), rtc::Description::Type::Offer));
                } else if (type == QLatin1String("ice-candidate")) {
                    const QJsonObject data = obj.value(QStringLiteral("data")).toObject();
                    const QString cand = data.value(QStringLiteral("candidate")).toString();
                    const QString mid = data.value(QStringLiteral("sdpMid")).toString();
                    if (!cand.isEmpty()) {
                        try {
                            serverPc->addRemoteCandidate(
                                rtc::Candidate(cand.toStdString(), mid.toStdString()));
                        } catch (...) {
                        }
                    }
                }
            });
        });

        serverPc->onLocalDescription([&](rtc::Description desc) {
            if (!sigRelay) {
                return;
            }
            QJsonObject data;
            data.insert(QStringLiteral("type"), QString::fromStdString(desc.typeString()));
            data.insert(QStringLiteral("sdp"), QString::fromStdString(desc.generateSdp()));
            QJsonObject msg;
            msg.insert(QStringLiteral("type"), QStringLiteral("answer"));
            msg.insert(QStringLiteral("sessionId"), QStringLiteral("sess-1"));
            msg.insert(QStringLiteral("data"), data);
            QMetaObject::invokeMethod(
                sigRelay,
                "sendJsonText",
                Qt::QueuedConnection,
                Q_ARG(QString, QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact))));
        });

        serverPc->onLocalCandidate([&](rtc::Candidate cand) {
            if (!sigRelay || cand.candidate().empty()) {
                return;
            }
            QJsonObject data;
            data.insert(QStringLiteral("candidate"), QString::fromStdString(cand.candidate()));
            data.insert(QStringLiteral("sdpMid"), QString::fromStdString(cand.mid()));
            QJsonObject msg;
            msg.insert(QStringLiteral("type"), QStringLiteral("ice-candidate"));
            msg.insert(QStringLiteral("sessionId"), QStringLiteral("sess-1"));
            msg.insert(QStringLiteral("data"), data);
            QMetaObject::invokeMethod(
                sigRelay,
                "sendJsonText",
                Qt::QueuedConnection,
                Q_ARG(QString, QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact))));
        });

        serverPc->onDataChannel([&](std::shared_ptr<rtc::DataChannel> dc) {
            const std::string label = dc->label();
            if (label == "ma-api") {
                serverApiDc = dc;
                dc->onMessage([&, dc](rtc::message_variant var) {
                    if (!std::holds_alternative<std::string>(var)) {
                        return;
                    }
                    const QJsonObject req = QJsonDocument::fromJson(
                        QByteArray::fromStdString(std::get<std::string>(var))).object();
                    if (req.value(QStringLiteral("type")).toString() == QLatin1String("http-proxy-request")) {
                        QJsonObject resp;
                        resp.insert(QStringLiteral("type"), QStringLiteral("http-proxy-response"));
                        resp.insert(QStringLiteral("id"), req.value(QStringLiteral("id")).toString());
                        resp.insert(QStringLiteral("status"), 200);
                        resp.insert(QStringLiteral("headers"), QJsonObject());
                        resp.insert(QStringLiteral("body"),
                                    QString::fromLatin1(QByteArray("FALLBACK_PNG").toHex()));
                        dc->send(QJsonDocument(resp).toJson(QJsonDocument::Compact).toStdString());
                        return;
                    }

                    const QString cmd = req.value(QStringLiteral("command")).toString();
                    const QString msgId = req.value(QStringLiteral("message_id")).toString();
                    QJsonObject reply;
                    reply.insert(QStringLiteral("message_id"), msgId);
                    if (cmd == QLatin1String("auth/login")) {
                        sawAuthLogin = true;
                        QJsonObject res;
                        res.insert(QStringLiteral("access_token"), QStringLiteral("tok_webrtc_123"));
                        reply.insert(QStringLiteral("result"), res);
                    } else if (cmd == QLatin1String("auth")) {
                        sawAuthToken = (req.value(QStringLiteral("args")).toObject()
                                            .value(QStringLiteral("token")).toString()
                                        == QLatin1String("tok_webrtc_123"));
                        QJsonObject res;
                        res.insert(QStringLiteral("authenticated"), sawAuthToken);
                        reply.insert(QStringLiteral("result"), res);
                    } else if (cmd == QLatin1String("server/info")) {
                        sawServerInfo = true;
                        QJsonObject res;
                        res.insert(QStringLiteral("schema_version"), 28);
                        res.insert(QStringLiteral("server_version"), QStringLiteral("2.8.0"));
                        res.insert(QStringLiteral("server_id"), QStringLiteral("srv-webrtc-1"));
                        reply.insert(QStringLiteral("result"), res);
                    }
                    dc->send(QJsonDocument(reply).toJson(QJsonDocument::Compact).toStdString());
                });
            } else if (label == "http_proxy") {
                serverProxyDc = dc;
                dc->onMessage([&, dc](rtc::message_variant var) {
                    if (!std::holds_alternative<std::string>(var)) {
                        return;
                    }
                    const QJsonObject req = QJsonDocument::fromJson(
                        QByteArray::fromStdString(std::get<std::string>(var))).object();
                    if (req.value(QStringLiteral("type")).toString() != QLatin1String("http-proxy-request")) {
                        return;
                    }
                    const QByteArray body("BINARY_IMAGE_PAYLOAD");
                    QJsonObject hdr;
                    hdr.insert(QStringLiteral("type"), QStringLiteral("http-proxy-response"));
                    hdr.insert(QStringLiteral("id"), req.value(QStringLiteral("id")).toString());
                    hdr.insert(QStringLiteral("status"), 200);
                    hdr.insert(QStringLiteral("headers"), QJsonObject());
                    hdr.insert(QStringLiteral("size"), body.size());
                    dc->send(QJsonDocument(hdr).toJson(QJsonDocument::Compact).toStdString());
                    dc->send(reinterpret_cast<const rtc::byte *>(body.constData()),
                             static_cast<size_t>(body.size()));
                });
            } else if (label == "sendspin") {
                serverSendspinDc = dc;
                auto sawFirstMsg = std::make_shared<bool>(false);
                dc->onMessage([&, dc, sawFirstMsg](rtc::message_variant var) {
                    if (std::holds_alternative<std::string>(var)) {
                        const QJsonObject obj = QJsonDocument::fromJson(
                            QByteArray::fromStdString(std::get<std::string>(var))).object();
                        const QString msgType = obj.value(QStringLiteral("type")).toString();
                        const bool isFirst = !(*sawFirstMsg);
                        *sawFirstMsg = true;
                        if (msgType == QLatin1String("auth")) {
                            if (rejectSendspinAuthWithError) {
                                dc->send("{\"type\":\"auth_error\",\"message\":\"Invalid token\"}");
                                return;
                            }
                            if (rejectSendspinAuthWithClose) {
                                dc->close();
                                return;
                            }
                            sawSendspinAuth = (obj.value(QStringLiteral("token")).toString()
                                               == QLatin1String("tok_webrtc_123"));
                            dc->send("{\"type\":\"auth_ok\"}");
                        } else if (msgType == QLatin1String("client/hello")) {
                            sawSendspinPing = true;
                            if (rejectSendspinAuthWithClose && isFirst) {
                                ++sendspinDirectHelloCount;
                            }
                            dc->send("{\"type\":\"server/hello\",\"payload\":{}}");
                            const QByteArray binFrame("\x04\x00\x00\x00\x00\x00\x00\x00\x01", 9);
                            dc->send(reinterpret_cast<const rtc::byte *>(binFrame.constData()),
                                     static_cast<size_t>(binFrame.size()));
                        }
                    }
                });
            }
        });

        ma::SettingsStore settings;
        ma::DirectWsTransport wsTransport(&settings);
        ma::WebRtcSession webrtc(&settings);
        webrtc.setSignalingUrl(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(sigServer.serverPort())));

        ma::MaTransportRouter router(&wsTransport, &webrtc);
        ma::MaClient client(&router);

        const QUrl baseUrl = ma::WebRtcUtils::makeWebRtcUrl(serverRemoteId);
        QSignalSpy authSpy(&client, &ma::MaClient::authenticated);
        client.connectAndLogin(baseUrl, QStringLiteral("alice"), QStringLiteral("secret"));

        QTRY_COMPARE_WITH_TIMEOUT(authSpy.count(), 1, 10000);
        QVERIFY(sawAuthLogin);
        QVERIFY(sawAuthToken);
        QVERIFY(sawServerInfo);
        QVERIFY(router.isWebRtcActive());
        QCOMPARE(client.serverVersion(), QStringLiteral("2.8.0"));

        // Wait for http_proxy channel opened automatically upon schema_version receipt
        QTRY_VERIFY_WITH_TIMEOUT(serverProxyDc && serverProxyDc->isOpen(), 5000);

        // Fetch image over dedicated http_proxy channel
        ma::MaHttpClient httpClient(&settings);
        httpClient.setWebRtcSession(&webrtc);
        QByteArray fetchedBytes;
        QString fetchErr;
        bool fetchDone = false;
        const QUrl artUrl = ma::WebRtcUtils::makeWebRtcUrl(serverRemoteId)
                                .resolved(QUrl(QStringLiteral("/imageproxy?path=cover.jpg")));
        httpClient.fetchImage(artUrl,
                              client.accessToken(),
                              baseUrl,
                              [&](const QByteArray &data, const QString &err) {
            fetchedBytes = data;
            fetchErr = err;
            fetchDone = true;
        });
        QTRY_VERIFY_WITH_TIMEOUT(fetchDone, 5000);
        QVERIFY2(fetchErr.isEmpty(), qPrintable(fetchErr));
        QCOMPARE(fetchedBytes, QByteArray("BINARY_IMAGE_PAYLOAD"));

        // Sendspin over WebRTC DataChannel
        ma::WebRtcSendspinTransport sendspinTransport(&webrtc);
        QSignalSpy sendspinConnectedSpy(&sendspinTransport, &ma::ISendspinTransport::connected);
        QSignalSpy sendspinTextSpy(&sendspinTransport, &ma::ISendspinTransport::textReceived);
        QSignalSpy sendspinBinarySpy(&sendspinTransport, &ma::ISendspinTransport::binaryReceived);

        sendspinTransport.connectToEndpoint(baseUrl,
                                            client.accessToken(),
                                            ma::ISendspinTransport::Mode::Proxy);
        QTRY_COMPARE_WITH_TIMEOUT(sendspinConnectedSpy.count(), 1, 5000);
        QVERIFY(sawSendspinAuth);

        sendspinTransport.sendText(QStringLiteral("{\"type\":\"client/hello\",\"payload\":{}}"));
        QTRY_COMPARE_WITH_TIMEOUT(sendspinTextSpy.count(), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(sendspinBinarySpy.count(), 1, 5000);
        QVERIFY(sawSendspinPing);

        sendspinTransport.disconnectFromEndpoint();

        // Fallback when WebRTC gateway bridges "sendspin" directly without auth_ok
        // (closing the channel on unexpected {"type":"auth"} before client/hello).
        rejectSendspinAuthWithClose = true;
        sawSendspinPing = false;
        ma::WebRtcSendspinTransport directBridgeTransport(&webrtc);
        QSignalSpy directConnectedSpy(&directBridgeTransport, &ma::ISendspinTransport::connected);
        QSignalSpy directDisconnectedSpy(&directBridgeTransport, &ma::ISendspinTransport::disconnected);
        QSignalSpy directTextSpy(&directBridgeTransport, &ma::ISendspinTransport::textReceived);
        QSignalSpy directBinarySpy(&directBridgeTransport, &ma::ISendspinTransport::binaryReceived);

        directBridgeTransport.connectToEndpoint(baseUrl,
                                                client.accessToken(),
                                                ma::ISendspinTransport::Mode::Proxy);
        QTRY_COMPARE_WITH_TIMEOUT(directConnectedSpy.count(), 1, 5000);
        QCOMPARE(directDisconnectedSpy.count(), 0);

        directBridgeTransport.sendText(QStringLiteral("{\"type\":\"client/hello\",\"payload\":{}}"));
        QTRY_COMPARE_WITH_TIMEOUT(directTextSpy.count(), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(directBinarySpy.count(), 1, 5000);
        QCOMPARE(sendspinDirectHelloCount, 1);
        QVERIFY(sawSendspinPing);
        directBridgeTransport.disconnectFromEndpoint();

        // Explicit auth_error must NOT fall back to unauthenticated mode.
        rejectSendspinAuthWithClose = false;
        rejectSendspinAuthWithError = true;
        ma::WebRtcSendspinTransport badAuthTransport(&webrtc);
        QSignalSpy badConnectedSpy(&badAuthTransport, &ma::ISendspinTransport::connected);
        QSignalSpy badErrorSpy(&badAuthTransport, &ma::ISendspinTransport::transportError);
        badAuthTransport.connectToEndpoint(baseUrl,
                                           QStringLiteral("wrong_token"),
                                           ma::ISendspinTransport::Mode::Proxy);
        QTRY_COMPARE_WITH_TIMEOUT(badErrorSpy.count(), 1, 5000);
        QCOMPARE(badConnectedSpy.count(), 0);
        QCOMPARE(badAuthTransport.state(), ma::ISendspinTransport::State::Disconnected);

        client.disconnectFromServer();
        serverPc->resetCallbacks();
        serverPc->close();
        sigServer.close();
    }
};

QTEST_MAIN(WebRtcTest)
#include "tst_webrtc.moc"
