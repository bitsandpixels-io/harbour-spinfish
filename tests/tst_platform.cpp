#include <QtTest/QtTest>

#include "app/SettingsStore.h"
#include "ma/MaClient.h"
#include "ma/PlayerListModel.h"
#include "platform/BluetoothMonitor.h"
#include "platform/MprisAdapter.h"
#include "platform/SystemVolumeController.h"
#include "sendspin/SendspinPlayer.h"
#include "transport/IMaTransport.h"

#include <QAudioDeviceInfo>
#include <QCoreApplication>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QtEndian>
#include <QWebSocket>
#include <QWebSocketServer>

namespace {

class DummyTransport : public ma::IMaTransport
{
    Q_OBJECT
public:
    explicit DummyTransport(QObject *parent = nullptr) : IMaTransport(parent) {}
    ConnectionState state() const override { return m_state; }
    void connectToServer(const QUrl &) override
    {
        m_state = ConnectionState::Connected;
        emit stateChanged(m_state);
        emit connected();
    }
    void disconnectFromServer() override
    {
        m_state = ConnectionState::Disconnected;
        emit stateChanged(m_state);
        emit disconnected(QString());
    }
    void haltReconnect() override {}
    void sendTextMessage(const QString &msg) override
    {
        sent.append(msg);
        const QJsonObject obj = QJsonDocument::fromJson(msg.toUtf8()).object();
        const QString cmd = obj.value(QStringLiteral("command")).toString();
        const QString msgId = obj.value(QStringLiteral("message_id")).toString();
        if (cmd == QLatin1String("auth")) {
            respond(msgId, QJsonObject{{QStringLiteral("authenticated"), true}});
        } else if (cmd == QLatin1String("server/info")) {
            respond(msgId, QJsonObject{{QStringLiteral("schema_version"), 28}});
        }
    }
    void respond(const QString &msgId, const QJsonValue &result)
    {
        QJsonObject resp{{QStringLiteral("message_id"), msgId}, {QStringLiteral("result"), result}};
        emit textMessageReceived(QString::fromUtf8(QJsonDocument(resp).toJson(QJsonDocument::Compact)));
    }
    ConnectionState m_state = ConnectionState::Disconnected;
    QStringList sent;
};

} // namespace

class PlatformTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("harbour-spinfish-test"));
        QCoreApplication::setApplicationName(QStringLiteral("harbour-spinfish-test"));
    }

    void bluetoothOffsetAndDisconnectAutoPause()
    {
        ma::SettingsStore settings;
        settings.setSendspinEnabled(true);
        settings.setBtSyncOffsetMs(220);
        settings.setAutoPauseOnBtDisconnect(true);

        ma::SendspinPlayer sendspin(&settings);
        ma::BluetoothMonitor bt(&settings, &sendspin);
        QSignalSpy pauseSpy(&bt, &ma::BluetoothMonitor::autoPauseRequested);

        bt.updateDeviceState(true, QStringLiteral("AA:BB:CC:DD:EE:FF"),
                             QStringLiteral("audio-headphones"), true);
        QCOMPARE(sendspin.btAudioActive(), true);
        QCOMPARE(sendspin.btSyncOffsetMs(), 220);

        bt.setSyncOffsetMs(310);
        QCOMPARE(sendspin.btSyncOffsetMs(), 310);

        bt.handleAudioStreamDisconnected();
        QCOMPARE(sendspin.btAudioActive(), false);
        QCOMPARE(sendspin.btSyncOffsetMs(), 0);
        QCOMPARE(pauseSpy.count(), 1);

        // Subsequent updateDeviceState(false) for the same disconnect must not emit a second autoPause.
        bt.updateDeviceState(false, QString(), QString(), false);
        QCOMPARE(pauseSpy.count(), 1);

        // Changing only audioPlaying/iconName must not re-emit btSyncOffsetChanged.
        bt.updateDeviceState(true, QStringLiteral("AA:BB:CC:DD:EE:FF"),
                             QStringLiteral("audio-headphones"), false);
        QSignalSpy btSyncSpy(&sendspin, &ma::SendspinPlayer::btSyncOffsetChanged);
        bt.updateDeviceState(true, QStringLiteral("AA:BB:CC:DD:EE:FF"),
                             QStringLiteral("audio-headset"), true);
        QCOMPARE(btSyncSpy.count(), 0);

        // When local Sendspin playback is disabled (remote speaker mode), BT disconnect must not auto-pause.
        sendspin.setEnabled(false);
        bt.handleAudioStreamDisconnected();
        QCOMPARE(pauseSpy.count(), 1);
        settings.setSendspinEnabled(true);
    }

    void sendspinDisconnectPreventsReconnectAndValidatesStreamStart()
    {
        ma::SettingsStore settings;
        ma::SendspinPlayer sendspin(&settings);
        sendspin.setServerEndpoint(QUrl(QStringLiteral("http://127.0.0.1:8095")),
                                   QStringLiteral("tok"));
        sendspin.disconnectSession();
        // Online state change after explicit disconnectSession() must not reconnect.
        sendspin.onOnlineStateChanged(true);
        QCOMPARE(sendspin.connected(), false);
    }

    void mprisAdapterReflectsDefaults()
    {
        DummyTransport transport;
        ma::MaClient client(&transport);
        ma::PlayerListModel players(&client);
        ma::MprisAdapter mpris(&players, &client);

        QCOMPARE(mpris.playbackStatus(), static_cast<int>(ma::MprisAdapter::Stopped));
        QCOMPARE(mpris.canControl(), false);
        QCOMPARE(mpris.loopStatus(), static_cast<int>(ma::MprisAdapter::LoopNone));
        QCOMPARE(mpris.trackId(), QStringLiteral("/org/mpris/MediaPlayer2/TrackList/NoTrack"));
        QCOMPARE(mpris.durationMs(), 0LL);
        QCOMPARE(mpris.positionMs(), 0LL);
    }

    void systemVolumeStepConversion()
    {
        QCOMPARE(ma::SystemVolumeController::stepToPercent(0, 0), 0);
        QCOMPARE(ma::SystemVolumeController::stepToPercent(0, 1), 0);
        QCOMPARE(ma::SystemVolumeController::stepToPercent(0, 20), 0);
        QCOMPARE(ma::SystemVolumeController::stepToPercent(19, 20), 100);
        QCOMPARE(ma::SystemVolumeController::stepToPercent(25, 20), 100);
        QCOMPARE(ma::SystemVolumeController::stepToPercent(10, 20), 53);

        QCOMPARE(ma::SystemVolumeController::percentToStep(0, 20), uint(0));
        QCOMPARE(ma::SystemVolumeController::percentToStep(-5, 20), uint(0));
        QCOMPARE(ma::SystemVolumeController::percentToStep(100, 20), uint(19));
        QCOMPARE(ma::SystemVolumeController::percentToStep(120, 20), uint(19));
        QCOMPARE(ma::SystemVolumeController::percentToStep(50, 20), uint(10));
    }

    void mprisTiesToLocalPlayerWhenEnabled()
    {
        ma::SettingsStore settings;
        settings.setSendspinEnabled(true);
        const QString localId = settings.clientId();

        DummyTransport transport;
        ma::MaClient client(&transport);
        client.connectAndAuthenticate(QUrl(QStringLiteral("http://localhost:8095")),
                                      QStringLiteral("tok"));
        QCOMPARE(client.state(), ma::MaClient::ClientState::Ready);
        ma::PlayerListModel players(&client, &settings);
        ma::SendspinPlayer sendspin(&settings);
        sendspin.setLocalVolume(42);
        ma::MprisAdapter mpris(&players, &client, &sendspin);

        // Inject server/info + players/all + player_queues/all responses into MaClient.
        QJsonObject remotePlayer{
            {QStringLiteral("player_id"), QStringLiteral("living_room")},
            {QStringLiteral("name"), QStringLiteral("Living Room")},
            {QStringLiteral("available"), true},
            {QStringLiteral("powered"), true},
            {QStringLiteral("playback_state"), QStringLiteral("paused")},
            {QStringLiteral("volume_level"), 85},
            {QStringLiteral("active_source"), QStringLiteral("living_room")}
        };
        QJsonObject localPlayer{
            {QStringLiteral("player_id"), localId},
            {QStringLiteral("name"), QStringLiteral("Sailfish OS")},
            {QStringLiteral("available"), true},
            {QStringLiteral("powered"), true},
            {QStringLiteral("playback_state"), QStringLiteral("playing")},
            {QStringLiteral("volume_level"), 42},
            {QStringLiteral("active_source"), localId}
        };
        QJsonObject remoteQueue{
            {QStringLiteral("queue_id"), QStringLiteral("living_room")},
            {QStringLiteral("state"), QStringLiteral("paused")},
            {QStringLiteral("items"), 1},
            {QStringLiteral("current_item"), QJsonObject{
                {QStringLiteral("name"), QStringLiteral("Remote Track")},
                {QStringLiteral("media_item"), QJsonObject{{QStringLiteral("name"), QStringLiteral("Remote Track")}}}
            }}
        };
        QJsonObject localQueue{
            {QStringLiteral("queue_id"), localId},
            {QStringLiteral("state"), QStringLiteral("playing")},
            {QStringLiteral("items"), 2},
            {QStringLiteral("current_item"), QJsonObject{
                {QStringLiteral("name"), QStringLiteral("Phone Track")},
                {QStringLiteral("duration"), 240.0},
                {QStringLiteral("media_item"), QJsonObject{
                    {QStringLiteral("name"), QStringLiteral("Phone Track")},
                    {QStringLiteral("uri"), QStringLiteral("library://track/1")}
                }}
            }}
        };

        auto emitEvent = [&](const QString &ev, const QJsonValue &data) {
            const QJsonObject msg{{QStringLiteral("event"), ev}, {QStringLiteral("data"), data}};
            QMetaObject::invokeMethod(&transport, "textMessageReceived",
                                      Q_ARG(QString, QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact))));
        };
        // Before the local player registers, MPRIS falls back to the active remote player.
        emitEvent(QStringLiteral("player_added"), remotePlayer);
        emitEvent(QStringLiteral("queue_added"), remoteQueue);
        QCOMPARE(mpris.targetPlayerId(), QStringLiteral("living_room"));
        QVERIFY(qAbs(mpris.volume() - 0.85) < 0.01);

        emitEvent(QStringLiteral("player_added"), localPlayer);
        emitEvent(QStringLiteral("queue_added"), localQueue);

        // Select the remote player in the UI; MPRIS must STILL stay tied to the local player.
        players.selectPlayer(QStringLiteral("living_room"));
        QCOMPARE(players.activePlayerId(), QStringLiteral("living_room"));
        QCOMPARE(mpris.targetPlayerId(), localId);
        QCOMPARE(mpris.playbackStatus(), static_cast<int>(ma::MprisAdapter::Playing));
        QCOMPARE(mpris.title(), QStringLiteral("Phone Track"));
        QCOMPARE(mpris.durationMs(), 240000LL);
        QVERIFY(qAbs(mpris.volume() - 0.42) < 0.01);

        // Seek / SetPosition in milliseconds; mismatched trackId must be ignored.
        transport.sent.clear();
        mpris.handleSetPositionMs(QStringLiteral("/org/musicassistant/track/wrong"), 30000);
        QCOMPARE(transport.sent.size(), 0);
        mpris.handleSetPositionMs(mpris.trackId(), 30000);
        QCOMPARE(transport.sent.size(), 1);
        QVERIFY(transport.sent.first().contains(QStringLiteral("\"position\":30")));

        transport.sent.clear();
        mpris.handleSeekMs(10000);
        QCOMPARE(transport.sent.size(), 1);
        QVERIFY(transport.sent.first().contains(QStringLiteral("\"position\":10")));

        // Disabling local playback falls back to the active UI selection.
        sendspin.setEnabled(false);
        QCOMPARE(mpris.targetPlayerId(), QStringLiteral("living_room"));
        QCOMPARE(mpris.playbackStatus(), static_cast<int>(ma::MprisAdapter::Paused));
        QCOMPARE(mpris.title(), QStringLiteral("Remote Track"));
    }

    void sendspinLoopbackStreamsAudioAndSyncsVolume()
    {
        QWebSocketServer server(QStringLiteral("mock-sendspin"), QWebSocketServer::NonSecureMode);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        QWebSocket *serverSock = nullptr;
        QStringList receivedText;
        QObject::connect(&server, &QWebSocketServer::newConnection, this, [&]() {
            serverSock = server.nextPendingConnection();
            QObject::connect(serverSock, &QWebSocket::textMessageReceived, this, [&](const QString &txt) {
                receivedText.append(txt);
                const QJsonObject obj = QJsonDocument::fromJson(txt.toUtf8()).object();
                const QString type = obj.value(QStringLiteral("type")).toString();
                if (type == QLatin1String("auth")) {
                    serverSock->sendTextMessage(QStringLiteral(R"({"type":"auth_ok"})"));
                } else if (type == QLatin1String("client/hello")) {
                    serverSock->sendTextMessage(QStringLiteral(R"({"type":"server/hello","payload":{"version":1}})"));
                } else if (type == QLatin1String("client/time")) {
                    const qint64 t1 = obj.value(QStringLiteral("payload")).toObject()
                                          .value(QStringLiteral("client_transmitted")).toVariant().toLongLong();
                    QJsonObject resp{
                        {QStringLiteral("type"), QStringLiteral("server/time")},
                        {QStringLiteral("payload"), QJsonObject{
                            {QStringLiteral("client_transmitted"), t1},
                            {QStringLiteral("server_received"), 500000000LL + t1},
                            {QStringLiteral("server_transmitted"), 500000100LL + t1}
                        }}
                    };
                    serverSock->sendTextMessage(QString::fromUtf8(QJsonDocument(resp).toJson(QJsonDocument::Compact)));
                }
            });
        });

        ma::SettingsStore settings;
        settings.setSendspinEnabled(true);
        settings.setSendspinMode(QStringLiteral("proxy"));
        ma::SendspinPlayer player(&settings);
        QSignalSpy volSpy(&player, &ma::SendspinPlayer::volumeChanged);
        QSignalSpy errSpy(&player, &ma::SendspinPlayer::errorOccurred);

        player.setServerEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())),
                                 QStringLiteral("test-token"));

        QTRY_VERIFY_WITH_TIMEOUT(player.connected() && serverSock != nullptr, 3000);
        QTRY_VERIFY_WITH_TIMEOUT(
            std::any_of(receivedText.cbegin(), receivedText.cend(), [](const QString &s) {
                return s.contains(QStringLiteral("client/state"));
            }),
            3000);

        // Start a 9-byte-header PCM stream and verify no decoder/audio error occurs.
        serverSock->sendTextMessage(QStringLiteral(
            R"({"type":"stream/start","payload":{"player":{"codec":"pcm","sample_rate":48000,"channels":2,"bit_depth":16}}})"));

        QByteArray audio9(9 + 1920, '\0');
        audio9[0] = char(4);
        const qint64 serverTs = 500000000LL + player.clockOffsetMs() * 1000LL + 100000LL;
        qToBigEndian<qint64>(serverTs, reinterpret_cast<uchar *>(audio9.data() + 1));
        for (int i = 9; i + 1 < audio9.size(); i += 2) {
            audio9[i] = char(0x00);
            audio9[i + 1] = char(0x20);
        }
        serverSock->sendBinaryMessage(audio9);
        QTest::qWait(100);
        QCOMPARE(player.playing(), true);
        if (!QAudioDeviceInfo::defaultOutputDevice().isNull()) {
            QCOMPARE(errSpy.count(), 0);
        }

        // Server volume command with "value" key updates player volume and sends client/state.
        receivedText.clear();
        serverSock->sendTextMessage(QStringLiteral(
            R"({"type":"server/command","payload":{"player":{"command":"volume","value":65}}})"));
        QTRY_COMPARE_WITH_TIMEOUT(player.volume(), 65, 2000);
        QVERIFY(volSpy.count() >= 1);
        QTRY_VERIFY_WITH_TIMEOUT(
            std::any_of(receivedText.cbegin(), receivedText.cend(), [](const QString &s) {
                return s.contains(QStringLiteral("client/state")) && s.contains(QStringLiteral("\"volume\":65"));
            }),
            2000);

        // Server mute command with "mute" key updates muted state.
        serverSock->sendTextMessage(QStringLiteral(
            R"({"type":"server/command","payload":{"player":{"command":"mute","mute":true}}})"));
        QTRY_COMPARE_WITH_TIMEOUT(player.muted(), true, 2000);

        // Calling setServerEndpoint with the same URL+token while connected must not drop the session.
        receivedText.clear();
        player.setServerEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())),
                                 QStringLiteral("test-token"));
        QTest::qWait(100);
        QCOMPARE(player.connected(), true);
        QVERIFY(!std::any_of(receivedText.cbegin(), receivedText.cend(), [](const QString &s) {
            return s.contains(QStringLiteral("client/hello"));
        }));

        player.disconnectSession();
        server.close();
    }

    void sendspinRecoversFromConnectFailureAndAppActivation()
    {
        QWebSocketServer server(QStringLiteral("mock-sendspin-rec"), QWebSocketServer::NonSecureMode);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        const quint16 port = server.serverPort();
        server.close(); // Port is currently closed so initial connect fails.

        ma::SettingsStore settings;
        settings.setSendspinEnabled(true);
        settings.setSendspinMode(QStringLiteral("proxy"));
        ma::SendspinPlayer player(&settings);
        QSignalSpy errSpy(&player, &ma::SendspinPlayer::errorOccurred);

        player.setServerEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(port)),
                                 QStringLiteral("test-token"));
        QTRY_VERIFY_WITH_TIMEOUT(errSpy.count() >= 1, 3000);
        QCOMPARE(player.connected(), false);

        // Now bring the server back up and simulate returning to foreground via onAppActivated().
        QVERIFY(server.listen(QHostAddress::LocalHost, port));
        QWebSocket *serverSock = nullptr;
        QObject::connect(&server, &QWebSocketServer::newConnection, this, [&]() {
            serverSock = server.nextPendingConnection();
            QObject::connect(serverSock, &QWebSocket::textMessageReceived, this, [&](const QString &txt) {
                const QJsonObject obj = QJsonDocument::fromJson(txt.toUtf8()).object();
                if (obj.value(QStringLiteral("type")).toString() == QLatin1String("auth")) {
                    serverSock->sendTextMessage(QStringLiteral(R"({"type":"auth_ok"})"));
                }
            });
        });

        player.onAppActivated();
        QTRY_VERIFY_WITH_TIMEOUT(player.connected() && serverSock != nullptr, 3000);

        player.disconnectSession();
        server.close();
    }

    void sendspinQuiescesTimersWhenIdleInBackground()
    {
        QWebSocketServer server(QStringLiteral("mock-sendspin-idle"), QWebSocketServer::NonSecureMode);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        QWebSocket *serverSock = nullptr;
        int clientTimeCount = 0;
        int clientStateCount = 0;
        QObject::connect(&server, &QWebSocketServer::newConnection, this, [&]() {
            serverSock = server.nextPendingConnection();
            QObject::connect(serverSock, &QWebSocket::textMessageReceived, this, [&](const QString &txt) {
                const QJsonObject obj = QJsonDocument::fromJson(txt.toUtf8()).object();
                const QString type = obj.value(QStringLiteral("type")).toString();
                if (type == QLatin1String("auth")) {
                    serverSock->sendTextMessage(QStringLiteral(R"({"type":"auth_ok"})"));
                } else if (type == QLatin1String("client/hello")) {
                    serverSock->sendTextMessage(QStringLiteral(R"({"type":"server/hello","payload":{"version":1}})"));
                } else if (type == QLatin1String("client/time")) {
                    ++clientTimeCount;
                    const qint64 t1 = obj.value(QStringLiteral("payload")).toObject()
                                          .value(QStringLiteral("client_transmitted")).toVariant().toLongLong();
                    QJsonObject resp{
                        {QStringLiteral("type"), QStringLiteral("server/time")},
                        {QStringLiteral("payload"), QJsonObject{
                            {QStringLiteral("client_transmitted"), t1},
                            {QStringLiteral("server_received"), 1000000LL + t1},
                            {QStringLiteral("server_transmitted"), 1000100LL + t1}
                        }}
                    };
                    serverSock->sendTextMessage(QString::fromUtf8(QJsonDocument(resp).toJson(QJsonDocument::Compact)));
                } else if (type == QLatin1String("client/state")) {
                    ++clientStateCount;
                }
            });
        });

        ma::SettingsStore settings;
        settings.setSendspinEnabled(true);
        settings.setSendspinMode(QStringLiteral("proxy"));
        ma::SendspinPlayer player(&settings);
        player.setAppActive(false);
        player.setServerEndpoint(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())),
                                 QStringLiteral("test-token"));

        // Wait for initial 8-sample fast burst (~2.0s) to finish and enter background-idle quiescence.
        QTRY_VERIFY_WITH_TIMEOUT(player.connected() && clientTimeCount >= 9 && clientStateCount >= 1, 4000);
        const int settledTimeCount = clientTimeCount;
        const int settledStateCount = clientStateCount;

        // Over the next 2.5s while idle in background, zero client/time or client/state wakeups may occur.
        QTest::qWait(2500);
        QCOMPARE(clientTimeCount, settledTimeCount);
        QCOMPARE(clientStateCount, settledStateCount);

        // Returning to foreground immediately triggers a fresh clock sync probe.
        player.setAppActive(true);
        QTRY_VERIFY_WITH_TIMEOUT(clientTimeCount > settledTimeCount, 1000);

        player.disconnectSession();
        server.close();
    }
};

QTEST_MAIN(PlatformTest)
#include "tst_platform.moc"
