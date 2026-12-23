#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

namespace ma {

struct MediaItem {
    QString itemId;
    QString provider;
    QString mediaType;
    QString name;
    QString sortName;
    QString uri;
    QString imageUrl;
    QString subtitle;
    QString artistsText;
    QString albumName;
    QString albumType;
    QString path;
    QString translationKey;
    QString description;
    QString libraryItemId;
    int year = 0;
    double duration = 0.0;
    int discNumber = 0;
    int trackNumber = 0;
    bool favorite = false;
    bool isPlayable = true;
    bool isFolder = false;
    QVariantList chapters;
};

struct RecommendationGroup {
    QString name;
    QString subtitle;
    QString translationKey;
    QString uri;
    QVector<MediaItem> items;
};

struct PlayerMediaInfo {
    QString uri;
    QString mediaType;
    QString title;
    QString artist;
    QString album;
    QString imageUrl;
    QString queueId;
    QString queueItemId;
    double duration = 0.0;
};

struct PlayerInfo {
    QString playerId;
    QString name;
    QString provider;
    QString type;
    QString icon;
    QString playbackState; // "idle", "paused", "playing"
    QString activeSource;
    QString activeGroup;
    QString syncedTo;
    QStringList groupMembers;
    QStringList canGroupWith;
    QStringList supportedFeatures;
    PlayerMediaInfo currentMedia;
    double elapsedTime = 0.0;
    double elapsedTimeLastUpdated = 0.0;
    int volumeLevel = 0;
    bool volumeMuted = false;
    bool available = false;
    bool powered = false;

    bool isGroup() const
    {
        return type == QLatin1String("group") || !groupMembers.isEmpty();
    }
};

struct QueueItem {
    QString queueItemId;
    QString name;
    QString uri;
    QString mediaType;
    QString itemId;
    QString provider;
    QString artist;
    QString album;
    QString imageUrl;
    QString audioBadge;
    int sortIndex = 0;
    double duration = 0.0;
    bool available = true;
};

struct QueueInfo {
    QString queueId;
    QString displayName;
    QString state; // "idle", "paused", "playing"
    QString repeatMode; // "off", "one", "all"
    bool available = false;
    bool active = false;
    bool shuffleEnabled = false;
    int items = 0;
    int currentIndex = -1;
    double elapsedTime = 0.0;
    double elapsedTimeLastUpdated = 0.0;
    QueueItem currentItem;
};

namespace MaJson {

/** @brief Extracts the primary image URL/path from metadata.images or item.image. */
QString extractImageUrl(const QJsonObject &obj);
MediaItem parseMediaItem(const QJsonObject &obj);
QVector<MediaItem> parseMediaItemArray(const QJsonArray &arr);
RecommendationGroup parseRecommendationGroup(const QJsonObject &obj);
PlayerInfo parsePlayerInfo(const QJsonObject &obj);
QueueItem parseQueueItem(const QJsonObject &obj);
QueueInfo parseQueueInfo(const QJsonObject &obj);

/** @brief Converts MediaItem into a QVariantMap for QML repeaters/detail views. */
QVariantMap mediaItemToVariantMap(const MediaItem &item);
QVariantList mediaItemsToVariantList(const QVector<MediaItem> &items);
QString formatDuration(double seconds);

/** @brief Maps logical mediaType ("artist", "album", ...) to MA's RPC list endpoint. */
QString mediaTypeEndpoint(const QString &mediaType);

} // namespace MaJson

} // namespace ma
