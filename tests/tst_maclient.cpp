#include <QtTest/QtTest>

#include "app/AppController.h"
#include "app/SettingsStore.h"
#include "ma/MaClient.h"
#include "transport/IMaImageFetcher.h"
#include "transport/IMaTransport.h"
#include "transport/MaHttpClient.h"
#include "transport/MaImageProvider.h"
#include "transport/MdnsDiscovery.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>

namespace {

class MockTransport : public ma::IMaTransport
{
    Q_OBJECT

public:
    explicit MockTransport(QObject *parent = nullptr)
        : IMaTransport(parent)
    {
    }

    ConnectionState state() const override { return m_state; }

    void connectToServer(const QUrl &wsUrl) override
    {
        lastConnectUrl = wsUrl;
        m_state = ConnectionState::Connecting;
        emit stateChanged(m_state);
    }

    void disconnectFromServer() override
    {
        m_state = ConnectionState::Disconnected;
        emit stateChanged(m_state);
        emit disconnected(QString());
    }

    void haltReconnect() override
    {
        ++haltReconnectCount;
        m_state = ConnectionState::Disconnected;
        emit stateChanged(m_state);
    }

    void sendTextMessage(const QString &message) override
    {
        sentMessages.append(message);
    }

    void simulateConnected()
    {
        m_state = ConnectionState::Connected;
        emit stateChanged(m_state);
        emit connected();
    }

    void simulateMessage(const QJsonObject &obj)
    {
        emit textMessageReceived(QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
    }

    ConnectionState m_state = ConnectionState::Disconnected;
    QUrl lastConnectUrl;
    QStringList sentMessages;
    int haltReconnectCount = 0;
};

class MockImageFetcher : public ma::IMaImageFetcher
{
public:
    void fetchImage(const QUrl &url,
                    const QString &authToken,
                    const QUrl &serverBaseUrl,
                    ImageCallback callback) override
    {
        ++fetchCount;
        lastUrl = url;
        lastToken = authToken;
        lastBaseUrl = serverBaseUrl;
        callback(payload, error);
    }

