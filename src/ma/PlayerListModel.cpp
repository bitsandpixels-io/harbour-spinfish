#include "ma/PlayerListModel.h"

#include "app/SettingsStore.h"
#include "ma/MaClient.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>

#include <algorithm>

#ifdef __linux__
#include <time.h>
#endif

namespace ma {

namespace {
#if defined(__linux__) && defined(CLOCK_BOOTTIME)
bool readBootTimeMs(qint64 &outMs)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) {
        return false;
    }
    outMs = static_cast<qint64>(ts.tv_sec) * 1000LL + static_cast<qint64>(ts.tv_nsec) / 1000000LL;
    return true;
}
#endif

bool playerSortLess(const PlayerInfo &a, const PlayerInfo &b)
{
    if (a.available != b.available) {
        return a.available > b.available;
    }
    const int foldedCmp = QString::localeAwareCompare(a.name.toCaseFolded(), b.name.toCaseFolded());
    if (foldedCmp != 0) {
        return foldedCmp < 0;
    }
    const int exactCmp = QString::localeAwareCompare(a.name, b.name);
    if (exactCmp != 0) {
        return exactCmp < 0;
    }
    return a.playerId < b.playerId;
}
} // namespace

PlayerListModel::PlayerListModel(MaClient *client,
                                 SettingsStore *settings,
                                 QObject *parent)
    : QAbstractListModel(parent)
    , m_client(client)
    , m_settings(settings)
{
    m_elapsedClock.start();
#if defined(__linux__) && defined(CLOCK_BOOTTIME)
    qint64 bootMs = 0;
    if (readBootTimeMs(bootMs)) {
        m_bootOriginMs = bootMs;
        m_useBootTime = true;
    }
#endif
    m_tickTimer.setTimerType(Qt::CoarseTimer);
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
    return hasPlayer(m_activePlayerId);
}

bool PlayerListModel::hasActiveMedia() const
{
    return hasMediaForPlayer(m_activePlayerId);
}

QString PlayerListModel::activePlaybackState() const
{
    return playbackStateForPlayer(m_activePlayerId);
}

bool PlayerListModel::activeIsPlaying() const
{
    return activePlaybackState() == QLatin1String("playing");
}

QString PlayerListModel::activeTitle() const
{
    return titleForPlayer(m_activePlayerId);
}

QString PlayerListModel::activeArtist() const
{
    return artistForPlayer(m_activePlayerId);
}

QString PlayerListModel::activeAlbum() const
{
    return albumForPlayer(m_activePlayerId);
}

QString PlayerListModel::activeArtworkKey() const
{
    return artworkKeyForPlayer(m_activePlayerId);
}

double PlayerListModel::activeDuration() const
{
    return durationForPlayer(m_activePlayerId);
}

double PlayerListModel::activeElapsedTime() const
{
    return elapsedTimeForPlayer(m_activePlayerId);
}

bool PlayerListModel::activeShuffle() const
{
    return shuffleForPlayer(m_activePlayerId);
}

QString PlayerListModel::activeRepeatMode() const
{
    return repeatModeForPlayer(m_activePlayerId);
}

int PlayerListModel::activeVolume() const
{
    return volumeForPlayer(m_activePlayerId);
}

bool PlayerListModel::activeMuted() const
{
    return mutedForPlayer(m_activePlayerId);
}

QString PlayerListModel::activeAudioBadge() const
{
    const QueueInfo *q = activeQueue();
    return q ? q->currentItem.audioBadge : QString();
}

QString PlayerListModel::activeItemUri() const
{
    return itemUriForPlayer(m_activePlayerId);
}

QString PlayerListModel::localPlayerId() const
{
    if (!m_settings || !m_settings->sendspinEnabled()) {
        return QString();
    }
    const QString cid = m_settings->clientId();
    if (cid.isEmpty()) {
        return QString();
    }
    // Prefer exact case-sensitive match (base64url X25519 client_id), with a
    // case-insensitive fallback for legacy UUID client IDs.
    for (const PlayerInfo &p : m_players) {
        if (p.playerId == cid) {
            return p.playerId;
        }
    }
    for (const PlayerInfo &p : m_players) {
        if (p.playerId.compare(cid, Qt::CaseInsensitive) == 0) {
            return p.playerId;
        }
    }
    return QString();
}

bool PlayerListModel::hasPlayer(const QString &playerId) const
{
    return !playerId.isEmpty() && findPlayer(playerId) != nullptr;
}

