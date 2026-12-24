#include "platform/MprisAdapter.h"

#include "ma/MaClient.h"
#include "ma/PlayerListModel.h"
#include "sendspin/SendspinPlayer.h"
#include "transport/MaImageProvider.h"

#include <QJsonObject>
#include <QPointer>
#include <QTimer>

namespace ma {

MprisAdapter::MprisAdapter(PlayerListModel *players,
                           MaClient *client,
                           SendspinPlayer *sendspin,
                           QObject *parent)
    : QObject(parent)
    , m_players(players)
    , m_client(client)
    , m_sendspin(sendspin)
{
    if (m_players) {
        connect(m_players, &PlayerListModel::playerStateUpdated,
                this, &MprisAdapter::onTargetStateUpdated);
        connect(m_players, &PlayerListModel::activePlayerChanged,
                this, &MprisAdapter::onTargetStateUpdated);
        connect(m_players, &PlayerListModel::activeMediaChanged,
                this, &MprisAdapter::onTargetStateUpdated);
    }
    if (m_sendspin) {
        connect(m_sendspin, &SendspinPlayer::enabledChanged,
                this, &MprisAdapter::onTargetStateUpdated);
        connect(m_sendspin, &SendspinPlayer::volumeChanged,
                this, &MprisAdapter::onTargetStateUpdated);
        connect(m_sendspin, &SendspinPlayer::playbackStateChanged,
                this, &MprisAdapter::onTargetStateUpdated);
        connect(m_sendspin, &SendspinPlayer::connectionStateChanged,
                this, &MprisAdapter::onTargetStateUpdated);
    }
}

MprisAdapter::~MprisAdapter() = default;

void MprisAdapter::setImageProvider(MaImageProvider *provider)
{
    m_imageProvider = provider;
    refreshArtUrl();
}

QString MprisAdapter::targetPlayerId() const
{
    if (!m_players) {
        return QString();
    }
    // Always bind hardware media/lockscreen keys to the local Sailfish player when
    // Sendspin is enabled and registered, even if the user is browsing a remote speaker.
    if (m_sendspin && m_sendspin->enabled()) {
        const QString localId = m_players->localPlayerId();
        if (!localId.isEmpty()) {
            return localId;
        }
    }
    return m_players->activePlayerId();
}

int MprisAdapter::playbackStatus() const
{
    const QString pid = targetPlayerId();
    if (!m_players || pid.isEmpty() || !m_players->hasPlayer(pid)) {
        return Stopped;
    }
    const QString st = m_players->playbackStateForPlayer(pid);
    if (st == QLatin1String("playing")) {
        return Playing;
    }
    if (st == QLatin1String("paused")) {
        return Paused;
    }
    return Stopped;
}

bool MprisAdapter::canControl() const
{
    const QString pid = targetPlayerId();
    return m_players && !pid.isEmpty() && m_players->hasPlayer(pid);
}

bool MprisAdapter::canPlay() const
{
    const QString pid = targetPlayerId();
    return m_players && !pid.isEmpty() && m_players->hasMediaForPlayer(pid);
}

bool MprisAdapter::canPause() const
{
    const QString pid = targetPlayerId();
    return m_players && !pid.isEmpty() && m_players->hasMediaForPlayer(pid);
}

bool MprisAdapter::canGoNext() const
{
    const QString pid = targetPlayerId();
    return m_players && !pid.isEmpty() && m_players->hasMediaForPlayer(pid);
}

bool MprisAdapter::canGoPrevious() const
{
    const QString pid = targetPlayerId();
    return m_players && !pid.isEmpty() && m_players->hasMediaForPlayer(pid);
}

bool MprisAdapter::canSeek() const
{
    const QString pid = targetPlayerId();
    return m_players && !pid.isEmpty() && m_players->durationForPlayer(pid) > 0.0;
}

bool MprisAdapter::hasShuffle() const
{
    const QString pid = targetPlayerId();
    return m_players && !pid.isEmpty() && !m_players->resolveQueueIdForPlayer(pid).isEmpty();
}

bool MprisAdapter::hasLoopStatus() const
{
    const QString pid = targetPlayerId();
    return m_players && !pid.isEmpty() && !m_players->resolveQueueIdForPlayer(pid).isEmpty();
}

bool MprisAdapter::shuffle() const
{
    const QString pid = targetPlayerId();
    return (m_players && !pid.isEmpty()) ? m_players->shuffleForPlayer(pid) : false;
}

int MprisAdapter::loopStatus() const
{
    const QString pid = targetPlayerId();
    if (!m_players || pid.isEmpty()) {
        return LoopNone;
    }
    const QString mode = m_players->repeatModeForPlayer(pid);
    if (mode == QLatin1String("one")) {
        return LoopTrack;
    }
    if (mode == QLatin1String("all")) {
        return LoopPlaylist;
    }
    return LoopNone;
}

double MprisAdapter::volume() const
{
    const QString pid = targetPlayerId();
    if (m_sendspin && m_sendspin->enabled() && m_players && pid == m_players->localPlayerId() && !pid.isEmpty()) {
        return static_cast<double>(m_sendspin->volume()) / 100.0;
    }
    return (m_players && !pid.isEmpty())
               ? (static_cast<double>(m_players->volumeForPlayer(pid)) / 100.0)
               : 0.0;
}

qlonglong MprisAdapter::positionUs() const
{
    const QString pid = targetPlayerId();
    return (m_players && !pid.isEmpty())
               ? static_cast<qlonglong>(m_players->elapsedTimeForPlayer(pid) * 1000000.0)
               : 0;
}

qlonglong MprisAdapter::positionMs() const
{
    const QString pid = targetPlayerId();
    return (m_players && !pid.isEmpty())
               ? static_cast<qlonglong>(m_players->elapsedTimeForPlayer(pid) * 1000.0)
               : 0;
}

qlonglong MprisAdapter::durationUs() const
{
    const QString pid = targetPlayerId();
    return (m_players && !pid.isEmpty())
               ? static_cast<qlonglong>(m_players->durationForPlayer(pid) * 1000000.0)
               : 0;
}

qlonglong MprisAdapter::durationMs() const
{
    const QString pid = targetPlayerId();
    return (m_players && !pid.isEmpty())
               ? static_cast<qlonglong>(m_players->durationForPlayer(pid) * 1000.0)
               : 0;
}

QString MprisAdapter::title() const
{
    const QString pid = targetPlayerId();
    return (m_players && !pid.isEmpty()) ? m_players->titleForPlayer(pid) : QString();
}

QString MprisAdapter::artist() const
{
    const QString pid = targetPlayerId();
    return (m_players && !pid.isEmpty()) ? m_players->artistForPlayer(pid) : QString();
}

QString MprisAdapter::album() const
{
    const QString pid = targetPlayerId();
    return (m_players && !pid.isEmpty()) ? m_players->albumForPlayer(pid) : QString();
}

QString MprisAdapter::artUrl() const
{
    return m_cachedArtUrl;
}

QString MprisAdapter::trackId() const
{
    const QString pid = targetPlayerId();
    if (!m_players || pid.isEmpty()) {
        return QStringLiteral("/org/mpris/MediaPlayer2/TrackList/NoTrack");
    }
    const QString uri = m_players->itemUriForPlayer(pid);
    if (uri.isEmpty()) {
        return QStringLiteral("/org/musicassistant/track/none");
    }
    const QByteArray hex = uri.toUtf8().toHex();
    return QStringLiteral("/org/musicassistant/track/%1").arg(QString::fromLatin1(hex.left(32)));
}

void MprisAdapter::handlePlay()
{
    if (!m_players || !m_client) {
        return;
    }
    const QString pid = targetPlayerId();
    if (pid.isEmpty()) {
        return;
    }
    if (m_sendspin && m_sendspin->enabled() && pid == m_players->localPlayerId()) {
        m_sendspin->onAppActivated();
    }
    const QString qid = m_players->resolveQueueIdForPlayer(pid);
    if (!qid.isEmpty()) {
        QPointer<MprisAdapter> guard(this);
        m_client->sendCommand(QStringLiteral("player_queues/play"),
                              QJsonObject{{QStringLiteral("queue_id"), qid}},
                              this,
                              [guard](const QJsonValue &, const QString &err) {
            if (guard && !err.isEmpty()) {
                emit guard->commandError(err);
            }
        });
    } else if (m_players->playbackStateForPlayer(pid) != QLatin1String("playing")) {
        m_players->playPause(pid);
    }
}

void MprisAdapter::handlePause()
{
    if (!m_players || !m_client) {
        return;
    }
    const QString pid = targetPlayerId();
    if (pid.isEmpty()) {
        return;
    }
    const QString qid = m_players->resolveQueueIdForPlayer(pid);
    if (!qid.isEmpty()) {
        QPointer<MprisAdapter> guard(this);
        m_client->sendCommand(QStringLiteral("player_queues/pause"),
                              QJsonObject{{QStringLiteral("queue_id"), qid}},
                              this,
                              [guard](const QJsonValue &, const QString &err) {
            if (guard && !err.isEmpty()) {
                emit guard->commandError(err);
            }
        });
    } else if (m_players->playbackStateForPlayer(pid) == QLatin1String("playing")) {
        m_players->playPause(pid);
    }
}

void MprisAdapter::handlePlayPause()
{
    const QString pid = targetPlayerId();
    if (m_players && !pid.isEmpty()) {
        if (m_sendspin && m_sendspin->enabled()
            && pid == m_players->localPlayerId()
            && m_players->playbackStateForPlayer(pid) != QLatin1String("playing")) {
            m_sendspin->onAppActivated();
        }
        m_players->playPause(pid);
    }
}

void MprisAdapter::handleStop()
{
    handlePause();
}

void MprisAdapter::handleNext()
{
    const QString pid = targetPlayerId();
    if (m_players && !pid.isEmpty()) {
        m_players->nextTrack(pid);
    }
}

void MprisAdapter::handlePrevious()
{
    const QString pid = targetPlayerId();
    if (m_players && !pid.isEmpty()) {
        m_players->previousTrack(pid);
    }
}

void MprisAdapter::handleSeek(qlonglong offsetUs)
{
    const QString pid = targetPlayerId();
    if (!m_players || pid.isEmpty()) {
        return;
    }
    const double targetSec = qMax(0.0, m_players->elapsedTimeForPlayer(pid) + (static_cast<double>(offsetUs) / 1000000.0));
    m_players->seek(targetSec, pid);
}

void MprisAdapter::handleSeekMs(qlonglong offsetMs)
{
    const QString pid = targetPlayerId();
    if (!m_players || pid.isEmpty()) {
        return;
    }
    const double targetSec = qMax(0.0, m_players->elapsedTimeForPlayer(pid) + (static_cast<double>(offsetMs) / 1000.0));
    m_players->seek(targetSec, pid);
}

void MprisAdapter::handleSetPosition(qlonglong positionUs)
{
    const QString pid = targetPlayerId();
    if (!m_players || pid.isEmpty()) {
        return;
    }
    m_players->seek(qMax(0.0, static_cast<double>(positionUs) / 1000000.0), pid);
}

void MprisAdapter::handleSetPositionMs(const QString &requestedTrackId, qlonglong positionMs)
{
    const QString pid = targetPlayerId();
    if (!m_players || pid.isEmpty()) {
        return;
    }
    if (!requestedTrackId.isEmpty() && requestedTrackId != trackId()) {
        return;
    }
    m_players->seek(qMax(0.0, static_cast<double>(positionMs) / 1000.0), pid);
}

void MprisAdapter::refreshPosition()
{
    emit positionChanged();
}

void MprisAdapter::handleShuffle(bool shuffle)
{
    if (!m_players || !m_client) {
        return;
    }
    const QString pid = targetPlayerId();
    const QString qid = m_players->resolveQueueIdForPlayer(pid);
    if (qid.isEmpty()) {
        return;
    }
    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    args.insert(QStringLiteral("shuffle_enabled"), shuffle);
    QPointer<MprisAdapter> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/shuffle"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
        }
    });
}

