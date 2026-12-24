#pragma once

#include "ma/MaModels.h"

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

namespace ma {

class MaClient;
class SettingsStore;

/**
 * @brief Live Music Assistant players & queues model with group leader resolution.
 */
class PlayerListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString activePlayerId READ activePlayerId NOTIFY activePlayerChanged)
    Q_PROPERTY(QString activeQueueId READ activeQueueId NOTIFY activePlayerChanged)
    Q_PROPERTY(QString activePlayerName READ activePlayerName NOTIFY activePlayerChanged)
    Q_PROPERTY(bool hasActivePlayer READ hasActivePlayer NOTIFY activePlayerChanged)
    Q_PROPERTY(bool hasActiveMedia READ hasActiveMedia NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activePlaybackState READ activePlaybackState NOTIFY activeMediaChanged)
    Q_PROPERTY(bool activeIsPlaying READ activeIsPlaying NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activeTitle READ activeTitle NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activeArtist READ activeArtist NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activeAlbum READ activeAlbum NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activeArtworkKey READ activeArtworkKey NOTIFY activeMediaChanged)
    Q_PROPERTY(double activeDuration READ activeDuration NOTIFY activeMediaChanged)
    Q_PROPERTY(double activeElapsedTime READ activeElapsedTime NOTIFY activeProgressChanged)
    Q_PROPERTY(bool activeShuffle READ activeShuffle NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activeRepeatMode READ activeRepeatMode NOTIFY activeMediaChanged)
    Q_PROPERTY(int activeVolume READ activeVolume NOTIFY activePlayerChanged)
    Q_PROPERTY(bool activeMuted READ activeMuted NOTIFY activePlayerChanged)
    Q_PROPERTY(QString activeAudioBadge READ activeAudioBadge NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activeItemUri READ activeItemUri NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activeMediaType READ activeMediaType NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activeItemId READ activeItemId NOTIFY activeMediaChanged)
    Q_PROPERTY(QString activeProvider READ activeProvider NOTIFY activeMediaChanged)
    Q_PROPERTY(bool activeIsGroup READ activeIsGroup NOTIFY activePlayerChanged)
    Q_PROPERTY(int activeQueueCount READ activeQueueCount NOTIFY activeMediaChanged)
    Q_PROPERTY(int activeQueueIndex READ activeQueueIndex NOTIFY activeMediaChanged)

public:
    enum Roles {
        PlayerIdRole = Qt::UserRole + 1,
        NameRole,
        ProviderRole,
        TypeRole,
        AvailableRole,
        PoweredRole,
        PlaybackStateRole,
        VolumeLevelRole,
        VolumeMutedRole,
        IsGroupRole,
        SyncedToRole,
        ActiveSourceRole,
        GroupMembersRole,
        CanGroupWithRole,
        CurrentTitleRole,
        CurrentArtistRole,
        CurrentImageUrlRole,
        IsActiveSelectionRole
    };

    explicit PlayerListModel(MaClient *client,
                             SettingsStore *settings = nullptr,
                             QObject *parent = nullptr);
    ~PlayerListModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString activePlayerId() const;
    QString activeQueueId() const;
    QString activePlayerName() const;
    bool hasActivePlayer() const;
    bool hasActiveMedia() const;
    QString activePlaybackState() const;
    bool activeIsPlaying() const;
    QString activeTitle() const;
    QString activeArtist() const;
    QString activeAlbum() const;
    QString activeArtworkKey() const;
    double activeDuration() const;
    double activeElapsedTime() const;
    bool activeShuffle() const;
    QString activeRepeatMode() const;
    int activeVolume() const;
    bool activeMuted() const;
    QString activeAudioBadge() const;
    QString activeItemUri() const;
    QString activeMediaType() const;
    QString activeItemId() const;
    QString activeProvider() const;
    bool activeIsGroup() const;
    int activeQueueCount() const;
    int activeQueueIndex() const;

    /** @brief Resolves the effective queue ID for @p playerId (following group leaders and active_source). */
    QString resolveQueueIdForPlayer(const QString &playerId) const;

    /** @brief Walks synced_to / active_group links (up to 4 hops) to find the sync-group leader. */
    QString resolveLeaderPlayerId(const QString &playerId) const;

    /** @brief Returns the MA player ID matching this device's Sendspin clientId (if enabled & registered). */
    QString localPlayerId() const;
    bool hasPlayer(const QString &playerId) const;
    bool hasMediaForPlayer(const QString &playerId) const;
    QString playbackStateForPlayer(const QString &playerId) const;
    QString titleForPlayer(const QString &playerId) const;
    QString artistForPlayer(const QString &playerId) const;
    QString albumForPlayer(const QString &playerId) const;
    QString artworkKeyForPlayer(const QString &playerId) const;
    double durationForPlayer(const QString &playerId) const;
    double elapsedTimeForPlayer(const QString &playerId) const;
    bool shuffleForPlayer(const QString &playerId) const;
    QString repeatModeForPlayer(const QString &playerId) const;
    int volumeForPlayer(const QString &playerId) const;
    bool mutedForPlayer(const QString &playerId) const;
    QString itemUriForPlayer(const QString &playerId) const;
    Q_INVOKABLE QVariantMap playerDetails(const QString &playerId) const;
    Q_INVOKABLE QVariantList availableGroupCandidates(const QString &targetPlayerId) const;

    /** @brief Suspends the 1 Hz UI progress timer when the application window is hidden/screen-off. */
    void setUiActive(bool active);

    /** @brief Fetches players/all and player_queues/all and reconciles active selection. */
    Q_INVOKABLE void refresh();

    /** @brief Resets players, queues, and startup-selection flags on disconnect. */
    Q_INVOKABLE void clear();

    /** @brief Makes @p playerId the active player in UI/MPRIS and persists it to settings. */
    Q_INVOKABLE void selectPlayer(const QString &playerId);

    /** @brief Toggles play/pause on the resolved queue (or falls back to player cmd). */
    Q_INVOKABLE void playPause(const QString &playerId = QString());
    Q_INVOKABLE void nextTrack(const QString &playerId = QString());
    Q_INVOKABLE void previousTrack(const QString &playerId = QString());
    Q_INVOKABLE void seek(double positionSeconds, const QString &playerId = QString());
    Q_INVOKABLE void setVolume(const QString &playerId, int volumeLevel);
    Q_INVOKABLE void toggleMute(const QString &playerId = QString());
    Q_INVOKABLE void togglePower(const QString &playerId = QString());
    Q_INVOKABLE void toggleShuffle(const QString &playerId = QString());
    Q_INVOKABLE void cycleRepeat(const QString &playerId = QString());

    /** @brief Adds or removes sync-group members via players/cmd/set_members. */
    Q_INVOKABLE void setGroupMembers(const QString &targetPlayerId,
                                     const QStringList &addIds,
                                     const QStringList &removeIds);

    /** @brief Enqueues or plays URI(s) on the active (or overridden) queue via player_queues/play_media. */
    Q_INVOKABLE void playMedia(const QVariant &mediaUriOrList,
                                   const QString &option = QStringLiteral("play"),
                                   bool radioMode = false,
                                   const QString &startItem = QString(),
                                   const QString &queueIdOverride = QString());
    Q_INVOKABLE void playQueueIndex(int indexOrZeroBased, const QString &queueIdOverride = QString());
    Q_INVOKABLE void clearQueue(const QString &queueIdOverride = QString());
    Q_INVOKABLE void deleteQueueItem(const QString &queueItemId, const QString &queueIdOverride = QString());
    Q_INVOKABLE void moveQueueItem(const QString &queueItemId, int posShift, const QString &queueIdOverride = QString());

