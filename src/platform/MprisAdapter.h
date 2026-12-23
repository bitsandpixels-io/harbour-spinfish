#pragma once

#include <QObject>
#include <QString>

namespace ma {

class MaClient;
class MaImageProvider;
class PlayerListModel;
class SendspinPlayer;

/**
 * @brief Bridges active Music Assistant playback state and artwork cache
 *        to Sailfish Amber.Mpris 1.0 (MprisPlayer + MprisMetaData) in QML.
 */
class MprisAdapter : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int playbackStatus READ playbackStatus NOTIFY stateChanged)
    Q_PROPERTY(bool canControl READ canControl NOTIFY stateChanged)
    Q_PROPERTY(bool canPlay READ canPlay NOTIFY stateChanged)
    Q_PROPERTY(bool canPause READ canPause NOTIFY stateChanged)
    Q_PROPERTY(bool canGoNext READ canGoNext NOTIFY stateChanged)
    Q_PROPERTY(bool canGoPrevious READ canGoPrevious NOTIFY stateChanged)
    Q_PROPERTY(bool canSeek READ canSeek NOTIFY stateChanged)
    Q_PROPERTY(bool hasShuffle READ hasShuffle NOTIFY stateChanged)
    Q_PROPERTY(bool hasLoopStatus READ hasLoopStatus NOTIFY stateChanged)
    Q_PROPERTY(bool shuffle READ shuffle NOTIFY stateChanged)
    Q_PROPERTY(int loopStatus READ loopStatus NOTIFY stateChanged)
    Q_PROPERTY(double volume READ volume NOTIFY stateChanged)
    Q_PROPERTY(qlonglong positionUs READ positionUs NOTIFY positionChanged)
    Q_PROPERTY(qlonglong positionMs READ positionMs NOTIFY positionChanged)
    Q_PROPERTY(qlonglong durationUs READ durationUs NOTIFY metaDataChanged)
    Q_PROPERTY(qlonglong durationMs READ durationMs NOTIFY metaDataChanged)
    Q_PROPERTY(QString title READ title NOTIFY metaDataChanged)
    Q_PROPERTY(QString artist READ artist NOTIFY metaDataChanged)
    Q_PROPERTY(QString album READ album NOTIFY metaDataChanged)
    Q_PROPERTY(QString artUrl READ artUrl NOTIFY metaDataChanged)
    Q_PROPERTY(QString trackId READ trackId NOTIFY metaDataChanged)

public:
    // Matches Amber::Mpris::PlaybackStatus enum values.
    enum PlaybackStatus {
        Stopped = 0,
        Playing = 1,
        Paused = 2
    };
    Q_ENUM(PlaybackStatus)

    // Matches Amber::Mpris::LoopStatus enum values.
    enum LoopStatus {
        LoopNone = 0,
        LoopTrack = 1,
        LoopPlaylist = 2
    };
    Q_ENUM(LoopStatus)

    explicit MprisAdapter(PlayerListModel *players,
                          MaClient *client,
                          SendspinPlayer *sendspin = nullptr,
                          QObject *parent = nullptr);
    ~MprisAdapter() override;

    /** @brief Binds MaImageProvider so lockscreen artUrl points at cached local file:// art. */
    void setImageProvider(MaImageProvider *provider);

    /** @brief Picks the local Sendspin player when enabled, else the UI-selected active player. */
    QString targetPlayerId() const;

    int playbackStatus() const;
    bool canControl() const;
    bool canPlay() const;
    bool canPause() const;
    bool canGoNext() const;
    bool canGoPrevious() const;
    bool canSeek() const;
    bool hasShuffle() const;
    bool hasLoopStatus() const;
    bool shuffle() const;
    int loopStatus() const;
    double volume() const;
    qlonglong positionUs() const;
    qlonglong positionMs() const;
    qlonglong durationUs() const;
    qlonglong durationMs() const;
    QString title() const;
    QString artist() const;
    QString album() const;
    QString artUrl() const;
    QString trackId() const;

    /** @brief MPRIS transport/metadata command handlers forwarded from Amber.Mpris 1.0 in QML. */
    Q_INVOKABLE void handlePlay();
    Q_INVOKABLE void handlePause();
    Q_INVOKABLE void handlePlayPause();
    Q_INVOKABLE void handleStop();
    Q_INVOKABLE void handleNext();
    Q_INVOKABLE void handlePrevious();
    Q_INVOKABLE void handleSeek(qlonglong offsetUs);
    Q_INVOKABLE void handleSeekMs(qlonglong offsetMs);
    Q_INVOKABLE void handleSetPosition(qlonglong positionUs);
    Q_INVOKABLE void handleSetPositionMs(const QString &trackId, qlonglong positionMs);
    Q_INVOKABLE void refreshPosition();
    Q_INVOKABLE void handleShuffle(bool shuffle);
    Q_INVOKABLE void handleLoopStatus(int loopStatus);
    Q_INVOKABLE void handleVolume(double volume);

signals:
    void stateChanged();
    void metaDataChanged();
    void positionChanged();
    void commandError(const QString &error);

private slots:
    void onTargetStateUpdated();

private:
    void refreshArtUrl();

    PlayerListModel *m_players = nullptr;
    MaClient *m_client = nullptr;
    SendspinPlayer *m_sendspin = nullptr;
    MaImageProvider *m_imageProvider = nullptr;
    QString m_lastArtKey;
    QString m_cachedArtUrl;

    struct Snapshot {
        int playbackStatus = Stopped;
        bool canControl = false;
        bool canPlay = false;
        bool canPause = false;
        bool canGoNext = false;
        bool canGoPrevious = false;
        bool canSeek = false;
        bool hasShuffle = false;
        bool hasLoopStatus = false;
        bool shuffle = false;
        int loopStatus = LoopNone;
        double volume = 0.0;
        qlonglong durationUs = 0;
        QString title;
        QString artist;
        QString album;
        QString artUrl;
        QString trackId;
    };
    Snapshot m_lastSnapshot;
};

} // namespace ma
