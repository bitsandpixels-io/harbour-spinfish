#include "ma/PlayerListModel.h"

#include "app/SettingsStore.h"
#include "ma/MaClient.h"

#include <QJsonArray>
#include <QJsonObject>

#include <algorithm>

namespace ma {

PlayerListModel::PlayerListModel(MaClient *client,
                                 SettingsStore *settings,
                                 QObject *parent)
    : QAbstractListModel(parent)
    , m_client(client)
    , m_settings(settings)
{
    m_elapsedClock.start();
    m_tickTimer.setInterval(1000);
    connect(&m_tickTimer, &QTimer::timeout, this, &PlayerListModel::onElapsedTick);

    if (m_client) {
        connect(m_client, &MaClient::authenticated, this, &PlayerListModel::refresh);
        connect(m_client, &MaClient::playerAdded, this, &PlayerListModel::onPlayerAdded);
        connect(m_client, &MaClient::playerUpdated, this, &PlayerListModel::onPlayerUpdated);
        connect(m_client, &MaClient::playerRemoved, this, &PlayerListModel::onPlayerRemoved);
        connect(m_client, &MaClient::queueAdded, this, &PlayerListModel::onQueueAdded);
        connect(m_client, &MaClient::queueUpdated, this, &PlayerListModel::onQueueUpdated);
    }
}

PlayerListModel::~PlayerListModel() = default;

int PlayerListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return m_players.size();
}

