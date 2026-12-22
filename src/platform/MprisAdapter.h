#pragma once

#include <QObject>
#include <QString>

namespace ma {

class MaClient;
class MaImageProvider;
class PlayerListModel;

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
    Q_PROPERTY(qlonglong durationUs READ durationUs NOTIFY metaDataChanged)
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

    // Matches Amber::Mpris::LoopStatus enum values.
    enum LoopStatus {
        LoopNone = 0,
        LoopTrack = 1,
        LoopPlaylist = 2
    };

    explicit MprisAdapter(PlayerListModel *players,
                          MaClient *client,
                          QObject *parent = nullptr);
    ~MprisAdapter() override;

    void setImageProvider(MaImageProvider *provider);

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
    qlonglong durationUs() const;
    QString title() const;
    QString artist() const;
    QString album() const;
    QString artUrl() const;
    QString trackId() const;

    Q_INVOKABLE void handlePlay();
    Q_INVOKABLE void handlePause();
    Q_INVOKABLE void handlePlayPause();
    Q_INVOKABLE void handleStop();
    Q_INVOKABLE void handleNext();
    Q_INVOKABLE void handlePrevious();
    Q_INVOKABLE void handleSeek(qlonglong offsetUs);
    Q_INVOKABLE void handleSetPosition(qlonglong positionUs);
    Q_INVOKABLE void handleShuffle(bool shuffle);
    Q_INVOKABLE void handleLoopStatus(int loopStatus);
    Q_INVOKABLE void handleVolume(double volume);

signals:
    void stateChanged();
    void metaDataChanged();
    void positionChanged();
    void commandError(const QString &error);

private slots:
    void onActiveMediaChanged();
    void onActiveProgressChanged();

private:
    void refreshArtUrl();

    PlayerListModel *m_players = nullptr;
    MaClient *m_client = nullptr;
    MaImageProvider *m_imageProvider = nullptr;
    QString m_lastArtKey;
    QString m_cachedArtUrl;
};

} // namespace ma
