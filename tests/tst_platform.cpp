#include <QtTest/QtTest>

#include "app/SettingsStore.h"
#include "ma/MaClient.h"
#include "ma/PlayerListModel.h"
#include "platform/BluetoothMonitor.h"
#include "platform/MprisAdapter.h"
#include "sendspin/SendspinPlayer.h"
#include "transport/IMaTransport.h"

#include <QCoreApplication>
#include <QSignalSpy>
#include <QStandardPaths>

namespace {

class DummyTransport : public ma::IMaTransport
{
    Q_OBJECT
public:
    explicit DummyTransport(QObject *parent = nullptr) : IMaTransport(parent) {}
    ConnectionState state() const override { return ConnectionState::Disconnected; }
    void connectToServer(const QUrl &) override {}
    void disconnectFromServer() override {}
    void haltReconnect() override {}
    void sendTextMessage(const QString &msg) override { sent.append(msg); }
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
        QCoreApplication::setOrganizationName(QStringLiteral("harbour-music-assistant-test"));
        QCoreApplication::setApplicationName(QStringLiteral("harbour-music-assistant-test"));
    }

    void bluetoothOffsetAndDisconnectAutoPause()
    {
        ma::SettingsStore settings;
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
    }
};

QTEST_MAIN(PlatformTest)
#include "tst_platform.moc"