QVariant PlayerListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_players.size()) {
        return QVariant();
    }
    const PlayerInfo &p = m_players.at(index.row());
    const QueueInfo *q = nullptr;
    const QString qid = resolveQueueIdForPlayer(p.playerId);
    if (!qid.isEmpty()) {
        auto it = m_queues.constFind(qid);
        if (it != m_queues.cend()) {
            q = &(*it);
        }
    }

    switch (role) {
    case PlayerIdRole:
        return p.playerId;
    case NameRole:
        return p.name;
    case ProviderRole:
        return p.provider;
    case TypeRole:
        return p.type;
    case AvailableRole:
        return p.available;
    case PoweredRole:
        return p.powered;
    case PlaybackStateRole:
        return q ? q->state : p.playbackState;
    case VolumeLevelRole:
        return p.volumeLevel;
    case VolumeMutedRole:
        return p.volumeMuted;
    case IsGroupRole:
        return p.isGroup();
    case SyncedToRole:
        return p.syncedTo;
    case ActiveSourceRole:
        return p.activeSource;
    case GroupMembersRole:
        return p.groupMembers;
    case CanGroupWithRole:
        return p.canGroupWith;
    case CurrentTitleRole:
        if (q && !q->currentItem.name.isEmpty()) {
            return q->currentItem.name;
        }
        return p.currentMedia.title;
    case CurrentArtistRole:
        if (q && !q->currentItem.artist.isEmpty()) {
            return q->currentItem.artist;
        }
        return p.currentMedia.artist;
    case CurrentImageUrlRole:
        if (q && !q->currentItem.imageUrl.isEmpty()) {
            return q->currentItem.imageUrl;
        }
        return p.currentMedia.imageUrl;
    case IsActiveSelectionRole:
        return p.playerId == m_activePlayerId;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> PlayerListModel::roleNames() const
{
    QHash<int, QByteArray> roles;
    roles.insert(PlayerIdRole, "playerId");
    roles.insert(NameRole, "name");
    roles.insert(ProviderRole, "provider");
    roles.insert(TypeRole, "playerType");
    roles.insert(AvailableRole, "available");
    roles.insert(PoweredRole, "powered");
    roles.insert(PlaybackStateRole, "playbackState");
    roles.insert(VolumeLevelRole, "volumeLevel");
    roles.insert(VolumeMutedRole, "volumeMuted");
    roles.insert(IsGroupRole, "isGroup");
    roles.insert(SyncedToRole, "syncedTo");
    roles.insert(ActiveSourceRole, "activeSource");
    roles.insert(GroupMembersRole, "groupMembers");
    roles.insert(CanGroupWithRole, "canGroupWith");
    roles.insert(CurrentTitleRole, "currentTitle");
    roles.insert(CurrentArtistRole, "currentArtist");
    roles.insert(CurrentImageUrlRole, "currentImageUrl");
    roles.insert(IsActiveSelectionRole, "isActiveSelection");
    return roles;
}

QString PlayerListModel::activePlayerId() const
{
    return m_activePlayerId;
}

QString PlayerListModel::activeQueueId() const
{
    return resolveQueueIdForPlayer(m_activePlayerId);
}

QString PlayerListModel::activePlayerName() const
{
    const PlayerInfo *p = activePlayer();
    return p ? p->name : QString();
}

bool PlayerListModel::hasActivePlayer() const
{
    return activePlayer() != nullptr;
}

bool PlayerListModel::hasActiveMedia() const
{
    const QueueInfo *q = activeQueue();
    if (q && (!q->currentItem.name.isEmpty() || q->items > 0)) {
        return true;
    }
    const PlayerInfo *p = activePlayer();
    return p && !p->currentMedia.title.isEmpty();
}

QString PlayerListModel::activePlaybackState() const
{
    const QueueInfo *q = activeQueue();
    if (q && !q->state.isEmpty()) {
        return q->state;
    }
    const PlayerInfo *p = activePlayer();
    return p ? p->playbackState : QStringLiteral("idle");
}

bool PlayerListModel::activeIsPlaying() const
{
    return activePlaybackState() == QLatin1String("playing");
}

QString PlayerListModel::activeTitle() const
{
    const QueueInfo *q = activeQueue();
    if (q && !q->currentItem.name.isEmpty()) {
        return q->currentItem.name;
    }
    const PlayerInfo *p = activePlayer();
    return p ? p->currentMedia.title : QString();
}

QString PlayerListModel::activeArtist() const
{
    const QueueInfo *q = activeQueue();
    if (q && !q->currentItem.artist.isEmpty()) {
        return q->currentItem.artist;
    }
    const PlayerInfo *p = activePlayer();
    return p ? p->currentMedia.artist : QString();
}

QString PlayerListModel::activeAlbum() const
{
    const QueueInfo *q = activeQueue();
    if (q && !q->currentItem.album.isEmpty()) {
        return q->currentItem.album;
    }
    const PlayerInfo *p = activePlayer();
    return p ? p->currentMedia.album : QString();
}

QString PlayerListModel::activeArtworkKey() const
{
    const QueueInfo *q = activeQueue();
    if (q && !q->currentItem.imageUrl.isEmpty()) {
        return q->currentItem.imageUrl;
    }
    const PlayerInfo *p = activePlayer();
    return p ? p->currentMedia.imageUrl : QString();
}

double PlayerListModel::activeDuration() const
{
    const QueueInfo *q = activeQueue();
    if (q && q->currentItem.duration > 0.0) {
        return q->currentItem.duration;
    }
    const PlayerInfo *p = activePlayer();
    return p ? p->currentMedia.duration : 0.0;
}

double PlayerListModel::activeElapsedTime() const
{
    double elapsed = m_elapsedBaseSec;
    if (activeIsPlaying()) {
        elapsed += static_cast<double>(m_elapsedClock.elapsed()) / 1000.0;
    }
    const double dur = activeDuration();
    if (dur > 0.0 && elapsed > dur) {
        elapsed = dur;
    }
    return qMax(0.0, elapsed);
}

bool PlayerListModel::activeShuffle() const
{
    const QueueInfo *q = activeQueue();
    return q ? q->shuffleEnabled : false;
}

QString PlayerListModel::activeRepeatMode() const
{
    const QueueInfo *q = activeQueue();
    return q ? q->repeatMode : QStringLiteral("off");
}

int PlayerListModel::activeVolume() const
{
    const PlayerInfo *p = activePlayer();
    return p ? p->volumeLevel : 0;
}

bool PlayerListModel::activeMuted() const
{
    const PlayerInfo *p = activePlayer();
    return p ? p->volumeMuted : false;
}

QString PlayerListModel::activeAudioBadge() const
{
    const QueueInfo *q = activeQueue();
    return q ? q->currentItem.audioBadge : QString();
}

QString PlayerListModel::activeItemUri() const
{
    const QueueInfo *q = activeQueue();
    if (q && !q->currentItem.uri.isEmpty()) {
        return q->currentItem.uri;
    }
    const PlayerInfo *p = activePlayer();
    return p ? p->currentMedia.uri : QString();
}

QString PlayerListModel::activeMediaType() const
{
    const QueueInfo *q = activeQueue();
    if (q && !q->currentItem.mediaType.isEmpty()) {
        return q->currentItem.mediaType;
    }
    const PlayerInfo *p = activePlayer();
    return p ? p->currentMedia.mediaType : QString();
}

QString PlayerListModel::activeItemId() const
{
    const QueueInfo *q = activeQueue();
    return q ? q->currentItem.itemId : QString();
}

QString PlayerListModel::activeProvider() const
{
    const QueueInfo *q = activeQueue();
    return q ? q->currentItem.provider : QString();
}

bool PlayerListModel::activeIsGroup() const
{
    const PlayerInfo *p = activePlayer();
    return p ? p->isGroup() : false;
}

int PlayerListModel::activeQueueCount() const
{
    const QueueInfo *q = activeQueue();
    return q ? q->items : 0;
}

int PlayerListModel::activeQueueIndex() const
{
    const QueueInfo *q = activeQueue();
    return q ? q->currentIndex : -1;
}

QString PlayerListModel::resolveLeaderPlayerId(const QString &playerId) const
{
    if (playerId.isEmpty()) {
        return QString();
    }
    QString currentId = playerId;
    for (int hop = 0; hop < 4; ++hop) {
        const PlayerInfo *p = findPlayer(currentId);
        if (!p) {
            break;
        }
        if (!p->syncedTo.isEmpty() && p->syncedTo != currentId) {
            currentId = p->syncedTo;
            continue;
        }
        if (!p->activeGroup.isEmpty() && p->activeGroup != currentId && findPlayer(p->activeGroup)) {
            currentId = p->activeGroup;
            continue;
        }
        break;
    }
    return currentId;
}

QString PlayerListModel::resolveQueueIdForPlayer(const QString &playerId) const
{
    if (playerId.isEmpty()) {
        return QString();
    }
    const QString leaderId = resolveLeaderPlayerId(playerId);
    const PlayerInfo *leader = findPlayer(leaderId);
    if (leader) {
        if (!leader->activeSource.isEmpty() && m_queues.contains(leader->activeSource)) {
            return leader->activeSource;
        }
        if (!leader->currentMedia.queueId.isEmpty() && m_queues.contains(leader->currentMedia.queueId)) {
            return leader->currentMedia.queueId;
        }
    }
    if (m_queues.contains(leaderId)) {
        return leaderId;
    }
    if (m_queues.contains(playerId)) {
        return playerId;
    }
    return leaderId;
}

QVariantMap PlayerListModel::playerDetails(const QString &playerId) const
{
    QVariantMap m;
    const PlayerInfo *p = findPlayer(playerId);
    if (!p) {
        return m;
    }
    m.insert(QStringLiteral("playerId"), p->playerId);
    m.insert(QStringLiteral("name"), p->name);
    m.insert(QStringLiteral("provider"), p->provider);
    m.insert(QStringLiteral("type"), p->type);
    m.insert(QStringLiteral("available"), p->available);
    m.insert(QStringLiteral("powered"), p->powered);
    m.insert(QStringLiteral("volumeLevel"), p->volumeLevel);
    m.insert(QStringLiteral("volumeMuted"), p->volumeMuted);
    m.insert(QStringLiteral("isGroup"), p->isGroup());
    m.insert(QStringLiteral("syncedTo"), p->syncedTo);
    m.insert(QStringLiteral("groupMembers"), p->groupMembers);
    m.insert(QStringLiteral("canGroupWith"), p->canGroupWith);
    m.insert(QStringLiteral("leaderPlayerId"), resolveLeaderPlayerId(p->playerId));
    m.insert(QStringLiteral("queueId"), resolveQueueIdForPlayer(p->playerId));
    return m;
}

QVariantList PlayerListModel::availableGroupCandidates(const QString &targetPlayerId) const
{
    QVariantList out;
    const PlayerInfo *target = findPlayer(targetPlayerId);
    if (!target) {
        return out;
    }
    for (const PlayerInfo &candidate : m_players) {
        if (candidate.playerId == targetPlayerId) {
            continue;
        }
        if (!target->canGroupWith.isEmpty() && !target->canGroupWith.contains(candidate.playerId)) {
            continue;
        }
        const bool isMember = target->groupMembers.contains(candidate.playerId)
                              || candidate.syncedTo == targetPlayerId;
        QVariantMap row;
        row.insert(QStringLiteral("playerId"), candidate.playerId);
        row.insert(QStringLiteral("name"), candidate.name);
        row.insert(QStringLiteral("available"), candidate.available);
        row.insert(QStringLiteral("isMember"), isMember);
        out.append(row);
    }
    return out;
}

void PlayerListModel::refresh()
{
    if (!m_client || m_client->state() != MaClient::ClientState::Ready) {
        return;
    }

    m_client->sendCommand(QStringLiteral("players/all"), QJsonObject(),
                          [this](const QJsonValue &res, const QString &err) {
        if (!err.isEmpty() || !res.isArray()) {
            return;
        }
        const QString prevQueue = activeQueueId();
        beginResetModel();
        m_players.clear();
        const QJsonArray arr = res.toArray();
        m_players.reserve(arr.size());
        for (const QJsonValue &v : arr) {
            if (v.isObject()) {
                m_players.append(MaJson::parsePlayerInfo(v.toObject()));
            }
        }
        std::sort(m_players.begin(), m_players.end(), [](const PlayerInfo &a, const PlayerInfo &b) {
            if (a.available != b.available) {
                return a.available > b.available;
            }
            return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
        });
        endResetModel();

        ensureActiveSelection();
        emitActiveStateChanges(prevQueue);
    });

    m_client->sendCommand(QStringLiteral("player_queues/all"), QJsonObject(),
                          [this](const QJsonValue &res, const QString &err) {
        if (!err.isEmpty() || !res.isArray()) {
            return;
        }
        const QString prevQueue = activeQueueId();
        m_queues.clear();
        const QJsonArray arr = res.toArray();
        for (const QJsonValue &v : arr) {
            if (v.isObject()) {
                const QueueInfo q = MaJson::parseQueueInfo(v.toObject());
                if (!q.queueId.isEmpty()) {
                    m_queues.insert(q.queueId, q);
                }
            }
        }
        if (!m_players.isEmpty()) {
            emit dataChanged(index(0), index(m_players.size() - 1));
        }
        emitActiveStateChanges(prevQueue);
    });
}

void PlayerListModel::clear()
{
    const QString prevQueue = activeQueueId();
    beginResetModel();
    m_players.clear();
    endResetModel();
    m_queues.clear();
    m_activePlayerId.clear();
    m_tickTimer.stop();
    emitActiveStateChanges(prevQueue);
}

void PlayerListModel::selectPlayer(const QString &playerId)
{
    if (playerId.isEmpty() || playerId == m_activePlayerId || !findPlayer(playerId)) {
        return;
    }
    const QString prevQueue = activeQueueId();
    m_activePlayerId = playerId;
    if (m_settings) {
        m_settings->setLastPlayerId(playerId);
    }
    if (!m_players.isEmpty()) {
        emit dataChanged(index(0), index(m_players.size() - 1), {IsActiveSelectionRole});
    }
    emitActiveStateChanges(prevQueue);
}

void PlayerListModel::playPause(const QString &playerId)
{
    const QString targetId = playerId.isEmpty() ? m_activePlayerId : playerId;
    const QString qid = resolveQueueIdForPlayer(targetId);
    if (!qid.isEmpty() && m_queues.contains(qid)) {
        const QString st = m_queues.value(qid).state;
        sendSimpleQueueCmd(st == QLatin1String("playing")
                               ? QStringLiteral("player_queues/pause")
                               : QStringLiteral("player_queues/play"),
                           targetId);
        return;
    }
    sendSimplePlayerCmd(QStringLiteral("players/cmd/play_pause"), targetId);
}

void PlayerListModel::nextTrack(const QString &playerId)
{
    const QString targetId = playerId.isEmpty() ? m_activePlayerId : playerId;
    const QString qid = resolveQueueIdForPlayer(targetId);
    if (!qid.isEmpty() && m_queues.contains(qid)) {
        sendSimpleQueueCmd(QStringLiteral("player_queues/next"), targetId);
    } else {
        sendSimplePlayerCmd(QStringLiteral("players/cmd/next"), targetId);
    }
}

void PlayerListModel::previousTrack(const QString &playerId)
{
    const QString targetId = playerId.isEmpty() ? m_activePlayerId : playerId;
    const QString qid = resolveQueueIdForPlayer(targetId);
    if (!qid.isEmpty() && m_queues.contains(qid)) {
        sendSimpleQueueCmd(QStringLiteral("player_queues/previous"), targetId);
    } else {
        sendSimplePlayerCmd(QStringLiteral("players/cmd/previous"), targetId);
    }
}

void PlayerListModel::seek(double positionSeconds, const QString &playerId)
{
    if (!m_client) {
        return;
    }
    const QString targetId = playerId.isEmpty() ? m_activePlayerId : playerId;
    const QString qid = resolveQueueIdForPlayer(targetId);
    const int pos = qMax(0, static_cast<int>(positionSeconds + 0.5));
    if (!qid.isEmpty() && m_queues.contains(qid)) {
        QJsonObject args;
        args.insert(QStringLiteral("queue_id"), qid);
        args.insert(QStringLiteral("position"), pos);
        m_client->sendCommand(QStringLiteral("player_queues/seek"), args,
                              [this](const QJsonValue &, const QString &err) {
            if (!err.isEmpty()) {
                emit commandError(err);
            }
        });
    } else {
        const QString leaderId = resolveLeaderPlayerId(targetId);
        if (leaderId.isEmpty()) {
            return;
        }
        QJsonObject args;
        args.insert(QStringLiteral("player_id"), leaderId);
        args.insert(QStringLiteral("position"), pos);
        m_client->sendCommand(QStringLiteral("players/cmd/seek"), args,
                              [this](const QJsonValue &, const QString &err) {
            if (!err.isEmpty()) {
                emit commandError(err);
            }
        });
    }
}

void PlayerListModel::setVolume(const QString &playerId, int volumeLevel)
{
    if (!m_client) {
        return;
    }
    const QString targetId = playerId.isEmpty() ? m_activePlayerId : playerId;
    if (targetId.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("player_id"), targetId);
    args.insert(QStringLiteral("volume_level"), qBound(0, volumeLevel, 100));
    m_client->sendCommand(QStringLiteral("players/cmd/volume_set"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::toggleMute(const QString &playerId)
{
    if (!m_client) {
        return;
    }
    const QString targetId = playerId.isEmpty() ? m_activePlayerId : playerId;
    const PlayerInfo *p = findPlayer(targetId);
    if (!p) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("player_id"), targetId);
    args.insert(QStringLiteral("muted"), !p->volumeMuted);
    m_client->sendCommand(QStringLiteral("players/cmd/volume_mute"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::togglePower(const QString &playerId)
{
    if (!m_client) {
        return;
    }
    const QString targetId = playerId.isEmpty() ? m_activePlayerId : playerId;
    const PlayerInfo *p = findPlayer(targetId);
    if (!p) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("player_id"), targetId);
    args.insert(QStringLiteral("powered"), !p->powered);
    m_client->sendCommand(QStringLiteral("players/cmd/power"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::toggleShuffle(const QString &playerId)
{
    if (!m_client) {
        return;
    }
    const QString targetId = playerId.isEmpty() ? m_activePlayerId : playerId;
    const QString qid = resolveQueueIdForPlayer(targetId);
    if (qid.isEmpty()) {
        return;
    }
    const bool current = m_queues.contains(qid) ? m_queues.value(qid).shuffleEnabled : false;
    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    args.insert(QStringLiteral("shuffle_enabled"), !current);
    m_client->sendCommand(QStringLiteral("player_queues/shuffle"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::cycleRepeat(const QString &playerId)
{
    if (!m_client) {
        return;
    }
    const QString targetId = playerId.isEmpty() ? m_activePlayerId : playerId;
    const QString qid = resolveQueueIdForPlayer(targetId);
    if (qid.isEmpty()) {
        return;
    }
    const QString cur = m_queues.contains(qid) ? m_queues.value(qid).repeatMode : QStringLiteral("off");
    QString nextMode = QStringLiteral("all");
    if (cur == QLatin1String("all")) {
        nextMode = QStringLiteral("one");
    } else if (cur == QLatin1String("one")) {
        nextMode = QStringLiteral("off");
    }
    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    args.insert(QStringLiteral("repeat_mode"), nextMode);
    m_client->sendCommand(QStringLiteral("player_queues/repeat"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::setGroupMembers(const QString &targetPlayerId,
                                      const QStringList &addIds,
                                      const QStringList &removeIds)
{
    if (!m_client || targetPlayerId.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("target_player"), targetPlayerId);
    if (!addIds.isEmpty()) {
        args.insert(QStringLiteral("player_ids_to_add"), QJsonArray::fromStringList(addIds));
    }
    if (!removeIds.isEmpty()) {
        args.insert(QStringLiteral("player_ids_to_remove"), QJsonArray::fromStringList(removeIds));
    }
    m_client->sendCommand(QStringLiteral("players/cmd/set_members"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::playMedia(const QVariant &mediaUriOrList,
                                const QString &option,
                                bool radioMode,
                                const QString &startItem,
                                const QString &queueIdOverride)
{
    if (!m_client) {
        return;
    }
    const QString qid = queueIdOverride.isEmpty() ? activeQueueId() : queueIdOverride;
    if (qid.isEmpty()) {
        emit commandError(QStringLiteral("No active player selected"));
        return;
    }

    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    if (mediaUriOrList.type() == QVariant::StringList || mediaUriOrList.type() == QVariant::List) {
        QJsonArray arr;
        const QVariantList vl = mediaUriOrList.toList();
        for (const QVariant &v : vl) {
            const QString s = v.toString();
            if (!s.isEmpty()) {
                arr.append(s);
            }
        }
        args.insert(QStringLiteral("media"), arr);
    } else {
        args.insert(QStringLiteral("media"), mediaUriOrList.toString());
    }
    args.insert(QStringLiteral("option"), option.isEmpty() ? QStringLiteral("play") : option);
    if (radioMode) {
        args.insert(QStringLiteral("radio_mode"), true);
    }
    if (!startItem.isEmpty()) {
        args.insert(QStringLiteral("start_item"), startItem);
    }

    m_client->sendCommand(QStringLiteral("player_queues/play_media"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::playQueueIndex(int indexOrZeroBased, const QString &queueIdOverride)
{
    if (!m_client) {
        return;
    }
    const QString qid = queueIdOverride.isEmpty() ? activeQueueId() : queueIdOverride;
    if (qid.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    args.insert(QStringLiteral("index"), indexOrZeroBased);
    m_client->sendCommand(QStringLiteral("player_queues/play_index"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::clearQueue(const QString &queueIdOverride)
{
    if (!m_client) {
        return;
    }
    const QString qid = queueIdOverride.isEmpty() ? activeQueueId() : queueIdOverride;
    if (qid.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    m_client->sendCommand(QStringLiteral("player_queues/clear"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::deleteQueueItem(const QString &queueItemId, const QString &queueIdOverride)
{
    if (!m_client || queueItemId.isEmpty()) {
        return;
    }
    const QString qid = queueIdOverride.isEmpty() ? activeQueueId() : queueIdOverride;
    if (qid.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    args.insert(QStringLiteral("item_id_or_index"), queueItemId);
    m_client->sendCommand(QStringLiteral("player_queues/delete_item"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::moveQueueItem(const QString &queueItemId, int posShift, const QString &queueIdOverride)
{
    if (!m_client || queueItemId.isEmpty() || posShift == 0) {
        return;
    }
    const QString qid = queueIdOverride.isEmpty() ? activeQueueId() : queueIdOverride;
    if (qid.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    args.insert(QStringLiteral("queue_item_id"), queueItemId);
    args.insert(QStringLiteral("pos_shift"), posShift);
    m_client->sendCommand(QStringLiteral("player_queues/move_item"), args,
                          [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::onPlayerAdded(const QJsonObject &obj)
{
    onPlayerUpdated(obj);
}

void PlayerListModel::onPlayerUpdated(const QJsonObject &obj)
{
    const PlayerInfo p = MaJson::parsePlayerInfo(obj);
    if (p.playerId.isEmpty()) {
        return;
    }
    const QString prevQueue = activeQueueId();
    const int idx = findPlayerIndex(p.playerId);
    if (idx >= 0) {
        m_players[idx] = p;
        emit dataChanged(index(idx), index(idx));
    } else {
        const int row = m_players.size();
        beginInsertRows(QModelIndex(), row, row);
        m_players.append(p);
        endInsertRows();
    }
    ensureActiveSelection();
    emitActiveStateChanges(prevQueue);
}

void PlayerListModel::onPlayerRemoved(const QString &playerId)
{
    const int idx = findPlayerIndex(playerId);
    if (idx < 0) {
        return;
    }
    const QString prevQueue = activeQueueId();
    beginRemoveRows(QModelIndex(), idx, idx);
    m_players.removeAt(idx);
    endRemoveRows();

    if (m_activePlayerId == playerId) {
        m_activePlayerId.clear();
        ensureActiveSelection();
    }
    emitActiveStateChanges(prevQueue);
}

void PlayerListModel::onQueueAdded(const QJsonObject &obj)
{
    onQueueUpdated(obj);
}

void PlayerListModel::onQueueUpdated(const QJsonObject &obj)
{
    const QueueInfo q = MaJson::parseQueueInfo(obj);
    if (q.queueId.isEmpty()) {
        return;
    }
    const QString prevQueue = activeQueueId();
    m_queues.insert(q.queueId, q);

    for (int i = 0; i < m_players.size(); ++i) {
        if (resolveQueueIdForPlayer(m_players.at(i).playerId) == q.queueId) {
            emit dataChanged(index(i), index(i));
        }
    }
    emitActiveStateChanges(prevQueue);
}

void PlayerListModel::onElapsedTick()
{
    emit activeProgressChanged();
}

int PlayerListModel::findPlayerIndex(const QString &playerId) const
{
    for (int i = 0; i < m_players.size(); ++i) {
        if (m_players.at(i).playerId == playerId) {
            return i;
        }
    }
    return -1;
}

const PlayerInfo *PlayerListModel::findPlayer(const QString &playerId) const
{
    const int idx = findPlayerIndex(playerId);
    return idx >= 0 ? &m_players.at(idx) : nullptr;
}

const QueueInfo *PlayerListModel::activeQueue() const
{
    const QString qid = activeQueueId();
    if (qid.isEmpty()) {
        return nullptr;
    }
    auto it = m_queues.constFind(qid);
    return it != m_queues.cend() ? &(*it) : nullptr;
}

const PlayerInfo *PlayerListModel::activePlayer() const
{
    return findPlayer(m_activePlayerId);
}

void PlayerListModel::ensureActiveSelection()
{
    if (!m_activePlayerId.isEmpty() && findPlayer(m_activePlayerId)) {
        return;
    }
    if (m_players.isEmpty()) {
        return;
    }
    if (m_settings) {
        const QString saved = m_settings->lastPlayerId();
        if (!saved.isEmpty() && findPlayer(saved)) {
            m_activePlayerId = saved;
            return;
        }
    }
    for (const PlayerInfo &p : m_players) {
        if (p.available && p.playbackState == QLatin1String("playing")) {
            m_activePlayerId = p.playerId;
            return;
        }
    }
    for (const PlayerInfo &p : m_players) {
        if (p.available && p.powered) {
            m_activePlayerId = p.playerId;
            return;
        }
    }
    m_activePlayerId = m_players.first().playerId;
}

void PlayerListModel::updateElapsedBase(const QString &queueOrPlayerId,
                                        double elapsedSec,
                                        const QString &state)
{
    Q_UNUSED(queueOrPlayerId)
    m_elapsedBaseSec = elapsedSec;
    m_elapsedClock.restart();
    if (state == QLatin1String("playing")) {
        if (!m_tickTimer.isActive()) {
            m_tickTimer.start();
        }
    } else {
        m_tickTimer.stop();
    }
}

void PlayerListModel::emitActiveStateChanges(const QString &previousQueueId)
{
    const QueueInfo *q = activeQueue();
    const PlayerInfo *p = activePlayer();
    const double baseElapsed = q ? q->elapsedTime : (p ? p->elapsedTime : 0.0);
    updateElapsedBase(activeQueueId(), baseElapsed, activePlaybackState());

    emit activePlayerChanged();
    emit activeMediaChanged();
    emit activeProgressChanged();

    const QString curQueue = activeQueueId();
    if (curQueue != previousQueueId || curQueue != m_lastEmittedQueueId) {
        m_lastEmittedQueueId = curQueue;
        emit activeQueueIdChanged(curQueue);
    }
}

void PlayerListModel::sendSimpleQueueCmd(const QString &cmd, const QString &playerId)
{
    if (!m_client) {
        return;
    }
    const QString qid = resolveQueueIdForPlayer(playerId);
    if (qid.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    m_client->sendCommand(cmd, args, [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

void PlayerListModel::sendSimplePlayerCmd(const QString &cmd, const QString &playerId)
{
    if (!m_client) {
        return;
    }
    const QString leaderId = resolveLeaderPlayerId(playerId);
    if (leaderId.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("player_id"), leaderId);
    m_client->sendCommand(cmd, args, [this](const QJsonValue &, const QString &err) {
        if (!err.isEmpty()) {
            emit commandError(err);
        }
    });
}

} // namespace ma
