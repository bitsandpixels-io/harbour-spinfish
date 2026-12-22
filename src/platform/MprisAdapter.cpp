#include "platform/MprisAdapter.h"

#include "ma/MaClient.h"
#include "ma/PlayerListModel.h"
#include "transport/MaImageProvider.h"

#include <QJsonObject>
#include <QPointer>

namespace ma {

MprisAdapter::MprisAdapter(PlayerListModel *players,
                           MaClient *client,
                           QObject *parent)
    : QObject(parent)
    , m_players(players)
    , m_client(client)
{
    if (m_players) {
        connect(m_players, &PlayerListModel::activePlayerChanged,
                this, &MprisAdapter::stateChanged);
        connect(m_players, &PlayerListModel::activeMediaChanged,
                this, &MprisAdapter::onActiveMediaChanged);
        connect(m_players, &PlayerListModel::activeProgressChanged,
                this, &MprisAdapter::onActiveProgressChanged);
    }
}

MprisAdapter::~MprisAdapter() = default;

void MprisAdapter::setImageProvider(MaImageProvider *provider)
{
    m_imageProvider = provider;
    refreshArtUrl();
}

int MprisAdapter::playbackStatus() const
{
    if (!m_players || !m_players->hasActivePlayer()) {
        return Stopped;
    }
    const QString st = m_players->activePlaybackState();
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
    return m_players && m_players->hasActivePlayer();
}

bool MprisAdapter::canPlay() const
{
    return m_players && m_players->hasActiveMedia();
}

bool MprisAdapter::canPause() const
{
    return m_players && m_players->hasActiveMedia();
}

bool MprisAdapter::canGoNext() const
{
    return m_players && m_players->hasActiveMedia();
}

bool MprisAdapter::canGoPrevious() const
{
    return m_players && m_players->hasActiveMedia();
}

bool MprisAdapter::canSeek() const
{
    return m_players && m_players->activeDuration() > 0.0;
}

bool MprisAdapter::hasShuffle() const
{
    return m_players && !m_players->activeQueueId().isEmpty();
}

bool MprisAdapter::hasLoopStatus() const
{
    return m_players && !m_players->activeQueueId().isEmpty();
}

bool MprisAdapter::shuffle() const
{
    return m_players ? m_players->activeShuffle() : false;
}

int MprisAdapter::loopStatus() const
{
    if (!m_players) {
        return LoopNone;
    }
    const QString mode = m_players->activeRepeatMode();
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
    return m_players ? (static_cast<double>(m_players->activeVolume()) / 100.0) : 0.0;
}

qlonglong MprisAdapter::positionUs() const
{
    return m_players ? static_cast<qlonglong>(m_players->activeElapsedTime() * 1000000.0) : 0;
}

qlonglong MprisAdapter::durationUs() const
{
    return m_players ? static_cast<qlonglong>(m_players->activeDuration() * 1000000.0) : 0;
}

QString MprisAdapter::title() const
{
    return m_players ? m_players->activeTitle() : QString();
}

QString MprisAdapter::artist() const
{
    return m_players ? m_players->activeArtist() : QString();
}

QString MprisAdapter::album() const
{
    return m_players ? m_players->activeAlbum() : QString();
}

QString MprisAdapter::artUrl() const
{
    return m_cachedArtUrl;
}

QString MprisAdapter::trackId() const
{
    if (!m_players) {
        return QString();
    }
    const QString uri = m_players->activeItemUri();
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
    const QString qid = m_players->activeQueueId();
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
    } else if (!m_players->activeIsPlaying()) {
        m_players->playPause();
    }
}

void MprisAdapter::handlePause()
{
    if (!m_players || !m_client) {
        return;
    }
    const QString qid = m_players->activeQueueId();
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
    } else if (m_players->activeIsPlaying()) {
        m_players->playPause();
    }
}

void MprisAdapter::handlePlayPause()
{
    if (m_players) {
        m_players->playPause();
    }
}

void MprisAdapter::handleStop()
{
    handlePause();
}

void MprisAdapter::handleNext()
{
    if (m_players) {
        m_players->nextTrack();
    }
}

void MprisAdapter::handlePrevious()
{
    if (m_players) {
        m_players->previousTrack();
    }
}

void MprisAdapter::handleSeek(qlonglong offsetUs)
{
    if (!m_players) {
        return;
    }
    const double targetSec = qMax(0.0, m_players->activeElapsedTime() + (static_cast<double>(offsetUs) / 1000000.0));
    m_players->seek(targetSec);
}

void MprisAdapter::handleSetPosition(qlonglong positionUs)
{
    if (!m_players) {
        return;
    }
    m_players->seek(qMax(0.0, static_cast<double>(positionUs) / 1000000.0));
}

void MprisAdapter::handleShuffle(bool shuffle)
{
    if (!m_players || !m_client) {
        return;
    }
    const QString qid = m_players->activeQueueId();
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
    const QString qid = m_players->activeQueueId();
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
    if (!m_players || m_players->activePlayerId().isEmpty()) {
        return;
    }
    m_players->setVolume(m_players->activePlayerId(), qBound(0, static_cast<int>(volume * 100.0 + 0.5), 100));
}

void MprisAdapter::onActiveMediaChanged()
{
    refreshArtUrl();
    emit stateChanged();
    emit metaDataChanged();
}

void MprisAdapter::onActiveProgressChanged()
{
    emit positionChanged();
}

void MprisAdapter::refreshArtUrl()
{
    const QString key = m_players ? m_players->activeArtworkKey() : QString();
    if (key.isEmpty()) {
        if (!m_lastArtKey.isEmpty() || !m_cachedArtUrl.isEmpty()) {
            m_lastArtKey.clear();
            m_cachedArtUrl.clear();
            emit metaDataChanged();
        }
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
        if (!guard || guard->m_lastArtKey != key || fileUrl.isEmpty()) {
            return;
        }
        if (guard->m_cachedArtUrl != fileUrl) {
            guard->m_cachedArtUrl = fileUrl;
            emit guard->metaDataChanged();
        }
    });
}

} // namespace ma