bool PlayerListModel::hasMediaForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    if (q && (!q->currentItem.name.isEmpty() || q->items > 0)) {
        return true;
    }
    const PlayerInfo *p = findPlayer(playerId);
    return p && !p->currentMedia.title.isEmpty();
}

QString PlayerListModel::playbackStateForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    if (q && !q->state.isEmpty()) {
        return q->state;
    }
    const PlayerInfo *p = findPlayer(playerId);
    return p ? p->playbackState : QStringLiteral("idle");
}

QString PlayerListModel::titleForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    if (q && !q->currentItem.name.isEmpty()) {
        return q->currentItem.name;
    }
    const PlayerInfo *p = findPlayer(playerId);
    return p ? p->currentMedia.title : QString();
}

QString PlayerListModel::artistForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    if (q && !q->currentItem.artist.isEmpty()) {
        return q->currentItem.artist;
    }
    const PlayerInfo *p = findPlayer(playerId);
    return p ? p->currentMedia.artist : QString();
}

QString PlayerListModel::albumForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    if (q && !q->currentItem.album.isEmpty()) {
        return q->currentItem.album;
    }
    const PlayerInfo *p = findPlayer(playerId);
    return p ? p->currentMedia.album : QString();
}

QString PlayerListModel::artworkKeyForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    if (q && !q->currentItem.imageUrl.isEmpty()) {
        return q->currentItem.imageUrl;
    }
    const PlayerInfo *p = findPlayer(playerId);
    return p ? p->currentMedia.imageUrl : QString();
}

double PlayerListModel::durationForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    if (q && q->currentItem.duration > 0.0) {
        return q->currentItem.duration;
    }
    const PlayerInfo *p = findPlayer(playerId);
    return p ? p->currentMedia.duration : 0.0;
}

double PlayerListModel::elapsedTimeForPlayer(const QString &playerId) const
{
    const QString qid = resolveQueueIdForPlayer(playerId);
    const QString key = !qid.isEmpty() ? qid : playerId;
    double elapsed = 0.0;
    const auto it = m_elapsedByKey.constFind(key);
    if (it != m_elapsedByKey.cend()) {
        elapsed = it->baseSec;
        if (it->playing) {
            const qint64 deltaMs = qMax<qint64>(0, nowMonoMs() - it->updatedMonoMs);
            elapsed += static_cast<double>(deltaMs) / 1000.0;
        }
    } else {
        const QueueInfo *q = queueForPlayer(playerId);
        const PlayerInfo *p = findPlayer(playerId);
        elapsed = q ? q->elapsedTime : (p ? p->elapsedTime : 0.0);
    }
    const double dur = durationForPlayer(playerId);
    if (dur > 0.0 && elapsed > dur) {
        elapsed = dur;
    }
    return qMax(0.0, elapsed);
}

bool PlayerListModel::shuffleForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    return q ? q->shuffleEnabled : false;
}

QString PlayerListModel::repeatModeForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    return q ? q->repeatMode : QStringLiteral("off");
}

int PlayerListModel::volumeForPlayer(const QString &playerId) const
{
    const PlayerInfo *p = findPlayer(playerId);
    return p ? p->volumeLevel : 0;
}

bool PlayerListModel::mutedForPlayer(const QString &playerId) const
{
    const PlayerInfo *p = findPlayer(playerId);
    return p ? p->volumeMuted : false;
}

