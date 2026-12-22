#include <QtTest/QtTest>

#include "ma/BrowseModel.h"
#include "ma/LibraryListModel.h"
#include "ma/MaClient.h"
#include "ma/MaModels.h"
#include "ma/PlayerListModel.h"
#include "ma/QueueListModel.h"
#include "ma/SearchModel.h"
#include "transport/IMaTransport.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>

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
};

QTEST_MAIN(ModelsTest)
#include "tst_models.moc"