void MprisAdapter::handleLoopStatus(int loopStatus)
{
    if (!m_players || !m_client) {
        return;
    }
    const QString pid = targetPlayerId();
    const QString qid = m_players->resolveQueueIdForPlayer(pid);
    if (qid.isEmpty()) {
        return;
    }
    QString mode = QStringLiteral("off");
    if (loopStatus == LoopTrack) {
        mode = QStringLiteral("one");
    } else if (loopStatus == LoopPlaylist) {
        mode = QStringLiteral("all");
    }
    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), qid);
    args.insert(QStringLiteral("repeat_mode"), mode);
    QPointer<MprisAdapter> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/repeat"), args, this,
                          [guard](const QJsonValue &, const QString &err) {
        if (guard && !err.isEmpty()) {
            emit guard->commandError(err);
        }
    });
}

void MprisAdapter::handleVolume(double volume)
{
    const int pct = qBound(0, static_cast<int>(volume * 100.0 + 0.5), 100);
    const QString pid = targetPlayerId();
    if (m_sendspin && m_sendspin->enabled() && m_players && pid == m_players->localPlayerId() && !pid.isEmpty()) {
        m_sendspin->setLocalVolume(pct);
    }
    if (m_players && !pid.isEmpty()) {
        m_players->setVolume(pid, pct);
    }
}