signals:
    void activePlayerChanged();
    void activeMediaChanged();
    void activeProgressChanged();
    void activeQueueIdChanged(const QString &queueId);
    void playerStateUpdated();
    void commandError(const QString &error);

private slots:
    void onPlayerAdded(const QJsonObject &obj);
    void onPlayerUpdated(const QJsonObject &obj);
    void onPlayerRemoved(const QString &playerId);
    void onQueueAdded(const QJsonObject &obj);
    void onQueueUpdated(const QJsonObject &obj);
    void onElapsedTick();

private:
    qint64 nowMonoMs() const;
    int findPlayerIndex(const QString &playerId) const;
    const PlayerInfo *findPlayer(const QString &playerId) const;
    const QueueInfo *queueForPlayer(const QString &playerId) const;
    const QueueInfo *activeQueue() const;
    const PlayerInfo *activePlayer() const;
    void ensureActiveSelection();
    void updateElapsedTracking(const QString &key, double elapsedSec, const QString &state);
    void updateTickTimerState();
    void emitActiveStateChanges(const QString &previousQueueId);
    void sendSimpleQueueCmd(const QString &cmd, const QString &playerId);
    void sendSimplePlayerCmd(const QString &cmd, const QString &playerId);

    MaClient *m_client = nullptr;
    SettingsStore *m_settings = nullptr;
    QVector<PlayerInfo> m_players;
    QHash<QString, QueueInfo> m_queues;
    QString m_activePlayerId;
    QString m_lastEmittedQueueId;
    bool m_startupLocalPending = true;
    bool m_userSelectedPlayer = false;
    bool m_uiActive = true;

    struct ElapsedEntry {
        double baseSec = 0.0;
        qint64 updatedMonoMs = 0;
        bool playing = false;
    };
    QHash<QString, ElapsedEntry> m_elapsedByKey;
    QElapsedTimer m_elapsedClock;
    qint64 m_bootOriginMs = 0;
    bool m_useBootTime = false;
    QTimer m_tickTimer;
    quint64 m_refreshGeneration = 0;

    struct ActiveStateSnapshot {
        QString playerId;
        QString queueId;
        QString playerName;
        bool hasActivePlayer = false;
        int volume = 0;
        bool muted = false;
        bool isGroup = false;

        bool hasActiveMedia = false;
        QString playbackState;
        QString title;
        QString artist;
        QString album;
        QString artworkKey;
        double duration = 0.0;
        bool shuffle = false;
        QString repeatMode;
        QString audioBadge;
        QString itemUri;
        QString mediaType;
        QString itemId;
        QString provider;
        int queueCount = 0;
        int queueIndex = -1;
    };
    ActiveStateSnapshot m_lastSnapshot;
};

} // namespace ma