    int fetchCount = 0;
    QUrl lastUrl;
    QString lastToken;
    QUrl lastBaseUrl;
    QByteArray payload;
    QString error;
};

QByteArray makeTestPng()
{
    QImage img(4, 4, QImage::Format_RGBA8888);
    img.fill(Qt::cyan);
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return bytes;
}

void appendDnsName(QByteArray &pkt, const QString &name)
{
    const QStringList labels = name.split(QLatin1Char('.'), QString::SkipEmptyParts);
    for (const QString &l : labels) {
        const QByteArray u = l.toUtf8();
        pkt.append(static_cast<char>(u.size()));
        pkt.append(u);
    }
    pkt.append('\0');
}

void appendU16(QByteArray &pkt, quint16 v)
{
    pkt.append(static_cast<char>((v >> 8) & 0xFF));
    pkt.append(static_cast<char>(v & 0xFF));
}

void appendU32(QByteArray &pkt, quint32 v)
{
    pkt.append(static_cast<char>((v >> 24) & 0xFF));
    pkt.append(static_cast<char>((v >> 16) & 0xFF));
    pkt.append(static_cast<char>((v >> 8) & 0xFF));
    pkt.append(static_cast<char>(v & 0xFF));
}

} // namespace

class MaClientTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("harbour-spinfish-test"));
        QCoreApplication::setApplicationName(QStringLiteral("harbour-spinfish-test"));
    }

    void buildWebSocketUrl()
    {
        QCOMPARE(ma::MaClient::buildWebSocketUrl(QUrl(QStringLiteral("http://192.168.1.50:8095"))).toString(),
                 QStringLiteral("ws://192.168.1.50:8095/ws"));
        QCOMPARE(ma::MaClient::buildWebSocketUrl(QUrl(QStringLiteral("https://ma.example.com/"))).toString(),
                 QStringLiteral("wss://ma.example.com/ws"));
        QCOMPARE(ma::AppController::normalizeServerUrl(QStringLiteral("192.168.1.10:8095")).toString(),
                 QStringLiteral("http://192.168.1.10:8095"));
    }

    void authAndSchemaSuccess()
    {
        MockTransport transport;
        ma::MaClient client(&transport);
        QSignalSpy authSpy(&client, &ma::MaClient::authenticated);

        client.connectAndAuthenticate(QUrl(QStringLiteral("http://10.0.0.5:8095")),
                                      QStringLiteral("secret-tok"));
        QCOMPARE(transport.lastConnectUrl.toString(), QStringLiteral("ws://10.0.0.5:8095/ws"));

        transport.simulateConnected();
        QCOMPARE(transport.sentMessages.size(), 1);
        const QJsonObject authReq = QJsonDocument::fromJson(transport.sentMessages.at(0).toUtf8()).object();
        QCOMPARE(authReq.value(QStringLiteral("command")).toString(), QStringLiteral("auth"));
        QCOMPARE(authReq.value(QStringLiteral("args")).toObject().value(QStringLiteral("token")).toString(),
                 QStringLiteral("secret-tok"));

        QJsonObject authResp;
        authResp.insert(QStringLiteral("message_id"), authReq.value(QStringLiteral("message_id")));
        authResp.insert(QStringLiteral("result"), QJsonObject{{QStringLiteral("authenticated"), true}});
        transport.simulateMessage(authResp);

        QCOMPARE(transport.sentMessages.size(), 2);
        const QJsonObject infoReq = QJsonDocument::fromJson(transport.sentMessages.at(1).toUtf8()).object();
        QCOMPARE(infoReq.value(QStringLiteral("command")).toString(), QStringLiteral("server/info"));

        QJsonObject infoResp;
        infoResp.insert(QStringLiteral("message_id"), infoReq.value(QStringLiteral("message_id")));
        infoResp.insert(QStringLiteral("result"), QJsonObject{
            {QStringLiteral("schema_version"), 28},
            {QStringLiteral("server_version"), QStringLiteral("2.8.1")},
            {QStringLiteral("server_id"), QStringLiteral("srv-123")}
        });
        transport.simulateMessage(infoResp);

        QCOMPARE(authSpy.count(), 1);
        QCOMPARE(client.state(), ma::MaClient::ClientState::Ready);
        QCOMPARE(client.schemaVersion(), 28);
        QCOMPARE(client.serverVersion(), QStringLiteral("2.8.1"));
        QCOMPARE(client.serverId(), QStringLiteral("srv-123"));
        QCOMPARE(transport.haltReconnectCount, 0);
    }

    void authFailureHaltsReconnect()
    {
        MockTransport transport;
        ma::MaClient client(&transport);
        QSignalSpy failSpy(&client, &ma::MaClient::authenticationFailed);

        client.connectAndAuthenticate(QUrl(QStringLiteral("http://10.0.0.5:8095")),
                                      QStringLiteral("bad-tok"));
        transport.simulateConnected();
        const QJsonObject authReq = QJsonDocument::fromJson(transport.sentMessages.at(0).toUtf8()).object();

        QJsonObject errResp;
        errResp.insert(QStringLiteral("message_id"), authReq.value(QStringLiteral("message_id")));
        errResp.insert(QStringLiteral("error_code"), QStringLiteral("invalid_token"));
        errResp.insert(QStringLiteral("details"), QStringLiteral("Invalid access token"));
        transport.simulateMessage(errResp);

        QCOMPARE(transport.haltReconnectCount, 1);
        QCOMPARE(client.state(), ma::MaClient::ClientState::AuthFailed);
        QCOMPARE(failSpy.count(), 1);
    }

    void oldSchemaRejected()
    {
        MockTransport transport;
        ma::MaClient client(&transport);
        QSignalSpy schemaSpy(&client, &ma::MaClient::schemaTooOld);

        client.connectAndAuthenticate(QUrl(QStringLiteral("http://10.0.0.5:8095")),
                                      QStringLiteral("tok"));
        transport.simulateConnected();
        const QJsonObject authReq = QJsonDocument::fromJson(transport.sentMessages.at(0).toUtf8()).object();
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), authReq.value(QStringLiteral("message_id"))},
            {QStringLiteral("result"), QJsonObject{{QStringLiteral("authenticated"), true}}}
        });

        const QJsonObject infoReq = QJsonDocument::fromJson(transport.sentMessages.at(1).toUtf8()).object();
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), infoReq.value(QStringLiteral("message_id"))},
            {QStringLiteral("result"), QJsonObject{{QStringLiteral("schema_version"), 26}}}
        });

        QCOMPARE(transport.haltReconnectCount, 1);
        QCOMPARE(client.state(), ma::MaClient::ClientState::SchemaUnsupported);
        QCOMPARE(schemaSpy.count(), 1);
        QCOMPARE(schemaSpy.at(0).at(0).toInt(), 26);
        QCOMPARE(schemaSpy.at(0).at(1).toInt(), 28);
    }

    void rpcCorrelationAndEvents()
    {
        MockTransport transport;
        ma::MaClient client(&transport);
        transport.simulateConnected();
        // Complete auth + info.
        const QJsonObject authReq = QJsonDocument::fromJson(transport.sentMessages.at(0).toUtf8()).object();
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), authReq.value(QStringLiteral("message_id"))},
            {QStringLiteral("result"), QJsonObject{{QStringLiteral("authenticated"), true}}}
        });
        const QJsonObject infoReq = QJsonDocument::fromJson(transport.sentMessages.at(1).toUtf8()).object();
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), infoReq.value(QStringLiteral("message_id"))},
            {QStringLiteral("result"), QJsonObject{{QStringLiteral("schema_version"), 28}}}
        });

        QString res1;
        QString err2;
        const QString id1 = client.sendCommand(QStringLiteral("players/all"), QJsonObject(),
                                               [&](const QJsonValue &r, const QString &e) {
            Q_UNUSED(e)
            res1 = r.toString();
        });
        const QString id2 = client.sendCommand(QStringLiteral("music/search"), QJsonObject(),
                                               [&](const QJsonValue &r, const QString &e) {
            Q_UNUSED(r)
            err2 = e;
        });

        // Resolve second before first.
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), id2},
            {QStringLiteral("error_code"), 500},
            {QStringLiteral("details"), QStringLiteral("Search error")}
        });
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), id1},
            {QStringLiteral("result"), QStringLiteral("ok-players")}
        });

        QCOMPARE(res1, QStringLiteral("ok-players"));
        QCOMPARE(err2, QStringLiteral("Search error"));

        QSignalSpy playerSpy(&client, &ma::MaClient::playerUpdated);
        QSignalSpy queueSpy(&client, &ma::MaClient::queueUpdated);
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("event"), QStringLiteral("player_updated")},
            {QStringLiteral("object_id"), QStringLiteral("p1")},
            {QStringLiteral("data"), QJsonObject{{QStringLiteral("player_id"), QStringLiteral("p1")}}}
        });
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("event"), QStringLiteral("queue_updated")},
            {QStringLiteral("object_id"), QStringLiteral("q1")},
            {QStringLiteral("data"), QJsonObject{{QStringLiteral("queue_id"), QStringLiteral("q1")}}}
        });
        QCOMPARE(playerSpy.count(), 1);
        QCOMPARE(queueSpy.count(), 1);
    }

    void imageProviderCachesToDisk()
    {
        MockImageFetcher fetcher;
        fetcher.payload = makeTestPng();

        ma::MaImageProvider provider(&fetcher);
        provider.clearCache();
        provider.setServerConfig(QUrl(QStringLiteral("http://192.168.1.20:8095")),
                                 QStringLiteral("tok-123"));

        const QString artSpec = QStringLiteral("/imageproxy?path=abc");
        QQuickImageResponse *resp1 = provider.requestImageResponse(
            QString::fromUtf8(QUrl::toPercentEncoding(artSpec)), QSize(128, 128));
        QVERIFY(resp1 != nullptr);
        QSignalSpy spy1(resp1, &QQuickImageResponse::finished);
        if (spy1.isEmpty()) {
            QVERIFY(spy1.wait(2000));
        }
        QVERIFY(resp1->errorString().isEmpty());
        std::unique_ptr<QQuickTextureFactory> tex1(resp1->textureFactory());
        QVERIFY(tex1 != nullptr);
        QCOMPARE(fetcher.fetchCount, 1);
        QCOMPARE(fetcher.lastToken, QStringLiteral("tok-123"));
        resp1->deleteLater();

        // Cache hit on second request with size=128 query already normalized.
        QQuickImageResponse *resp2 = provider.requestImageResponse(
            QString::fromUtf8(QUrl::toPercentEncoding(QStringLiteral("/imageproxy?path=abc&size=128"))),
            QSize(128, 128));
        QSignalSpy spy2(resp2, &QQuickImageResponse::finished);
        if (spy2.isEmpty()) {
            QVERIFY(spy2.wait(2000));
        }
        std::unique_ptr<QQuickTextureFactory> tex2(resp2->textureFactory());
        QVERIFY(tex2 != nullptr);
        QCOMPARE(fetcher.fetchCount, 1);
        resp2->deleteLater();

        const QString localUrl = provider.cachedFilePath(QStringLiteral("/imageproxy?path=abc&size=128"));
        QVERIFY(localUrl.startsWith(QStringLiteral("file://")));
        QVERIFY(provider.cacheUsageBytes() > 0);
        provider.clearCache();
        QCOMPARE(provider.cacheUsageBytes(), qint64(0));
    }

    void imageProviderDeduplicatesConcurrentInFlightFetches()
    {
        class AsyncImageFetcher : public ma::IMaImageFetcher
        {
        public:
            void fetchImage(const QUrl &,
                            const QString &,
                            const QUrl &,
                            ImageCallback callback) override
            {
                ++fetchCount;
                pendingCallbacks.append(std::move(callback));
            }
            int fetchCount = 0;
            QList<ImageCallback> pendingCallbacks;
        };

        AsyncImageFetcher fetcher;
        ma::MaImageProvider provider(&fetcher);
        provider.clearCache();
        provider.setServerConfig(QUrl(QStringLiteral("http://192.168.1.20:8095")),
                                 QStringLiteral("tok-123"));

        const QString encodedSpec = QString::fromUtf8(
            QUrl::toPercentEncoding(QStringLiteral("/imageproxy?path=concurrent")));
        QQuickImageResponse *resp1 = provider.requestImageResponse(encodedSpec, QSize(128, 128));
        QQuickImageResponse *resp2 = provider.requestImageResponse(encodedSpec, QSize(128, 128));
        QString prefetchedUrl;
        provider.prefetchArtwork(QStringLiteral("/imageproxy?path=concurrent&size=128"),
                                 [&](const QString &url) { prefetchedUrl = url; });

        // All 3 concurrent requests for the same canonical URL must coalesce into 1 network fetch.
        QCOMPARE(fetcher.fetchCount, 1);
        QCOMPARE(fetcher.pendingCallbacks.size(), 1);

        QSignalSpy spy1(resp1, &QQuickImageResponse::finished);
        QSignalSpy spy2(resp2, &QQuickImageResponse::finished);
        fetcher.pendingCallbacks.first()(makeTestPng(), QString());

        if (spy1.isEmpty()) QVERIFY(spy1.wait(2000));
        if (spy2.isEmpty()) QVERIFY(spy2.wait(2000));
        QTRY_VERIFY_WITH_TIMEOUT(prefetchedUrl.startsWith(QStringLiteral("file://")), 2000);
        QVERIFY(resp1->errorString().isEmpty());
        QVERIFY(resp2->errorString().isEmpty());
        resp1->deleteLater();
        resp2->deleteLater();
        provider.clearCache();
    }

    void rpcSingleShotDeadlineExpirations()
    {
        MockTransport transport;
        ma::MaClient client(&transport);
        transport.simulateConnected();
        const QJsonObject authReq = QJsonDocument::fromJson(transport.sentMessages.at(0).toUtf8()).object();
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), authReq.value(QStringLiteral("message_id"))},
            {QStringLiteral("result"), QJsonObject{{QStringLiteral("authenticated"), true}}}
        });
        const QJsonObject infoReq = QJsonDocument::fromJson(transport.sentMessages.at(1).toUtf8()).object();
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), infoReq.value(QStringLiteral("message_id"))},
            {QStringLiteral("result"), QJsonObject{{QStringLiteral("schema_version"), 28}}}
        });

        QString errFast;
        QString resSlow;
        client.sendCommand(QStringLiteral("fast/cmd"), QJsonObject(),
                           [&](const QJsonValue &, const QString &e) { errFast = e; },
                           1000);
        const QString slowId = client.sendCommand(
            QStringLiteral("slow/cmd"), QJsonObject(),
            [&](const QJsonValue &r, const QString &) { resSlow = r.toString(); },
            4000);

        QTRY_VERIFY_WITH_TIMEOUT(!errFast.isEmpty(), 2000);
        QVERIFY(resSlow.isEmpty());

        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), slowId},
            {QStringLiteral("result"), QStringLiteral("slow-ok")}
        });
        QCOMPARE(resSlow, QStringLiteral("slow-ok"));
    }

    void mdnsParsesCompressedDnsSdPacket()
    {
        QByteArray pkt;
        appendU16(pkt, 0);      // ID
        appendU16(pkt, 0x8400); // Response + AA
        appendU16(pkt, 0);      // QD
        appendU16(pkt, 4);      // ANCOUNT = 4 (PTR, SRV, TXT, A)
        appendU16(pkt, 0);      // NS
        appendU16(pkt, 0);      // AR

        // 1) PTR _mass._tcp.local -> HomeMA._mass._tcp.local
        const int serviceNameOffset = pkt.size();
        appendDnsName(pkt, QStringLiteral("_mass._tcp.local"));
        appendU16(pkt, 12); // PTR
        appendU16(pkt, 1);  // IN
        appendU32(pkt, 120);
        const QByteArray instanceLabel = QByteArrayLiteral("\x06HomeMA");
        appendU16(pkt, static_cast<quint16>(instanceLabel.size() + 2));
        const int instanceNameOffset = pkt.size();
        pkt.append(instanceLabel);
        appendU16(pkt, static_cast<quint16>(0xC000 | serviceNameOffset));

        // 2) SRV (compressed instance name) -> ma-host.local:8095
        appendU16(pkt, static_cast<quint16>(0xC000 | instanceNameOffset));
        appendU16(pkt, 33); // SRV
        appendU16(pkt, 1);
        appendU32(pkt, 120);
        QByteArray srvData;
        appendU16(srvData, 0);
        appendU16(srvData, 0);
        appendU16(srvData, 8095);
        const int targetOffset = pkt.size() + 2 + srvData.size();
        appendDnsName(srvData, QStringLiteral("ma-host.local"));
        appendU16(pkt, static_cast<quint16>(srvData.size()));
        pkt.append(srvData);

        // 3) TXT (compressed instance name) -> server_name=Living Room MA
        appendU16(pkt, static_cast<quint16>(0xC000 | instanceNameOffset));
        appendU16(pkt, 16); // TXT
        appendU16(pkt, 1);
        appendU32(pkt, 120);
        const QByteArray kv = QByteArrayLiteral("server_name=Living Room MA");
        appendU16(pkt, static_cast<quint16>(kv.size() + 1));
        pkt.append(static_cast<char>(kv.size()));
        pkt.append(kv);

        // 4) A (compressed target name) -> 192.168.1.42
        appendU16(pkt, static_cast<quint16>(0xC000 | targetOffset));
        appendU16(pkt, 1); // A
        appendU16(pkt, 1);
        appendU32(pkt, 120);
        appendU16(pkt, 4);
        pkt.append(static_cast<char>(192));
        pkt.append(static_cast<char>(168));
        pkt.append(static_cast<char>(1));
        pkt.append(static_cast<char>(42));

        ma::MdnsDiscovery discovery;
        discovery.processDatagram(pkt);
        const QVariantList servers = discovery.servers();
        QCOMPARE(servers.size(), 1);
        const QVariantMap srv = servers.at(0).toMap();
        QCOMPARE(srv.value(QStringLiteral("name")).toString(), QStringLiteral("Living Room MA"));
        QCOMPARE(srv.value(QStringLiteral("url")).toString(), QStringLiteral("http://192.168.1.42:8095"));
        QCOMPARE(srv.value(QStringLiteral("port")).toInt(), 8095);
    }

    void mdnsDeduplicatesMassAndSendspinForSameServer()
    {
        auto buildPacket = [](const QString &serviceType,
                              const QString &instanceLabel,
                              const QString &targetHost,
                              quint16 port,
                              const QList<QByteArray> &txtEntries,
                              quint8 lastOctet) {
            QByteArray pkt;
            appendU16(pkt, 0);
            appendU16(pkt, 0x8400);
            appendU16(pkt, 0);
            appendU16(pkt, 4);
            appendU16(pkt, 0);
            appendU16(pkt, 0);

            const QString instanceFull = instanceLabel + QLatin1Char('.') + serviceType;

            // PTR
            appendDnsName(pkt, serviceType);
            appendU16(pkt, 12);
            appendU16(pkt, 1);
            appendU32(pkt, 120);
            QByteArray ptrData;
            appendDnsName(ptrData, instanceFull);
            appendU16(pkt, static_cast<quint16>(ptrData.size()));
            pkt.append(ptrData);

            // SRV
            appendDnsName(pkt, instanceFull);
            appendU16(pkt, 33);
            appendU16(pkt, 1);
            appendU32(pkt, 120);
            QByteArray srvData;
            appendU16(srvData, 0);
            appendU16(srvData, 0);
            appendU16(srvData, port);
            appendDnsName(srvData, targetHost);
            appendU16(pkt, static_cast<quint16>(srvData.size()));
            pkt.append(srvData);

            // TXT
            appendDnsName(pkt, instanceFull);
            appendU16(pkt, 16);
            appendU16(pkt, 1);
            appendU32(pkt, 120);
            QByteArray txtData;
            for (const QByteArray &kv : txtEntries) {
                txtData.append(static_cast<char>(kv.size()));
                txtData.append(kv);
            }
            appendU16(pkt, static_cast<quint16>(txtData.size()));
            pkt.append(txtData);

            // A
            appendDnsName(pkt, targetHost);
            appendU16(pkt, 1);
            appendU16(pkt, 1);
            appendU32(pkt, 120);
            appendU16(pkt, 4);
            pkt.append(static_cast<char>(192));
            pkt.append(static_cast<char>(168));
            pkt.append(static_cast<char>(0));
            pkt.append(static_cast<char>(lastOctet));

            return pkt;
        };

        ma::MdnsDiscovery discovery;

        // 1) _sendspin-server arrives first on 192.168.0.82:8927
        discovery.processDatagram(buildPacket(
            QStringLiteral("_sendspin-server._tcp.local"),
            QStringLiteral("sendspin-inst"),
            QStringLiteral("musicassistant.local"),
            8927,
            {QByteArrayLiteral("name=Music Assistant (d5369777)"),
             QByteArrayLiteral("path=/sendspin")},
            82));
        QCOMPARE(discovery.servers().size(), 1);
        QCOMPARE(discovery.servers().at(0).toMap().value(QStringLiteral("serviceType")).toString(),
                 QStringLiteral("_sendspin-server._tcp.local"));

        // 2) _mass arrives for the same server -> replaces/deduplicates to 1 entry
        discovery.processDatagram(buildPacket(
            QStringLiteral("_mass._tcp.local"),
            QStringLiteral("2b0d0708e14c453b9a64293d8f1cc0b0"),
            QStringLiteral("musicassistant.local"),
            8095,
            {QByteArrayLiteral("server_id=2b0d0708e14c453b9a64293d8f1cc0b0"),
             QByteArrayLiteral("server_version=2.11.0"),
             QByteArrayLiteral("base_url=http://192.168.0.82:8095"),
             QByteArrayLiteral("name=Music Assistant (d5369777)")},
            82));
        QCOMPARE(discovery.servers().size(), 1);
        const QVariantMap srv = discovery.servers().at(0).toMap();
        QCOMPARE(srv.value(QStringLiteral("serviceType")).toString(), QStringLiteral("_mass._tcp.local"));
        QCOMPARE(srv.value(QStringLiteral("url")).toString(), QStringLiteral("http://192.168.0.82:8095"));
        QCOMPARE(srv.value(QStringLiteral("version")).toString(), QStringLiteral("2.11.0"));
        QCOMPARE(srv.value(QStringLiteral("serverId")).toString(), QStringLiteral("2b0d0708e14c453b9a64293d8f1cc0b0"));

        // 3) A separate standalone _sendspin-server on another host is still listed
        discovery.processDatagram(buildPacket(
            QStringLiteral("_sendspin-server._tcp.local"),
            QStringLiteral("other-inst"),
            QStringLiteral("other-ma.local"),
            8927,
            {QByteArrayLiteral("name=Other MA")},
            99));
        QCOMPARE(discovery.servers().size(), 2);
    }

    void httpLoginSendsBuiltinProviderCredentials()
    {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        QByteArray capturedRequest;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
            QTcpSocket *sock = server.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &capturedRequest]() {
                capturedRequest.append(sock->readAll());
                const int headerEnd = capturedRequest.indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }
                const QByteArray headers = capturedRequest.left(headerEnd);
                int contentLength = 0;
                for (const QByteArray &line : headers.split('\n')) {
                    const QByteArray lower = line.trimmed().toLower();
                    if (lower.startsWith("content-length:")) {
                        contentLength = lower.mid(15).trimmed().toInt();
                    }
                }
                const QByteArray body = capturedRequest.mid(headerEnd + 4);
                if (body.size() < contentLength) {
                    return;
                }

                const QJsonDocument reqDoc = QJsonDocument::fromJson(body);
                const QJsonObject reqObj = reqDoc.object();
                const QJsonObject creds = reqObj.value(QStringLiteral("credentials")).toObject();

                QByteArray respBody;
                QByteArray statusLine = "HTTP/1.1 200 OK\r\n";
                const QString expectedUser = QStringLiteral("alice");
                const QString expectedPass = QStringLiteral("p@ss.w0rd#1");
                if (reqObj.value(QStringLiteral("provider_id")).toString() == QLatin1String("builtin")
                    && creds.value(QStringLiteral("username")).toString() == expectedUser
                    && creds.value(QStringLiteral("password")).toString() == expectedPass) {
                    respBody = QByteArrayLiteral("{\"token\":\"jwt-token-xyz\"}");
                } else {
                    statusLine = "HTTP/1.1 400 Bad Request\r\n";
                    respBody = QByteArrayLiteral("{\"error\":\"Username and password are missing\"}");
                }

                QByteArray resp = statusLine
                    + "Content-Type: application/json\r\n"
                    + "Content-Length: " + QByteArray::number(respBody.size()) + "\r\n"
                    + "Connection: close\r\n\r\n"
                    + respBody;
                sock->write(resp);
                sock->disconnectFromHost();
            });
        });

        ma::SettingsStore settings;
        ma::MaHttpClient client(&settings);

        bool done = false;
        QString gotToken;
        QString gotError;
        const QUrl baseUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
        client.login(baseUrl, QStringLiteral("alice"), QStringLiteral("p@ss.w0rd#1"),
                     [&](const QString &token, const QString &error) {
            gotToken = token;
            gotError = error;
            done = true;
        });

        QTRY_VERIFY_WITH_TIMEOUT(done, 3000);
        QVERIFY(gotError.isEmpty());
        QCOMPARE(gotToken, QStringLiteral("jwt-token-xyz"));

        const int headerEnd = capturedRequest.indexOf("\r\n\r\n");
        QVERIFY(headerEnd > 0);
        const QByteArray requestLine = capturedRequest.left(capturedRequest.indexOf("\r\n"));
        QVERIFY(requestLine.startsWith("POST /auth/login "));
        const QJsonObject sentJson = QJsonDocument::fromJson(capturedRequest.mid(headerEnd + 4)).object();
        QCOMPARE(sentJson.value(QStringLiteral("provider_id")).toString(), QStringLiteral("builtin"));
        QCOMPARE(sentJson.value(QStringLiteral("device_name")).toString(),
                 QStringLiteral("harbour-spinfish"));
        const QJsonObject sentCreds = sentJson.value(QStringLiteral("credentials")).toObject();
        QCOMPARE(sentCreds.value(QStringLiteral("username")).toString(), QStringLiteral("alice"));
        QCOMPARE(sentCreds.value(QStringLiteral("password")).toString(), QStringLiteral("p@ss.w0rd#1"));
    }

    void securityOriginSchemeSsrfAndMdnsPhishingChecks()
    {
        // REM-10: Scheme-aware same-origin check
        QVERIFY(ma::MaHttpClient::isSameServerOrigin(
            QUrl(QStringLiteral("https://ma.local:8095/imageproxy?x=1")),
            QUrl(QStringLiteral("https://ma.local:8095"))));
        QVERIFY(!ma::MaHttpClient::isSameServerOrigin(
            QUrl(QStringLiteral("http://ma.local:8095/imageproxy?x=1")),
            QUrl(QStringLiteral("https://ma.local:8095"))));

        // REM-11: MaImageProvider rejects non-HTTP(S) schemes (SSRF prevention)
        MockImageFetcher fetcher;
        ma::MaImageProvider provider(&fetcher);
        provider.setServerConfig(QUrl(QStringLiteral("https://ma.local:8095")), QStringLiteral("tok"));
        QVERIFY(!provider.resolveArtworkUrl(QStringLiteral("file:///etc/passwd"), QSize(128, 128)).isValid());
        QVERIFY(!provider.resolveArtworkUrl(QStringLiteral("ftp://ma.local/cover.jpg"), QSize(128, 128)).isValid());

        // REM-11: MdnsDiscovery ignores external phishing base_url TXT entries
        ma::MdnsDiscovery mdns;
        QByteArray pkt;
        pkt.append(QByteArray::fromHex("000084000000000300000000"));
        appendDnsName(pkt, QStringLiteral("_mass._tcp.local"));
        pkt.append(QByteArray::fromHex("000c000100000078"));
        QByteArray rdata;
        appendDnsName(rdata, QStringLiteral("EvilMA._mass._tcp.local"));
        pkt.append(static_cast<char>((rdata.size() >> 8) & 0xFF));
        pkt.append(static_cast<char>(rdata.size() & 0xFF));
        pkt.append(rdata);

        appendDnsName(pkt, QStringLiteral("EvilMA._mass._tcp.local"));
        pkt.append(QByteArray::fromHex("0021000100000078"));
        QByteArray srv;
        srv.append(QByteArray::fromHex("000000001f9f"));
        appendDnsName(srv, QStringLiteral("evilhost.local"));
        pkt.append(static_cast<char>((srv.size() >> 8) & 0xFF));
        pkt.append(static_cast<char>(srv.size() & 0xFF));
        pkt.append(srv);

        appendDnsName(pkt, QStringLiteral("EvilMA._mass._tcp.local"));
        pkt.append(QByteArray::fromHex("0010000100000078"));
        const QByteArray txtEntry("base_url=https://evil.example:8443");
        pkt.append(static_cast<char>((txtEntry.size() + 1) >> 8));
        pkt.append(static_cast<char>((txtEntry.size() + 1) & 0xFF));
        pkt.append(static_cast<char>(txtEntry.size()));
        pkt.append(txtEntry);

        mdns.processDatagram(pkt);
        QCOMPARE(mdns.servers().size(), 1);
        const QString resolvedUrl = mdns.servers().first().toMap().value(QStringLiteral("url")).toString();
        QVERIFY(!resolvedUrl.contains(QStringLiteral("evil.example")));
        QVERIFY(resolvedUrl.contains(QStringLiteral("evilhost.local")));
    }

    void serverInfoFailureDisconnectsTransportAndLogoutClearsToken()
    {
        MockTransport transport;
        ma::MaClient client(&transport);
        client.connectAndAuthenticate(QUrl(QStringLiteral("http://ma.local:8095")),
                                      QStringLiteral("secret-tok"));
        transport.simulateConnected();
        const QJsonObject authCmd = QJsonDocument::fromJson(transport.sentMessages.last().toUtf8()).object();
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), authCmd.value(QStringLiteral("message_id"))},
            {QStringLiteral("result"), QJsonObject{{QStringLiteral("authenticated"), true}}}
        });

        const QJsonObject infoCmd = QJsonDocument::fromJson(transport.sentMessages.last().toUtf8()).object();
        QCOMPARE(infoCmd.value(QStringLiteral("command")).toString(), QStringLiteral("server/info"));
        transport.simulateMessage(QJsonObject{
            {QStringLiteral("message_id"), infoCmd.value(QStringLiteral("message_id"))},
            {QStringLiteral("error_code"), 500},
            {QStringLiteral("details"), QStringLiteral("Internal error")}
        });
        QCOMPARE(transport.state(), ma::IMaTransport::ConnectionState::Disconnected);
        QCOMPARE(client.state(), ma::MaClient::ClientState::Disconnected);

        client.disconnectFromServer();
        QVERIFY(client.accessToken().isEmpty());
    }

    void mdnsIgnoresUnrelatedServicesAndValidatesSenderAddresses()
    {
        ma::MdnsDiscovery discovery;

        // Flood with more than kMaxCachedRecords unrelated SRV/TXT/A records.
        for (int i = 0; i < ma::MdnsDiscovery::kMaxCachedRecords + 20; ++i) {
            QByteArray noise;
            appendU16(noise, 0);
            appendU16(noise, 0x8400);
            appendU16(noise, 0);
            appendU16(noise, 3);
            appendU16(noise, 0);
            appendU16(noise, 0);

            const QString inst = QStringLiteral("device-%1._airplay._tcp.local").arg(i);
            const QString host = QStringLiteral("device-%1.local").arg(i);

            appendDnsName(noise, inst);
            appendU16(noise, 33); // SRV
            appendU16(noise, 1);
            appendU32(noise, 120);
            QByteArray srv;
            appendU16(srv, 0);
            appendU16(srv, 0);
            appendU16(srv, 7000);
            appendDnsName(srv, host);
            appendU16(noise, static_cast<quint16>(srv.size()));
            noise.append(srv);

            appendDnsName(noise, inst);
            appendU16(noise, 16); // TXT
            appendU16(noise, 1);
            appendU32(noise, 120);
            const QByteArray txtEntry("model=AppleTV");
            appendU16(noise, static_cast<quint16>(txtEntry.size() + 1));
            noise.append(static_cast<char>(txtEntry.size()));
            noise.append(txtEntry);

            appendDnsName(noise, host);
            appendU16(noise, 1); // A
            appendU16(noise, 1);
            appendU32(noise, 120);
            appendU16(noise, 4);
            noise.append(static_cast<char>(192));
            noise.append(static_cast<char>(168));
            noise.append(static_cast<char>(1));
            noise.append(static_cast<char>((i % 200) + 10));

            discovery.processDatagram(noise);
        }
        QCOMPARE(discovery.servers().size(), 0);

        // Music Assistant server arriving after unrelated mDNS flood is still discovered.
        QByteArray maPkt;
        appendU16(maPkt, 0);
        appendU16(maPkt, 0x8400);
        appendU16(maPkt, 0);
        appendU16(maPkt, 4);
        appendU16(maPkt, 0);
        appendU16(maPkt, 0);

        const QString maInst = QStringLiteral("ma-inst._mass._tcp.local");
        const QString maHost = QStringLiteral("musicassistant.local");

        appendDnsName(maPkt, QStringLiteral("_mass._tcp.local"));
        appendU16(maPkt, 12);
        appendU16(maPkt, 1);
        appendU32(maPkt, 120);
        QByteArray ptr;
        appendDnsName(ptr, maInst);
        appendU16(maPkt, static_cast<quint16>(ptr.size()));
        maPkt.append(ptr);

        appendDnsName(maPkt, maInst);
        appendU16(maPkt, 33);
        appendU16(maPkt, 1);
        appendU32(maPkt, 120);
        QByteArray srv;
        appendU16(srv, 0);
        appendU16(srv, 0);
        appendU16(srv, 8095);
        appendDnsName(srv, maHost);
        appendU16(maPkt, static_cast<quint16>(srv.size()));
        maPkt.append(srv);

        appendDnsName(maPkt, maInst);
        appendU16(maPkt, 16);
        appendU16(maPkt, 1);
        appendU32(maPkt, 120);
        const QByteArray txtEntry("name=Home MA");
        appendU16(maPkt, static_cast<quint16>(txtEntry.size() + 1));
        maPkt.append(static_cast<char>(txtEntry.size()));
        maPkt.append(txtEntry);

        appendDnsName(maPkt, maHost);
        appendU16(maPkt, 1);
        appendU16(maPkt, 1);
        appendU32(maPkt, 120);
        appendU16(maPkt, 4);
        maPkt.append(static_cast<char>(192));
        maPkt.append(static_cast<char>(168));
        maPkt.append(static_cast<char>(0));
        maPkt.append(static_cast<char>(82));

        discovery.processDatagram(maPkt);
        QCOMPARE(discovery.servers().size(), 1);
        QCOMPARE(discovery.servers().first().toMap().value(QStringLiteral("url")).toString(),
                 QStringLiteral("http://192.168.0.82:8095"));

        // Sender validation accepts loopback, private LAN, and IPv4-mapped private IPv6,
        // while rejecting null and public internet addresses.
        QVERIFY(ma::MdnsDiscovery::isSenderOnLocalSubnet(QHostAddress::LocalHost));
        QVERIFY(ma::MdnsDiscovery::isSenderOnLocalSubnet(QHostAddress(QStringLiteral("192.168.0.82"))));
        QVERIFY(ma::MdnsDiscovery::isSenderOnLocalSubnet(QHostAddress(QStringLiteral("10.0.2.2"))));
        QVERIFY(ma::MdnsDiscovery::isSenderOnLocalSubnet(QHostAddress(QStringLiteral("::ffff:192.168.0.82"))));
        QVERIFY(ma::MdnsDiscovery::isSenderOnLocalSubnet(QHostAddress(QStringLiteral("fe80::1"))));
        QVERIFY(!ma::MdnsDiscovery::isSenderOnLocalSubnet(QHostAddress()));
        QVERIFY(!ma::MdnsDiscovery::isSenderOnLocalSubnet(QHostAddress(QStringLiteral("8.8.8.8"))));
    }
};

QTEST_MAIN(MaClientTest)
#include "tst_maclient.moc"
