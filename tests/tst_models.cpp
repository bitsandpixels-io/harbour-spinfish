#include <QtTest/QtTest>

#include "app/SettingsStore.h"
#include "ma/BrowseModel.h"
#include "ma/HomeModel.h"
#include "ma/LibraryListModel.h"
#include "ma/MaClient.h"
#include "ma/MaModels.h"
#include "ma/MediaDetailModel.h"
#include "ma/PlayerListModel.h"
#include "ma/QueueListModel.h"
#include "ma/SearchModel.h"
#include "sendspin/NoiseSession.h"
#include "sendspin/SendspinPlayer.h"
#include "transport/IMaTransport.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>

#include <memory>

namespace {

class MockMaTransport : public ma::IMaTransport
{
    Q_OBJECT

public:
    explicit MockMaTransport(QObject *parent = nullptr)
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
        sentCommands.append(obj);
        if (autoRespond) {
            const QString cmd = obj.value(QStringLiteral("command")).toString();
            const QString msgId = obj.value(QStringLiteral("message_id")).toString();
            if (cmd == QLatin1String("auth")) {
                respond(msgId, QJsonObject{{QStringLiteral("authenticated"), true}});
            } else if (cmd == QLatin1String("server/info")) {
                respond(msgId, QJsonObject{{QStringLiteral("schema_version"), 28}});
            }
        }
    }

    void respond(const QString &msgId, const QJsonValue &result)
    {
        QJsonObject resp;
        resp.insert(QStringLiteral("message_id"), msgId);
        resp.insert(QStringLiteral("result"), result);
        emit textMessageReceived(QString::fromUtf8(QJsonDocument(resp).toJson(QJsonDocument::Compact)));
    }

    QJsonObject lastCommand() const
    {
        return sentCommands.isEmpty() ? QJsonObject() : sentCommands.last();
    }

    ConnectionState m_state = ConnectionState::Disconnected;
    QList<QJsonObject> sentCommands;
    bool autoRespond = true;
};

} // namespace