QString PlayerListModel::itemUriForPlayer(const QString &playerId) const
{
    const QueueInfo *q = queueForPlayer(playerId);
    if (q && !q->currentItem.uri.isEmpty()) {
        return q->currentItem.uri;
    }
    const PlayerInfo *p = findPlayer(playerId);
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
    // Synced players delegate queue ownership to their group leader. Cap hops at 4
    // so a cyclic server payload can't trap us in an endless loop.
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
    // A player's active queue may be an external source/group queue rather than
    // playerId itself—check activeSource and currentMedia.queueId before falling back.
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

void PlayerListModel::setUiActive(bool active)
{
    if (m_uiActive == active) {
        return;
    }
    m_uiActive = active;
    updateTickTimerState();
    if (m_uiActive && hasActiveMedia()) {
        emit activeProgressChanged();
    }
}

void PlayerListModel::refresh()
{
    if (!m_client || m_client->state() != MaClient::ClientState::Ready) {
        return;
    }

    const quint64 gen = ++m_refreshGeneration;
    QPointer<PlayerListModel> guard(this);

    m_client->sendCommand(QStringLiteral("players/all"), QJsonObject(), this,
                          [guard, gen](const QJsonValue &res, const QString &err) {
        if (!guard || gen != guard->m_refreshGeneration) {
            return;
        }
        if (!err.isEmpty()) {
            emit guard->commandError(err);
            return;
        }
        if (!res.isArray()) {
            return;
        }
        const QString prevQueue = guard->activeQueueId();
        guard->beginResetModel();
        guard->m_players.clear();
        const QJsonArray arr = res.toArray();
        guard->m_players.reserve(arr.size());
        for (const QJsonValue &v : arr) {
            if (v.isObject()) {
                const PlayerInfo pi = MaJson::parsePlayerInfo(v.toObject());
                guard->updateElapsedTracking(pi.playerId, pi.elapsedTime, pi.playbackState);
                guard->m_players.append(pi);
            }
        }
        std::sort(guard->m_players.begin(), guard->m_players.end(), playerSortLess);
        guard->endResetModel();

        guard->ensureActiveSelection();
        guard->emitActiveStateChanges(prevQueue);
    });

    m_client->sendCommand(QStringLiteral("player_queues/all"), QJsonObject(), this,
                          [guard, gen](const QJsonValue &res, const QString &err) {
        if (!guard || gen != guard->m_refreshGeneration) {
            return;
        }
        if (!err.isEmpty()) {
            emit guard->commandError(err);
            return;
        }
        if (!res.isArray()) {
            return;
        }
        const QString prevQueue = guard->activeQueueId();
        guard->m_queues.clear();
        const QJsonArray arr = res.toArray();
        for (const QJsonValue &v : arr) {
            if (v.isObject()) {
                const QueueInfo q = MaJson::parseQueueInfo(v.toObject());
                if (!q.queueId.isEmpty()) {
                    guard->m_queues.insert(q.queueId, q);
                    guard->updateElapsedTracking(q.queueId, q.elapsedTime, q.state);
                }
            }
        }
        if (!guard->m_players.isEmpty()) {
            emit guard->dataChanged(guard->index(0), guard->index(guard->m_players.size() - 1));
        }
        guard->emitActiveStateChanges(prevQueue);
    });
}

void PlayerListModel::clear()
{
    ++m_refreshGeneration;
    const QString prevQueue = activeQueueId();
    beginResetModel();
    m_players.clear();
    endResetModel();
    m_queues.clear();
    m_elapsedByKey.clear();
    m_activePlayerId.clear();
    m_startupLocalPending = true;
    m_userSelectedPlayer = false;
    m_tickTimer.stop();
    emitActiveStateChanges(prevQueue);
}

void PlayerListModel::selectPlayer(const QString &playerId)
{
    if (playerId.isEmpty() || !findPlayer(playerId)) {
        return;
    }
    m_userSelectedPlayer = true;
    m_startupLocalPending = false;
    if (playerId == m_activePlayerId) {
        if (m_settings) {
            m_settings->setLastPlayerId(playerId);
        }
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
    QPointer<PlayerListModel> guard(this);
    if (!qid.isEmpty() && m_queues.contains(qid)) {
        QJsonObject args;
        args.insert(QStringLiteral("queue_id"), qid);
        args.insert(QStringLiteral("position"), pos);
        m_client->sendCommand(QStringLiteral("player_queues/seek"), args, this,
                              [guard](const QJsonValue &, const QString &err) {
            if (guard && !err.isEmpty()) {
                emit guard->commandError(err);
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
        m_client->sendCommand(QStringLiteral("players/cmd/seek"), args, this,
                              [guard](const QJsonValue &, const QString &err) {
            if (guard && !err.isEmpty()) {
                emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("players/cmd/volume_set"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("players/cmd/volume_mute"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("players/cmd/power"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/shuffle"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/repeat"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("players/cmd/set_members"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
        emit commandError(tr("No active player selected"));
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

    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/play_media"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/play_index"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/clear"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/delete_item"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/move_item"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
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
    updateElapsedTracking(p.playerId, p.elapsedTime, p.playbackState);
    const QString prevQueue = activeQueueId();
    const int idx = findPlayerIndex(p.playerId);
    // Keep rows stable while reordering on availability/name changes using beginMoveRows
    // instead of a full reset so QML delegates don't lose scroll position or menus.
    if (idx >= 0) {
        const bool orderAffected = (m_players[idx].available != p.available
                                    || m_players[idx].name != p.name);
        m_players[idx] = p;
        if (orderAffected && m_players.size() > 1) {
            int newPos = 0;
            for (int i = 0; i < m_players.size(); ++i) {
                if (i == idx) {
                    continue;
                }
                if (playerSortLess(m_players.at(i), p)) {
                    ++newPos;
                }
            }
            if (newPos != idx) {
                const int destRow = (newPos > idx) ? (newPos + 1) : newPos;
                beginMoveRows(QModelIndex(), idx, idx, QModelIndex(), destRow);
                const PlayerInfo moved = m_players.takeAt(idx);
                m_players.insert(newPos, moved);
                endMoveRows();
                emit dataChanged(index(newPos), index(newPos));
            } else {
                emit dataChanged(index(idx), index(idx));
            }
        } else {
            emit dataChanged(index(idx), index(idx));
        }
    } else {
        int insertPos = 0;
        while (insertPos < m_players.size() && playerSortLess(m_players.at(insertPos), p)) {
            ++insertPos;
        }
        beginInsertRows(QModelIndex(), insertPos, insertPos);
        m_players.insert(insertPos, p);
        endInsertRows();
    }
    const QString prevActiveId = m_activePlayerId;
    ensureActiveSelection();
    if (m_activePlayerId != prevActiveId && !m_players.isEmpty()) {
        emit dataChanged(index(0), index(m_players.size() - 1), {IsActiveSelectionRole});
    }
    emitActiveStateChanges(prevQueue);
}

void PlayerListModel::onPlayerRemoved(const QString &playerId)
{
    const int idx = findPlayerIndex(playerId);
    if (idx < 0) {
        return;
    }
    const QString prevQueue = activeQueueId();
    const QString prevActiveId = m_activePlayerId;
    beginRemoveRows(QModelIndex(), idx, idx);
    m_players.removeAt(idx);
    endRemoveRows();

    if (m_activePlayerId == playerId) {
        m_activePlayerId.clear();
        ensureActiveSelection();
    }
    if (m_activePlayerId != prevActiveId && !m_players.isEmpty()) {
        emit dataChanged(index(0), index(m_players.size() - 1), {IsActiveSelectionRole});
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
    updateElapsedTracking(q.queueId, q.elapsedTime, q.state);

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

qint64 PlayerListModel::nowMonoMs() const
{
#if defined(__linux__) && defined(CLOCK_BOOTTIME)
    if (m_useBootTime) {
        qint64 bootMs = 0;
        if (readBootTimeMs(bootMs)) {
            return bootMs - m_bootOriginMs;
        }
    }
#endif
    return m_elapsedClock.elapsed();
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

const QueueInfo *PlayerListModel::queueForPlayer(const QString &playerId) const
{
    const QString qid = resolveQueueIdForPlayer(playerId);
    if (qid.isEmpty()) {
        return nullptr;
    }
    auto it = m_queues.constFind(qid);
    return it != m_queues.cend() ? &(*it) : nullptr;
}

const QueueInfo *PlayerListModel::activeQueue() const
{
    return queueForPlayer(m_activePlayerId);
}

const PlayerInfo *PlayerListModel::activePlayer() const
{
    return findPlayer(m_activePlayerId);
}

void PlayerListModel::ensureActiveSelection()
{
    if (m_players.isEmpty()) {
        return;
    }

    // Prefer the local Sendspin player on startup when local playback is enabled,
    // even if a provisional fallback was chosen before Sendspin finished connecting.
    const bool localEnabled = (m_settings && m_settings->sendspinEnabled());
    if (!localEnabled) {
        m_startupLocalPending = false;
    } else if (m_startupLocalPending && !m_userSelectedPlayer) {
        const QString localId = localPlayerId();
        if (!localId.isEmpty()) {
            const PlayerInfo *lp = findPlayer(localId);
            if (lp && lp->available) {
                m_activePlayerId = localId;
                m_startupLocalPending = false;
                return;
            }
        }
    }

    if (!m_activePlayerId.isEmpty() && findPlayer(m_activePlayerId)) {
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
    const QString localId = localPlayerId();
    if (!localId.isEmpty()) {
        const PlayerInfo *lp = findPlayer(localId);
        if (lp && lp->available) {
            m_activePlayerId = localId;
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

void PlayerListModel::updateElapsedTracking(const QString &key,
                                            double elapsedSec,
                                            const QString &state)
{
    if (key.isEmpty()) {
        return;
    }
    ElapsedEntry entry;
    entry.baseSec = elapsedSec;
    entry.updatedMonoMs = nowMonoMs();
    entry.playing = (state == QLatin1String("playing"));
    m_elapsedByKey.insert(key, entry);
    updateTickTimerState();
}

void PlayerListModel::updateTickTimerState()
{
    if (m_uiActive && activeIsPlaying()) {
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
    const QString activeQid = activeQueueId();
    const QString activeKey = !activeQid.isEmpty() ? activeQid : m_activePlayerId;
    if (!activeKey.isEmpty() && !m_elapsedByKey.contains(activeKey)) {
        const double baseElapsed = q ? q->elapsedTime : (p ? p->elapsedTime : 0.0);
        updateElapsedTracking(activeKey, baseElapsed, activePlaybackState());
    } else {
        updateTickTimerState();
    }

    // Diff against the previous ActiveStateSnapshot so we only emit activePlayerChanged /
    // activeMediaChanged when relevant fields actually change—otherwise 1Hz progress
    // ticks would cause unnecessary QML re-layouts and MPRIS churn.
    ActiveStateSnapshot next;
    next.playerId = activePlayerId();
    next.queueId = activeQueueId();
    next.playerName = activePlayerName();
    next.hasActivePlayer = hasActivePlayer();
    next.volume = activeVolume();
    next.muted = activeMuted();
    next.isGroup = activeIsGroup();

    next.hasActiveMedia = hasActiveMedia();
    next.playbackState = activePlaybackState();
    next.title = activeTitle();
    next.artist = activeArtist();
    next.album = activeAlbum();
    next.artworkKey = activeArtworkKey();
    next.duration = activeDuration();
    next.shuffle = activeShuffle();
    next.repeatMode = activeRepeatMode();
    next.audioBadge = activeAudioBadge();
    next.itemUri = activeItemUri();
    next.mediaType = activeMediaType();
    next.itemId = activeItemId();
    next.provider = activeProvider();
    next.queueCount = activeQueueCount();
    next.queueIndex = activeQueueIndex();

    const bool playerChanged = (next.playerId != m_lastSnapshot.playerId
                                || next.queueId != m_lastSnapshot.queueId
                                || next.playerName != m_lastSnapshot.playerName
                                || next.hasActivePlayer != m_lastSnapshot.hasActivePlayer
                                || next.volume != m_lastSnapshot.volume
                                || next.muted != m_lastSnapshot.muted
                                || next.isGroup != m_lastSnapshot.isGroup);

    const bool mediaChanged = (next.hasActiveMedia != m_lastSnapshot.hasActiveMedia
                               || next.playbackState != m_lastSnapshot.playbackState
                               || next.title != m_lastSnapshot.title
                               || next.artist != m_lastSnapshot.artist
                               || next.album != m_lastSnapshot.album
                               || next.artworkKey != m_lastSnapshot.artworkKey
                               || !qFuzzyCompare(1.0 + next.duration, 1.0 + m_lastSnapshot.duration)
                               || next.shuffle != m_lastSnapshot.shuffle
                               || next.repeatMode != m_lastSnapshot.repeatMode
                               || next.audioBadge != m_lastSnapshot.audioBadge
                               || next.itemUri != m_lastSnapshot.itemUri
                               || next.mediaType != m_lastSnapshot.mediaType
                               || next.itemId != m_lastSnapshot.itemId
                               || next.provider != m_lastSnapshot.provider
                               || next.queueCount != m_lastSnapshot.queueCount
                               || next.queueIndex != m_lastSnapshot.queueIndex);

    m_lastSnapshot = next;

    if (playerChanged) {
        emit activePlayerChanged();
    }
    if (mediaChanged) {
        emit activeMediaChanged();
    }
    emit activeProgressChanged();

    const QString curQueue = next.queueId;
    if (curQueue != previousQueueId || curQueue != m_lastEmittedQueueId) {
        m_lastEmittedQueueId = curQueue;
        emit activeQueueIdChanged(curQueue);
    }
    emit playerStateUpdated();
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
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(cmd, args, this, [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
        }
    });
}

void PlayerListModel::sendSimplePlayerCmd(const QString &cmd, const QString &playerId)
{
    if (!m_client) {
        return;
    }
    // A player's active queue may be an external source/group queue rather than
    // playerId itself—check activeSource and currentMedia.queueId before falling back.
    const QString leaderId = resolveLeaderPlayerId(playerId);
    if (leaderId.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("player_id"), leaderId);
    QPointer<PlayerListModel> guard(this);
    m_client->sendCommand(cmd, args, this, [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
        }
    });
}

} // namespace ma