void MprisAdapter::onTargetStateUpdated()
{
    refreshArtUrl();

    Snapshot next;
    next.playbackStatus = playbackStatus();
    next.canControl = canControl();
    next.canPlay = canPlay();
    next.canPause = canPause();
    next.canGoNext = canGoNext();
    next.canGoPrevious = canGoPrevious();
    next.canSeek = canSeek();
    next.hasShuffle = hasShuffle();
    next.hasLoopStatus = hasLoopStatus();
    next.shuffle = shuffle();
    next.loopStatus = loopStatus();
    next.volume = volume();
    next.durationUs = durationUs();
    next.title = title();
    next.artist = artist();
    next.album = album();
    next.artUrl = artUrl();
    next.trackId = trackId();

    const bool stChanged = (next.playbackStatus != m_lastSnapshot.playbackStatus
                            || next.canControl != m_lastSnapshot.canControl
                            || next.canPlay != m_lastSnapshot.canPlay
                            || next.canPause != m_lastSnapshot.canPause
                            || next.canGoNext != m_lastSnapshot.canGoNext
                            || next.canGoPrevious != m_lastSnapshot.canGoPrevious
                            || next.canSeek != m_lastSnapshot.canSeek
                            || next.hasShuffle != m_lastSnapshot.hasShuffle
                            || next.hasLoopStatus != m_lastSnapshot.hasLoopStatus
                            || next.shuffle != m_lastSnapshot.shuffle
                            || next.loopStatus != m_lastSnapshot.loopStatus
                            || !qFuzzyCompare(1.0 + next.volume, 1.0 + m_lastSnapshot.volume));

    const bool mdChanged = (next.durationUs != m_lastSnapshot.durationUs
                            || next.title != m_lastSnapshot.title
                            || next.artist != m_lastSnapshot.artist
                            || next.album != m_lastSnapshot.album
                            || next.artUrl != m_lastSnapshot.artUrl
                            || next.trackId != m_lastSnapshot.trackId);

    m_lastSnapshot = next;

    if (stChanged) {
        emit stateChanged();
    }
    if (mdChanged) {
        emit metaDataChanged();
    }
    emit positionChanged();
}

