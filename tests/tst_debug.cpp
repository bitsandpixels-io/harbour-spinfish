#include <QtTest/QtTest>

#include "app/AppController.h"
#include "app/DebugLog.h"
#include "app/SettingsStore.h"
#include "ma/MaClient.h"
#include "platform/KeepAliveManager.h"
#include "sendspin/ClockSyncFilter.h"
#include "sendspin/SendspinPlayer.h"
#include "transport/IMaTransport.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QWebSocket>
#include <QWebSocketServer>

namespace {

class TelemetryMockTransport : public ma::IMaTransport
{
    Q_OBJECT

public:
    explicit TelemetryMockTransport(QObject *parent = nullptr)
        : IMaTransport(parent)
    {
    }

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

    void sendTextMessage(const QString &message) override
    {
        const QJsonObject obj = QJsonDocument::fromJson(message.toUtf8()).object();
        const QString cmd = obj.value(QStringLiteral("command")).toString();
        const QString msgId = obj.value(QStringLiteral("message_id")).toString();
        if (cmd == QLatin1String("auth")) {
            respondResult(msgId, QJsonObject{{QStringLiteral("authenticated"), true}});
        } else if (cmd == QLatin1String("server/info")) {
            respondResult(msgId, QJsonObject{{QStringLiteral("schema_version"), 28},
                                             {QStringLiteral("server_version"), QStringLiteral("2.5.0")}});
        } else if (cmd == QLatin1String("test/error")) {
            QJsonObject errObj{{QStringLiteral("message_id"), msgId},
                               {QStringLiteral("error_code"), 500},
                               {QStringLiteral("details"), QStringLiteral("boom")}};
            emit textMessageReceived(QString::fromUtf8(QJsonDocument(errObj).toJson(QJsonDocument::Compact)));
        } else if (cmd == QLatin1String("test/ok")) {
            respondResult(msgId, QJsonObject{{QStringLiteral("ok"), true}});
        }
    }

    void respondResult(const QString &msgId, const QJsonValue &result)
    {
        QJsonObject resp{{QStringLiteral("message_id"), msgId}, {QStringLiteral("result"), result}};
        emit textMessageReceived(QString::fromUtf8(QJsonDocument(resp).toJson(QJsonDocument::Compact)));
    }

    ConnectionState m_state = ConnectionState::Disconnected;
};

} // namespace

class DebugFeaturesTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("harbour-spinfish-debug-test"));
        QCoreApplication::setApplicationName(QStringLiteral("harbour-spinfish-debug-test"));
        ma::DebugLog::install();
    }

    void liveJournalLoggingToggleControlsCategoriesAndBuffer()
    {
        ma::DebugLog::clearRecentLogs();
        ma::DebugLog::setJournalLoggingEnabled(false);
        QVERIFY(!ma::DebugLog::isJournalLoggingEnabled());
        QVERIFY(!ma::lcSpinfishApp().isDebugEnabled());
        QVERIFY(!ma::lcSpinfishSendspin().isDebugEnabled());

        qCDebug(ma::lcSpinfishApp) << "suppressed_debug_marker";
        QVERIFY(!ma::DebugLog::recentLogsText().contains(QStringLiteral("suppressed_debug_marker")));

        ma::DebugLog::setJournalLoggingEnabled(true);
        QVERIFY(ma::DebugLog::isJournalLoggingEnabled());
        QVERIFY(ma::lcSpinfishApp().isDebugEnabled());
        QVERIFY(ma::lcSpinfishSendspin().isDebugEnabled());

        qCDebug(ma::lcSpinfishSendspin) << "live_debug_marker";
        const QString logs = ma::DebugLog::recentLogsText();
        QVERIFY(logs.contains(QStringLiteral("live_debug_marker")));
        QVERIFY(logs.contains(QStringLiteral("spinfish.sendspin")));

        ma::DebugLog::setJournalLoggingEnabled(false);
        QVERIFY(!ma::lcSpinfishApp().isDebugEnabled());
        ma::DebugLog::clearRecentLogs();
        QVERIFY(ma::DebugLog::recentLogsText().isEmpty());
    }

    void clockSyncExposesRttStatsAndRejectedCount()
    {
        ma::ClockSyncFilter filter;
        QCOMPARE(filter.rejectedCount(), 0);
        QCOMPARE(filter.minRttUs(), int64_t(0));
        QCOMPARE(filter.medianRttUs(), int64_t(0));

        const int64_t offset = 1000000LL;
        const int64_t rtts[3] = {2000, 4000, 6000};
        for (int i = 0; i < 3; ++i) {
            const int64_t t1 = 1000000LL + i * 1000000LL;
            const int64_t mid = t1 + (rtts[i] / 2) + offset;
            QVERIFY(filter.addSample(t1, mid - 50, mid + 50, t1 + rtts[i] + 100));
        }
        QCOMPARE(filter.sampleCount(), 3);
        QCOMPARE(filter.minRttUs(), int64_t(2000));
        QCOMPARE(filter.medianRttUs(), int64_t(4000));

        // Spike > 2x median (4000 * 2 = 8000) should increment rejectedCount.
        const int64_t spikeT1 = 5000000LL;
        QVERIFY(!filter.addSample(spikeT1, spikeT1 + offset, spikeT1 + offset + 10, spikeT1 + 25000));
        QCOMPARE(filter.rejectedCount(), 1);

        // Negative RTT should also increment rejectedCount.
        QVERIFY(!filter.addSample(10000, 20000, 10000, 15000));
        QCOMPARE(filter.rejectedCount(), 2);
    }

    void maClientTracksRpcTelemetry()
    {
        TelemetryMockTransport transport;
        ma::MaClient client(&transport);
        client.connectAndAuthenticate(QUrl(QStringLiteral("http://127.0.0.1:8095")),
                                      QStringLiteral("tok"));
        QCOMPARE(client.state(), ma::MaClient::ClientState::Ready);
        QVERIFY(client.totalCommandsSent() >= 2);
        QVERIFY(client.lastRpcLatencyMs() >= 0);
        QVERIFY(client.avgRpcLatencyMs() >= 0);
        QCOMPARE(client.pendingCallCount(), 0);
        QCOMPARE(client.totalCommandErrors(), quint64(0));

        bool gotOk = false;
        client.sendCommand(QStringLiteral("test/ok"), QJsonObject(),
                           [&gotOk](const QJsonValue &, const QString &err) {
            gotOk = err.isEmpty();
        });
        QVERIFY(gotOk);

        QString errOut;
        client.sendCommand(QStringLiteral("test/error"), QJsonObject(),
                           [&errOut](const QJsonValue &, const QString &err) {
            errOut = err;
        });
        QCOMPARE(errOut, QStringLiteral("boom"));
        QCOMPARE(client.totalCommandErrors(), quint64(1));
    }

    void appControllerDiagnosticsSnapshotAndSecretsClearing()
    {
        ma::SettingsStore settings;
        settings.setJournalLoggingEnabled(false);

        ma::AppController ctrl;
        QCOMPARE(ctrl.journalLoggingEnabled(), false);

        QSignalSpy logToggleSpy(&ctrl, &ma::AppController::journalLoggingEnabledChanged);
        ctrl.setJournalLoggingEnabled(true);
        QCOMPARE(logToggleSpy.count(), 1);
        QCOMPARE(ctrl.journalLoggingEnabled(), true);
        QCOMPARE(settings.journalLoggingEnabled(), true);

        QSignalSpy diagSpy(&ctrl, &ma::AppController::diagnosticsChanged);
        ctrl.refreshDiagnostics();
        QCOMPARE(diagSpy.count(), 1);

        const QVariantMap diag = ctrl.diagnostics();
        QVERIFY(diag.contains(QStringLiteral("healthStatus")));
        QVERIFY(diag.contains(QStringLiteral("healthSummary")));
        QVERIFY(diag.contains(QStringLiteral("transportType")));
        QVERIFY(diag.contains(QStringLiteral("apiState")));
        QVERIFY(diag.contains(QStringLiteral("bufferedMs")));
        QVERIFY(diag.contains(QStringLiteral("targetBufferMs")));
        QVERIFY(diag.contains(QStringLiteral("underruns")));
        QVERIFY(diag.contains(QStringLiteral("slipCorrections")));
        QVERIFY(diag.contains(QStringLiteral("hardResyncs")));
        QVERIFY(diag.contains(QStringLiteral("audioSinkState")));

        const QString report = ctrl.formatDiagnosticsReport();
        QVERIFY(report.contains(QStringLiteral("Health:")));
        QVERIFY(report.contains(QStringLiteral("BufferHealth:")));
        QVERIFY(report.contains(QStringLiteral("ClockSync:")));

        ma::DebugLog::clearRecentLogs();
        QSignalSpy notifSpy(&ctrl, &ma::AppController::actionNotification);
        ctrl.logDiagnosticsSnapshot();
        QCOMPARE(notifSpy.count(), 1);
        QVERIFY(ma::DebugLog::recentLogsText().contains(QStringLiteral("BufferHealth:")));

        settings.setServerUrl(QStringLiteral("http://192.168.1.50:8095"));
        ctrl.clearStoredSecrets();
        QCOMPARE(settings.serverUrl(), QString());
        QVERIFY(ctrl.serverUrl().isEmpty());
        QCOMPARE(ctrl.connected(), false);

        ctrl.setJournalLoggingEnabled(false);
    }

    void keepAliveAndAppControllerTeardownAreSafeWhilePlaying()
    {
        {
            ma::KeepAliveManager keepAlive;
            QCOMPARE(keepAlive.active(), false);
            keepAlive.setActive(true);
            QCOMPARE(keepAlive.active(), true);
            keepAlive.setActive(true); // idempotent
            keepAlive.setActive(false);
            QCOMPARE(keepAlive.active(), false);
            keepAlive.setActive(true);
            // Destroy KeepAliveManager while active.
        }

        // Regression test for use-after-free during ~AppController() when Sendspin is
        // connected and playing while AppController members tear down.
        QWebSocketServer server(QStringLiteral("keepalive-teardown-test"),
                                QWebSocketServer::NonSecureMode);
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        QList<QWebSocket *> sockets;
        QObject::connect(&server, &QWebSocketServer::newConnection, &server, [&]() {
            while (server.hasPendingConnections()) {
                QWebSocket *sock = server.nextPendingConnection();
                sockets.append(sock);
                QObject::connect(sock, &QWebSocket::textMessageReceived, sock, [sock](const QString &msg) {
                    const QJsonObject obj = QJsonDocument::fromJson(msg.toUtf8()).object();
                    if (obj.value(QStringLiteral("type")).toString() == QLatin1String("auth")) {
                        sock->sendTextMessage(QStringLiteral("{\"type\":\"auth_ok\"}"));
                    } else if (obj.value(QStringLiteral("type")).toString() == QLatin1String("client/hello")) {
                        sock->sendTextMessage(QStringLiteral("{\"type\":\"server/hello\",\"payload\":{}}"));
                        sock->sendTextMessage(QStringLiteral(
                            "{\"type\":\"stream/start\",\"payload\":{\"player\":{\"codec\":\"pcm\","
                            "\"sample_rate\":48000,\"channels\":2,\"bit_depth\":16}}}"));
                    }
                });
            }
        });

        {
            ma::AppController ctrl;
            const QUrl url(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
            ctrl.sendspinPlayer()->setServerEndpoint(url, QStringLiteral("tok"));
            QTRY_VERIFY_WITH_TIMEOUT(ctrl.sendspinPlayer()->playing(), 3000);
            // Destroy AppController while Sendspin is actively connected & playing.
        }
        qDeleteAll(sockets);
    }
};

QTEST_MAIN(DebugFeaturesTest)
#include "tst_debug.moc"