class ModelsTest : public QObject
{
    Q_OBJECT

private slots:
    void parsesMediaItemsAndImageProxy()
    {
        QJsonObject track;
        track.insert(QStringLiteral("item_id"), QStringLiteral("42"));
        track.insert(QStringLiteral("provider"), QStringLiteral("library"));
        track.insert(QStringLiteral("media_type"), QStringLiteral("track"));
        track.insert(QStringLiteral("name"), QStringLiteral("Time"));
        track.insert(QStringLiteral("uri"), QStringLiteral("library://track/42"));
        track.insert(QStringLiteral("duration"), 413.0);
        track.insert(QStringLiteral("favorite"), true);
        track.insert(QStringLiteral("artists"), QJsonArray{
            QJsonObject{{QStringLiteral("name"), QStringLiteral("Pink Floyd")}}
        });
        track.insert(QStringLiteral("album"), QJsonObject{
            {QStringLiteral("name"), QStringLiteral("The Dark Side of the Moon")}
        });
        track.insert(QStringLiteral("metadata"), QJsonObject{
            {QStringLiteral("images"), QJsonArray{
                QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("thumb")},
                    {QStringLiteral("path"), QStringLiteral("/cover.jpg")},
                    {QStringLiteral("provider"), QStringLiteral("filesystem")},
                    {QStringLiteral("remotely_accessible"), false}
                }
            }}
        });

        const ma::MediaItem parsed = ma::MaJson::parseMediaItem(track);
        QCOMPARE(parsed.name, QStringLiteral("Time"));
        QCOMPARE(parsed.artistsText, QStringLiteral("Pink Floyd"));
        QCOMPARE(parsed.albumName, QStringLiteral("The Dark Side of the Moon"));
        QCOMPARE(parsed.subtitle, QStringLiteral("Pink Floyd • The Dark Side of the Moon"));
        QCOMPARE(parsed.favorite, true);
        QCOMPARE(parsed.libraryItemId, QStringLiteral("42"));
        QVERIFY(parsed.imageUrl.startsWith(QStringLiteral("/imageproxy?")));
        QCOMPARE(ma::MaJson::formatDuration(413.0), QStringLiteral("6:53"));

        QJsonObject podcast{
            {QStringLiteral("item_id"), QStringLiteral("99")},
            {QStringLiteral("provider"), QStringLiteral("library")},
            {QStringLiteral("media_type"), QStringLiteral("podcast")},
            {QStringLiteral("name"), QStringLiteral("Tech Talk")},
            {QStringLiteral("uri"), QStringLiteral("library://podcast/99")}
        };
        const ma::MediaItem parsedPodcast = ma::MaJson::parseMediaItem(podcast);
        QCOMPARE(parsedPodcast.subtitle, QStringLiteral("Podcast"));
    }

    void playerGroupLeaderResolutionAndPlayMedia()
    {
        MockMaTransport transport;
        ma::MaClient client(&transport);
        ma::PlayerListModel players(&client);

        client.connectAndAuthenticate(QUrl(QStringLiteral("http://localhost:8095")),
                                      QStringLiteral("tok"));
        QCOMPARE(client.state(), ma::MaClient::ClientState::Ready);

        // players/all and player_queues/all were sent on authenticated()
        QString playersMsgId;
        QString queuesMsgId;
        for (const QJsonObject &cmd : transport.sentCommands) {
            if (cmd.value(QStringLiteral("command")).toString() == QLatin1String("players/all")) {
                playersMsgId = cmd.value(QStringLiteral("message_id")).toString();
            } else if (cmd.value(QStringLiteral("command")).toString() == QLatin1String("player_queues/all")) {
                queuesMsgId = cmd.value(QStringLiteral("message_id")).toString();
            }
        }
        QVERIFY(!playersMsgId.isEmpty());
        QVERIFY(!queuesMsgId.isEmpty());

        QJsonObject leader{
            {QStringLiteral("player_id"), QStringLiteral("living_room")},
            {QStringLiteral("display_name"), QStringLiteral("Living Room")},
            {QStringLiteral("available"), true},
            {QStringLiteral("powered"), true},
            {QStringLiteral("playback_state"), QStringLiteral("playing")},
            {QStringLiteral("active_source"), QStringLiteral("living_room")},
            {QStringLiteral("group_members"), QJsonArray{QStringLiteral("kitchen")}}
        };
        QJsonObject follower{
            {QStringLiteral("player_id"), QStringLiteral("kitchen")},
            {QStringLiteral("display_name"), QStringLiteral("Kitchen")},
            {QStringLiteral("available"), true},
            {QStringLiteral("powered"), true},
            {QStringLiteral("synced_to"), QStringLiteral("living_room")}
        };
        transport.respond(playersMsgId, QJsonArray{leader, follower});

        QJsonObject queue{
            {QStringLiteral("queue_id"), QStringLiteral("living_room")},
            {QStringLiteral("display_name"), QStringLiteral("Living Room")},
            {QStringLiteral("state"), QStringLiteral("playing")},
            {QStringLiteral("items"), 5},
            {QStringLiteral("current_index"), 0},
            {QStringLiteral("current_item"), QJsonObject{
                {QStringLiteral("queue_item_id"), QStringLiteral("qi-1")},
                {QStringLiteral("name"), QStringLiteral("Track One")},
                {QStringLiteral("duration"), 200.0},
                {QStringLiteral("media_item"), QJsonObject{
                    {QStringLiteral("uri"), QStringLiteral("library://track/1")},
                    {QStringLiteral("media_type"), QStringLiteral("track")},
                    {QStringLiteral("name"), QStringLiteral("Track One")}
                }}
            }}
        };
        transport.respond(queuesMsgId, QJsonArray{queue});

        players.selectPlayer(QStringLiteral("kitchen"));
        QCOMPARE(players.activePlayerId(), QStringLiteral("kitchen"));
        QCOMPARE(players.resolveLeaderPlayerId(QStringLiteral("kitchen")), QStringLiteral("living_room"));
        QCOMPARE(players.activeQueueId(), QStringLiteral("living_room"));
        QCOMPARE(players.activeTitle(), QStringLiteral("Track One"));

        players.playMedia(QStringLiteral("library://album/9"), QStringLiteral("add"), false);
        const QJsonObject playCmd = transport.lastCommand();
        QCOMPARE(playCmd.value(QStringLiteral("command")).toString(), QStringLiteral("player_queues/play_media"));
        QCOMPARE(playCmd.value(QStringLiteral("args")).toObject().value(QStringLiteral("queue_id")).toString(),
                 QStringLiteral("living_room"));
        QCOMPARE(playCmd.value(QStringLiteral("args")).toObject().value(QStringLiteral("option")).toString(),
                 QStringLiteral("add"));
    }

    void libraryPaginationAndFavoritesUpdate()
    {
        MockMaTransport transport;
        ma::MaClient client(&transport);
        client.connectAndAuthenticate(QUrl(QStringLiteral("http://localhost:8095")),
                                      QStringLiteral("tok"));

        ma::LibraryListModel lib;
        lib.setClient(&client);
        lib.setMediaType(QStringLiteral("album"));
        lib.reload();

        const QJsonObject req1 = transport.lastCommand();
        QCOMPARE(req1.value(QStringLiteral("command")).toString(), QStringLiteral("music/albums/library_items"));
        QCOMPARE(req1.value(QStringLiteral("args")).toObject().value(QStringLiteral("offset")).toInt(), 0);

        QJsonArray page1;
        for (int i = 0; i < ma::LibraryListModel::kPageSize; ++i) {
            page1.append(QJsonObject{
                {QStringLiteral("item_id"), QString::number(i)},
                {QStringLiteral("provider"), QStringLiteral("library")},
                {QStringLiteral("media_type"), QStringLiteral("album")},
                {QStringLiteral("name"), QStringLiteral("Album %1").arg(i)},
                {QStringLiteral("uri"), QStringLiteral("library://album/%1").arg(i)},
                {QStringLiteral("favorite"), false}
            });
        }
        transport.respond(req1.value(QStringLiteral("message_id")).toString(), page1);
        QCOMPARE(lib.rowCount(), 50);
        QVERIFY(lib.canFetchMore(QModelIndex()));

        lib.fetchMore(QModelIndex());
        const QJsonObject req2 = transport.lastCommand();
        QCOMPARE(req2.value(QStringLiteral("args")).toObject().value(QStringLiteral("offset")).toInt(), 50);
        transport.respond(req2.value(QStringLiteral("message_id")).toString(), QJsonArray{
            QJsonObject{
                {QStringLiteral("item_id"), QStringLiteral("50")},
                {QStringLiteral("provider"), QStringLiteral("library")},
                {QStringLiteral("media_type"), QStringLiteral("album")},
                {QStringLiteral("name"), QStringLiteral("Album 50")},
                {QStringLiteral("uri"), QStringLiteral("library://album/50")}
            }
        });
        QCOMPARE(lib.rowCount(), 51);
        QVERIFY(!lib.canFetchMore(QModelIndex()));

        // Verify live favorite update event.
        QJsonObject evt;
        evt.insert(QStringLiteral("event"), QStringLiteral("media_item_updated"));
        evt.insert(QStringLiteral("data"), QJsonObject{
            {QStringLiteral("item_id"), QStringLiteral("0")},
            {QStringLiteral("provider"), QStringLiteral("library")},
            {QStringLiteral("media_type"), QStringLiteral("album")},
            {QStringLiteral("name"), QStringLiteral("Album 0")},
            {QStringLiteral("uri"), QStringLiteral("library://album/0")},
            {QStringLiteral("favorite"), true}
        });
        emit transport.textMessageReceived(
            QString::fromUtf8(QJsonDocument(evt).toJson(QJsonDocument::Compact)));
        QCOMPARE(lib.data(lib.index(0), ma::LibraryListModel::FavoriteRole).toBool(), true);
    }

    void modelDestructionWhileRpcPendingIsSafe()
    {
        MockMaTransport transport;
        ma::MaClient client(&transport);
        client.connectAndAuthenticate(QUrl(QStringLiteral("http://localhost:8095")),
                                      QStringLiteral("tok"));
        QCOMPARE(client.state(), ma::MaClient::ClientState::Ready);

        QStringList pendingIds;
        {
            auto home = std::make_unique<ma::HomeModel>();
            home->setClient(&client);
            home->reload();
            for (const QJsonObject &cmd : transport.sentCommands) {
                pendingIds.append(cmd.value(QStringLiteral("message_id")).toString());
            }

            auto lib = std::make_unique<ma::LibraryListModel>();
            lib->setClient(&client);
            lib->setMediaType(QStringLiteral("album"));
            lib->reload();
            pendingIds.append(transport.lastCommand().value(QStringLiteral("message_id")).toString());

            auto browse = std::make_unique<ma::BrowseModel>();
            browse->setClient(&client);
            browse->reload();
            pendingIds.append(transport.lastCommand().value(QStringLiteral("message_id")).toString());

            auto search = std::make_unique<ma::SearchModel>();
            search->setClient(&client);
            search->setQuery(QStringLiteral("miles"));
            search->searchNow();
            pendingIds.append(transport.lastCommand().value(QStringLiteral("message_id")).toString());

            auto detail = std::make_unique<ma::MediaDetailModel>();
            detail->setClient(&client);
            detail->setUri(QStringLiteral("library://album/1"));
            detail->reload();
            pendingIds.append(transport.lastCommand().value(QStringLiteral("message_id")).toString());
        } // All 5 models destroyed while RPCs are still in-flight!

        for (const QString &id : pendingIds) {
            transport.respond(id, QJsonArray{});
        }
        client.disconnectFromServer();
    }

    void playerModelSortedLiveInsertAndDiffedSignals()
    {
        MockMaTransport transport;
        ma::MaClient client(&transport);
        ma::PlayerListModel players(&client);

        client.connectAndAuthenticate(QUrl(QStringLiteral("http://localhost:8095")),
                                      QStringLiteral("tok"));

        QJsonObject pB{{QStringLiteral("player_id"), QStringLiteral("b")},
                       {QStringLiteral("display_name"), QStringLiteral("Zebra")},
                       {QStringLiteral("available"), true}};
        QJsonObject pA{{QStringLiteral("player_id"), QStringLiteral("a")},
                       {QStringLiteral("display_name"), QStringLiteral("Alpha")},
                       {QStringLiteral("available"), true}};
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("player_added")},
                        {QStringLiteral("data"), pB}}).toJson(QJsonDocument::Compact)));
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("player_added")},
                        {QStringLiteral("data"), pA}}).toJson(QJsonDocument::Compact)));

        QCOMPARE(players.rowCount(), 2);
        QCOMPARE(players.data(players.index(0), ma::PlayerListModel::NameRole).toString(), QStringLiteral("Alpha"));
        QCOMPARE(players.data(players.index(1), ma::PlayerListModel::NameRole).toString(), QStringLiteral("Zebra"));

        QSignalSpy mediaSpy(&players, &ma::PlayerListModel::activeMediaChanged);
        // Repeating the exact same player update must not re-emit activeMediaChanged.
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("player_updated")},
                        {QStringLiteral("data"), pA}}).toJson(QJsonDocument::Compact)));
        QCOMPARE(mediaSpy.count(), 0);
    }

    void startupSelectsLocalPlayerWhenLocalPlaybackEnabled()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("harbour-spinfish-test"));
        QCoreApplication::setApplicationName(QStringLiteral("harbour-spinfish-test"));

        ma::SettingsStore settings;
        settings.setSendspinEnabled(true);
        settings.setLastPlayerId(QStringLiteral("living_room"));
        const QString localId = settings.clientId();

        MockMaTransport transport;
        ma::MaClient client(&transport);
        ma::PlayerListModel players(&client, &settings);

        client.connectAndAuthenticate(QUrl(QStringLiteral("http://localhost:8095")),
                                      QStringLiteral("tok"));
        QString playersMsgId;
        for (const QJsonObject &cmd : transport.sentCommands) {
            if (cmd.value(QStringLiteral("command")).toString() == QLatin1String("players/all")) {
                playersMsgId = cmd.value(QStringLiteral("message_id")).toString();
            }
        }
        QVERIFY(!playersMsgId.isEmpty());

        // Case 1: Initial players/all arrives before Sendspin connects (local player unavailable).
        // A provisional fallback is picked, then switches to local player when it becomes available.
        QJsonObject livingRoom{
            {QStringLiteral("player_id"), QStringLiteral("living_room")},
            {QStringLiteral("display_name"), QStringLiteral("Living Room")},
            {QStringLiteral("available"), true},
            {QStringLiteral("powered"), true},
            {QStringLiteral("playback_state"), QStringLiteral("playing")}
        };
        QJsonObject localUnavailable{
            {QStringLiteral("player_id"), localId},
            {QStringLiteral("display_name"), QStringLiteral("Sailfish OS")},
            {QStringLiteral("available"), false},
            {QStringLiteral("powered"), true}
        };
        transport.respond(playersMsgId, QJsonArray{livingRoom, localUnavailable});
        QCOMPARE(players.activePlayerId(), QStringLiteral("living_room"));

        QSignalSpy activeSpy(&players, &ma::PlayerListModel::activePlayerChanged);
        QJsonObject localAvailable = localUnavailable;
        localAvailable.insert(QStringLiteral("available"), true);
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("player_updated")},
                        {QStringLiteral("data"), localAvailable}}).toJson(QJsonDocument::Compact)));

        QCOMPARE(players.activePlayerId(), localId);
        QVERIFY(activeSpy.count() >= 1);

        // User manually selects a remote player; subsequent updates/reconnects must keep it.
        players.selectPlayer(QStringLiteral("living_room"));
        QCOMPARE(players.activePlayerId(), QStringLiteral("living_room"));
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("player_updated")},
                        {QStringLiteral("data"), localAvailable}}).toJson(QJsonDocument::Compact)));
        QCOMPARE(players.activePlayerId(), QStringLiteral("living_room"));

        // Case 2: After clear() (logout/re-login), local player is immediately available in players/all
        // and overrides lastPlayerId ("living_room") and playing remote player.
        players.clear();
        QCOMPARE(players.activePlayerId(), QString());
        players.refresh();
        const QString playersMsgId2 = [&]() {
            for (int i = transport.sentCommands.size() - 1; i >= 0; --i) {
                const QJsonObject &cmd = transport.sentCommands.at(i);
                if (cmd.value(QStringLiteral("command")).toString() == QLatin1String("players/all")) {
                    return cmd.value(QStringLiteral("message_id")).toString();
                }
            }
            return QString();
        }();
        QVERIFY(!playersMsgId2.isEmpty());
        transport.respond(playersMsgId2, QJsonArray{livingRoom, localAvailable});
        QCOMPARE(players.activePlayerId(), localId);

        // Case 3: When local playback is disabled in settings, startup falls back to lastPlayerId
        // and enabling it mid-session does not hijack the active player.
        players.clear();
        settings.setSendspinEnabled(false);
        settings.setLastPlayerId(QStringLiteral("living_room"));
        players.refresh();
        const QString playersMsgId3 = [&]() {
            for (int i = transport.sentCommands.size() - 1; i >= 0; --i) {
                const QJsonObject &cmd = transport.sentCommands.at(i);
                if (cmd.value(QStringLiteral("command")).toString() == QLatin1String("players/all")) {
                    return cmd.value(QStringLiteral("message_id")).toString();
                }
            }
            return QString();
        }();
        QVERIFY(!playersMsgId3.isEmpty());
        transport.respond(playersMsgId3, QJsonArray{livingRoom, localAvailable});
        QCOMPARE(players.activePlayerId(), QStringLiteral("living_room"));

        settings.setSendspinEnabled(true);
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("player_updated")},
                        {QStringLiteral("data"), localAvailable}}).toJson(QJsonDocument::Compact)));
        QCOMPARE(players.activePlayerId(), QStringLiteral("living_room"));
    }

    void unifiedClientIdAndExternalHttpsProxyFallback()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("harbour-spinfish-test"));
        QCoreApplication::setApplicationName(QStringLiteral("harbour-spinfish-test"));

        QByteArray priv, pub;
        QVERIFY(ma::NoiseSession::generateStaticKeyPair(priv, pub));
        const QString unifiedId = ma::SendspinPlayer::clientIdFromPublicKey(pub);
        QCOMPARE(unifiedId.size(), 43);
        QVERIFY(!unifiedId.contains(QLatin1Char('+')));
        QVERIFY(!unifiedId.contains(QLatin1Char('/')));
        QVERIFY(!unifiedId.contains(QLatin1Char('=')));

        ma::SettingsStore settings;
        settings.setClientId(unifiedId);
        QCOMPARE(settings.clientId(), unifiedId);

        MockMaTransport transport;
        ma::MaClient client(&transport);
        ma::PlayerListModel players(&client, &settings);
        client.connectAndAuthenticate(QUrl(QStringLiteral("http://localhost:8095")),
                                      QStringLiteral("tok"));
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("player_added")},
                        {QStringLiteral("data"), QJsonObject{
                            {QStringLiteral("player_id"), unifiedId},
                            {QStringLiteral("display_name"), QStringLiteral("Sailfish OS")},
                            {QStringLiteral("available"), true}
                        }}}).toJson(QJsonDocument::Compact)));
        QCOMPARE(players.localPlayerId(), unifiedId);

        // Even if direct mode is selected in settings, https:// endpoints must route
        // Sendspin over wss://<host>/sendspin instead of unencrypted port 8927.
        settings.setSendspinEnabled(false);
        settings.setSendspinMode(QStringLiteral("direct"));
        ma::SendspinPlayer player(&settings, nullptr);
        player.setServerEndpoint(QUrl(QStringLiteral("https://ma.example.com:8443")), QStringLiteral("tok"));
        QVERIFY(!player.effectiveDirectMode());
        QCOMPARE(player.buildSendspinUrl().toString(),
                 QStringLiteral("wss://ma.example.com:8443/sendspin"));

        player.setServerEndpoint(QUrl(QStringLiteral("http://192.168.1.50:8095")), QStringLiteral("tok"));
        QVERIFY(player.effectiveDirectMode());
        QCOMPARE(player.buildSendspinUrl().toString(),
                 QStringLiteral("ws://192.168.1.50:8927/sendspin"));
    }

    void queueModelDefersBackgroundRpcAndDiffsCurrentIndex()
    {
        MockMaTransport transport;
        ma::MaClient client(&transport);
        ma::PlayerListModel players(&client);
        ma::QueueListModel queueModel(&client, &players);

        client.connectAndAuthenticate(QUrl(QStringLiteral("http://localhost:8095")),
                                      QStringLiteral("tok"));

        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("player_added")},
                        {QStringLiteral("data"), QJsonObject{
                            {QStringLiteral("player_id"), QStringLiteral("p1")},
                            {QStringLiteral("display_name"), QStringLiteral("Speaker")},
                            {QStringLiteral("available"), true},
                            {QStringLiteral("active_source"), QStringLiteral("p1")}
                        }}}).toJson(QJsonDocument::Compact)));

        auto countQueueItemCommands = [&]() {
            int n = 0;
            for (const QJsonObject &cmd : transport.sentCommands) {
                if (cmd.value(QStringLiteral("command")).toString() == QLatin1String("player_queues/items")) {
                    ++n;
                }
            }
            return n;
        };

        // While QueuePage is inactive (default), queue events must not trigger background RPC fetches.
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("queue_added")},
                        {QStringLiteral("data"), QJsonObject{
                            {QStringLiteral("queue_id"), QStringLiteral("p1")},
                            {QStringLiteral("state"), QStringLiteral("playing")},
                            {QStringLiteral("items"), 3},
                            {QStringLiteral("current_index"), 0}
                        }}}).toJson(QJsonDocument::Compact)));
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("queue_items_updated")},
                        {QStringLiteral("data"), QJsonObject{
                            {QStringLiteral("queue_id"), QStringLiteral("p1")}
                        }}}).toJson(QJsonDocument::Compact)));
        QCOMPARE(countQueueItemCommands(), 0);

        // Activating QueuePage triggers the deferred reload immediately.
        queueModel.setPageActive(true);
        QCOMPARE(countQueueItemCommands(), 1);
        const QString msgId = transport.lastCommand().value(QStringLiteral("message_id")).toString();
        transport.respond(msgId, QJsonArray{
            QJsonObject{{QStringLiteral("queue_item_id"), QStringLiteral("1")}, {QStringLiteral("name"), QStringLiteral("A")}},
            QJsonObject{{QStringLiteral("queue_item_id"), QStringLiteral("2")}, {QStringLiteral("name"), QStringLiteral("B")}},
            QJsonObject{{QStringLiteral("queue_item_id"), QStringLiteral("3")}, {QStringLiteral("name"), QStringLiteral("C")}}
        });
        QCOMPARE(queueModel.rowCount(), 3);

        // Pausing without changing current_index must not dirty any queue rows.
        QSignalSpy dataSpy(&queueModel, &QAbstractItemModel::dataChanged);
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("queue_updated")},
                        {QStringLiteral("data"), QJsonObject{
                            {QStringLiteral("queue_id"), QStringLiteral("p1")},
                            {QStringLiteral("state"), QStringLiteral("paused")},
                            {QStringLiteral("items"), 3},
                            {QStringLiteral("current_index"), 0}
                        }}}).toJson(QJsonDocument::Compact)));
        QCOMPARE(dataSpy.count(), 0);

        // Advancing current_index from 0 -> 2 only updates rows 0 and 2 (2 targeted signals, not full range).
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("queue_updated")},
                        {QStringLiteral("data"), QJsonObject{
                            {QStringLiteral("queue_id"), QStringLiteral("p1")},
                            {QStringLiteral("state"), QStringLiteral("playing")},
                            {QStringLiteral("items"), 3},
                            {QStringLiteral("current_index"), 2}
                        }}}).toJson(QJsonDocument::Compact)));
        QCOMPARE(dataSpy.count(), 2);
    }

    void playerModelSuspendsProgressTimerWhenUiInactive()
    {
        MockMaTransport transport;
        ma::MaClient client(&transport);
        ma::PlayerListModel players(&client);
        client.connectAndAuthenticate(QUrl(QStringLiteral("http://localhost:8095")),
                                      QStringLiteral("tok"));

        players.setUiActive(false);
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("player_added")},
                        {QStringLiteral("data"), QJsonObject{
                            {QStringLiteral("player_id"), QStringLiteral("p1")},
                            {QStringLiteral("display_name"), QStringLiteral("Phone")},
                            {QStringLiteral("available"), true},
                            {QStringLiteral("playback_state"), QStringLiteral("playing")},
                            {QStringLiteral("elapsed_time"), 10.0}
                        }}}).toJson(QJsonDocument::Compact)));
        emit transport.textMessageReceived(QString::fromUtf8(QJsonDocument(
            QJsonObject{{QStringLiteral("event"), QStringLiteral("queue_added")},
                        {QStringLiteral("data"), QJsonObject{
                            {QStringLiteral("queue_id"), QStringLiteral("p1")},
                            {QStringLiteral("state"), QStringLiteral("playing")},
                            {QStringLiteral("elapsed_time"), 10.0},
                            {QStringLiteral("items"), 1}
                        }}}).toJson(QJsonDocument::Compact)));

        QSignalSpy progressSpy(&players, &ma::PlayerListModel::activeProgressChanged);
        QTest::qWait(1250);
        // Zero timer wakeups while UI is inactive/screen-off!
        QCOMPARE(progressSpy.count(), 0);
        // Mathematical elapsed time still advances accurately on demand.
        QVERIFY(players.activeElapsedTime() >= 11.0);

        players.setUiActive(true);
        QCOMPARE(progressSpy.count(), 1);
    }
};

QTEST_MAIN(ModelsTest)
#include "tst_models.moc"