void MprisAdapter::refreshArtUrl()
{
    const QString pid = targetPlayerId();
    const QString key = (m_players && !pid.isEmpty()) ? m_players->artworkKeyForPlayer(pid) : QString();
    if (key.isEmpty()) {
        if (!m_lastArtKey.isEmpty() || !m_cachedArtUrl.isEmpty()) {
            m_lastArtKey.clear();
            m_cachedArtUrl.clear();
            emit metaDataChanged();
        }
        return;
    }
    if (key == m_lastArtKey && !m_cachedArtUrl.isEmpty()) {
        return;
    }
    m_lastArtKey = key;
    if (!m_imageProvider) {
        return;
    }
    const QString cached = m_imageProvider->cachedFilePath(key);
    if (!cached.isEmpty()) {
        if (m_cachedArtUrl != cached) {
            m_cachedArtUrl = cached;
            emit metaDataChanged();
        }
        return;
    }

    QPointer<MprisAdapter> guard(this);
    m_imageProvider->prefetchArtwork(key, [guard, key](const QString &fileUrl) {
        if (!guard || fileUrl.isEmpty()) {
            return;
        }
        QTimer::singleShot(0, guard.data(), [guard, key, fileUrl]() {
            if (!guard || guard->m_lastArtKey != key) {
                return;
            }
            if (guard->m_cachedArtUrl != fileUrl) {
                guard->m_cachedArtUrl = fileUrl;
                emit guard->metaDataChanged();
            }
        });
    });
}

} // namespace ma
