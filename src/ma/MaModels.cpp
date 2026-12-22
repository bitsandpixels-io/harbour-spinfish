#include "ma/MaModels.h"

#include <QCoreApplication>
#include <QLocale>
#include <QUrl>
#include <QUrlQuery>

namespace ma {
namespace MaJson {

namespace {

QString imageObjectToKey(const QJsonObject &img)
{
    const QString path = img.value(QStringLiteral("path")).toString().trimmed();
    if (path.isEmpty()) {
        return QString();
    }
    if (path.startsWith(QLatin1String("/imageproxy"))) {
        return path;
    }
    const bool remoteOk = img.value(QStringLiteral("remotely_accessible")).toBool(false);
    if (remoteOk && (path.startsWith(QLatin1String("http://")) || path.startsWith(QLatin1String("https://")))) {
        return path;
    }
    const QString provider = img.value(QStringLiteral("provider")).toString();
    QUrl proxyUrl(QStringLiteral("/imageproxy"));
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("path"), path);
    if (!provider.isEmpty()) {
        q.addQueryItem(QStringLiteral("provider"), provider);
    }
    proxyUrl.setQuery(q);
    return proxyUrl.toString(QUrl::FullyEncoded);
}

QString joinNames(const QJsonArray &arr)
{
    QStringList names;
    names.reserve(arr.size());
    for (const QJsonValue &v : arr) {
        if (v.isObject()) {
            const QString n = v.toObject().value(QStringLiteral("name")).toString();
            if (!n.isEmpty()) {
                names.append(n);
            }
        } else if (v.isString()) {
            const QString n = v.toString();
            if (!n.isEmpty()) {
                names.append(n);
            }
        }
    }
    return names.join(QStringLiteral(", "));
}

QStringList toStringList(const QJsonArray &arr)
{
    QStringList list;
    list.reserve(arr.size());
    for (const QJsonValue &v : arr) {
        const QString s = v.toString();
        if (!s.isEmpty()) {
            list.append(s);
        }
    }
    return list;
}

QString formatAudioBadge(const QJsonObject &streamDetails)
{
    const QJsonObject fmt = streamDetails.value(QStringLiteral("audio_format")).toObject();
    if (fmt.isEmpty()) {
        return QString();
    }
    QString contentType = fmt.value(QStringLiteral("content_type")).toString().toUpper();
    if (contentType == QLatin1String("UNKNOWN")) {
        contentType.clear();
    }
    const int sampleRate = fmt.value(QStringLiteral("sample_rate")).toInt();
    const int bitDepth = fmt.value(QStringLiteral("bit_depth")).toInt();

    QStringList parts;
    if (!contentType.isEmpty()) {
        parts.append(contentType);
    }
    if (sampleRate > 0) {
        const double khz = static_cast<double>(sampleRate) / 1000.0;
        if (sampleRate % 1000 == 0) {
            parts.append(QCoreApplication::translate("ma::MaModels", "%1kHz").arg(sampleRate / 1000));
        } else {
            parts.append(QCoreApplication::translate("ma::MaModels", "%1kHz")
                             .arg(QLocale().toString(khz, 'f', 1)));
        }
    }
    if (bitDepth > 0) {
        parts.append(QCoreApplication::translate("ma::MaModels", "%1-bit").arg(bitDepth));
    }
    return parts.join(QStringLiteral(" • "));
}

QString localizedMediaType(const QString &mediaType)
{
    if (mediaType == QLatin1String("artist")) {
        return QCoreApplication::translate("ma::MaModels", "Artist");
    }
    if (mediaType == QLatin1String("album")) {
        return QCoreApplication::translate("ma::MaModels", "Album");
    }
    if (mediaType == QLatin1String("track")) {
        return QCoreApplication::translate("ma::MaModels", "Track");
    }
    if (mediaType == QLatin1String("playlist")) {
        return QCoreApplication::translate("ma::MaModels", "Playlist");
    }
    if (mediaType == QLatin1String("radio")) {
        return QCoreApplication::translate("ma::MaModels", "Radio");
    }
    if (mediaType == QLatin1String("podcast")) {
        return QCoreApplication::translate("ma::MaModels", "Podcast");
    }
    if (mediaType == QLatin1String("audiobook")) {
        return QCoreApplication::translate("ma::MaModels", "Audiobook");
    }
    if (mediaType == QLatin1String("folder")) {
        return QCoreApplication::translate("ma::MaModels", "Folder");
    }
    QString fallback = mediaType;
    if (!fallback.isEmpty()) {
        fallback[0] = fallback[0].toUpper();
    }
    return fallback;
}

} // namespace

QString extractImageUrl(const QJsonObject &obj)
{
    if (obj.contains(QStringLiteral("image")) && obj.value(QStringLiteral("image")).isObject()) {
        const QString key = imageObjectToKey(obj.value(QStringLiteral("image")).toObject());
        if (!key.isEmpty()) {
            return key;
        }
    } else if (obj.value(QStringLiteral("image")).isString()) {
        const QString s = obj.value(QStringLiteral("image")).toString();
        if (!s.isEmpty()) {
            return s;
        }
    }

    const QJsonObject meta = obj.value(QStringLiteral("metadata")).toObject();
    const QJsonArray images = meta.value(QStringLiteral("images")).toArray();
    QString fallback;
    for (const QJsonValue &v : images) {
        if (!v.isObject()) {
            continue;
        }
        const QJsonObject imgObj = v.toObject();
        const QString key = imageObjectToKey(imgObj);
        if (key.isEmpty()) {
            continue;
        }
        const QString type = imgObj.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("thumb")) {
            return key;
        }
        if (fallback.isEmpty()) {
            fallback = key;
        }
    }
    if (!fallback.isEmpty()) {
        return fallback;
    }

    if (obj.contains(QStringLiteral("album")) && obj.value(QStringLiteral("album")).isObject()) {
        const QString albumImg = extractImageUrl(obj.value(QStringLiteral("album")).toObject());
        if (!albumImg.isEmpty()) {
            return albumImg;
        }
    }
    const QJsonArray artists = obj.value(QStringLiteral("artists")).toArray();
    for (const QJsonValue &a : artists) {
        if (a.isObject()) {
            const QString artistImg = extractImageUrl(a.toObject());
            if (!artistImg.isEmpty()) {
                return artistImg;
            }
        }
    }
    return QString();
}

MediaItem parseMediaItem(const QJsonObject &obj)
{
    MediaItem item;
    item.itemId = obj.value(QStringLiteral("item_id")).toVariant().toString();
    item.provider = obj.value(QStringLiteral("provider")).toString();
    item.mediaType = obj.value(QStringLiteral("media_type")).toString();
    item.name = obj.value(QStringLiteral("name")).toString();
    item.sortName = obj.value(QStringLiteral("sort_name")).toString();
    item.uri = obj.value(QStringLiteral("uri")).toString();
    item.path = obj.value(QStringLiteral("path")).toString();
    item.translationKey = obj.value(QStringLiteral("translation_key")).toString();
    item.favorite = obj.value(QStringLiteral("favorite")).toBool(false);
    item.isPlayable = obj.value(QStringLiteral("is_playable")).toBool(true);
    item.isFolder = item.mediaType == QLatin1String("folder")
                    || (!item.path.isEmpty() && !item.isPlayable);

    if (item.provider == QLatin1String("library")) {
        item.libraryItemId = item.itemId;
    } else {
        const QJsonArray mappings = obj.value(QStringLiteral("provider_mappings")).toArray();
        for (const QJsonValue &mv : mappings) {
            const QJsonObject m = mv.toObject();
            if (m.value(QStringLiteral("provider_domain")).toString() == QLatin1String("library")
                || m.value(QStringLiteral("provider_instance")).toString() == QLatin1String("library")) {
                item.libraryItemId = m.value(QStringLiteral("item_id")).toVariant().toString();
                break;
            }
        }
    }

    item.imageUrl = extractImageUrl(obj);
    item.year = obj.value(QStringLiteral("year")).toInt(0);
    item.duration = obj.value(QStringLiteral("duration")).toDouble(0.0);
    item.discNumber = obj.value(QStringLiteral("disc_number")).toInt(0);
    item.trackNumber = obj.value(QStringLiteral("track_number")).toInt(0);
    item.albumType = obj.value(QStringLiteral("album_type")).toString();

    if (obj.contains(QStringLiteral("artists")) && obj.value(QStringLiteral("artists")).isArray()) {
        item.artistsText = joinNames(obj.value(QStringLiteral("artists")).toArray());
    }
    if (item.artistsText.isEmpty() && obj.contains(QStringLiteral("owner"))) {
        item.artistsText = obj.value(QStringLiteral("owner")).toString();
    }
    if (item.artistsText.isEmpty() && obj.contains(QStringLiteral("authors"))) {
        item.artistsText = joinNames(obj.value(QStringLiteral("authors")).toArray());
    }
    if (item.artistsText.isEmpty() && obj.contains(QStringLiteral("publisher"))) {
        item.artistsText = obj.value(QStringLiteral("publisher")).toString();
    }

    if (obj.contains(QStringLiteral("album")) && obj.value(QStringLiteral("album")).isObject()) {
        item.albumName = obj.value(QStringLiteral("album")).toObject().value(QStringLiteral("name")).toString();
    } else if (obj.contains(QStringLiteral("podcast")) && obj.value(QStringLiteral("podcast")).isObject()) {
        item.albumName = obj.value(QStringLiteral("podcast")).toObject().value(QStringLiteral("name")).toString();
    }

    const QJsonObject meta = obj.value(QStringLiteral("metadata")).toObject();
    item.description = meta.value(QStringLiteral("description")).toString();
    if (item.description.isEmpty()) {
        item.description = meta.value(QStringLiteral("review")).toString();
    }

    const QJsonArray chaps = meta.value(QStringLiteral("chapters")).toArray();
    for (int i = 0; i < chaps.size(); ++i) {
        const QJsonObject ch = chaps.at(i).toObject();
        QVariantMap cm;
        cm.insert(QStringLiteral("position"), ch.value(QStringLiteral("position")).toInt(i));
        cm.insert(QStringLiteral("name"), ch.value(QStringLiteral("name")).toString());
        cm.insert(QStringLiteral("start"), ch.value(QStringLiteral("start")).toDouble(0.0));
        cm.insert(QStringLiteral("end"), ch.value(QStringLiteral("end")).toDouble(0.0));
        item.chapters.append(cm);
    }

    if (!item.artistsText.isEmpty() && !item.albumName.isEmpty()) {
        item.subtitle = QCoreApplication::translate("ma::MaModels", "%1 • %2")
                            .arg(item.artistsText, item.albumName);
    } else if (!item.artistsText.isEmpty()) {
        item.subtitle = item.artistsText;
    } else if (!item.albumName.isEmpty()) {
        item.subtitle = item.albumName;
    } else if (item.year > 0) {
        item.subtitle = QString::number(item.year);
    } else if (!item.mediaType.isEmpty() && item.mediaType != QLatin1String("unknown")) {
        item.subtitle = localizedMediaType(item.mediaType);
    }

    return item;
}

QVector<MediaItem> parseMediaItemArray(const QJsonArray &arr)
{
    QVector<MediaItem> out;
    out.reserve(arr.size());
    for (const QJsonValue &v : arr) {
        if (v.isObject()) {
            out.append(parseMediaItem(v.toObject()));
        }
    }
    return out;
}

RecommendationGroup parseRecommendationGroup(const QJsonObject &obj)
{
    RecommendationGroup group;
    group.name = obj.value(QStringLiteral("name")).toString();
    group.subtitle = obj.value(QStringLiteral("subtitle")).toString();
    group.translationKey = obj.value(QStringLiteral("translation_key")).toString();
    group.uri = obj.value(QStringLiteral("uri")).toString();
    group.items = parseMediaItemArray(obj.value(QStringLiteral("items")).toArray());
    return group;
}

PlayerInfo parsePlayerInfo(const QJsonObject &obj)
{
    PlayerInfo p;
    p.playerId = obj.value(QStringLiteral("player_id")).toString();
    p.name = obj.value(QStringLiteral("display_name")).toString();
    if (p.name.isEmpty()) {
        p.name = obj.value(QStringLiteral("name")).toString();
    }
    p.provider = obj.value(QStringLiteral("provider")).toString();
    p.type = obj.value(QStringLiteral("type")).toString();
    p.icon = obj.value(QStringLiteral("icon")).toString();
    p.playbackState = obj.value(QStringLiteral("playback_state")).toString();
    if (p.playbackState.isEmpty()) {
        p.playbackState = obj.value(QStringLiteral("state")).toString(QStringLiteral("idle"));
    }
    p.activeSource = obj.value(QStringLiteral("active_source")).toString();
    p.activeGroup = obj.value(QStringLiteral("active_group")).toString();
    p.syncedTo = obj.value(QStringLiteral("synced_to")).toString();

    if (obj.contains(QStringLiteral("group_members"))) {
        p.groupMembers = toStringList(obj.value(QStringLiteral("group_members")).toArray());
    } else if (obj.contains(QStringLiteral("group_childs"))) {
        p.groupMembers = toStringList(obj.value(QStringLiteral("group_childs")).toArray());
    }
    p.canGroupWith = toStringList(obj.value(QStringLiteral("can_group_with")).toArray());
    p.supportedFeatures = toStringList(obj.value(QStringLiteral("supported_features")).toArray());

    p.elapsedTime = obj.value(QStringLiteral("elapsed_time")).toDouble(0.0);
    p.elapsedTimeLastUpdated = obj.value(QStringLiteral("elapsed_time_last_updated")).toDouble(0.0);
    p.volumeLevel = obj.value(QStringLiteral("volume_level")).toInt(0);
    p.volumeMuted = obj.value(QStringLiteral("volume_muted")).toBool(false);
    p.available = obj.value(QStringLiteral("available")).toBool(false);
    p.powered = obj.value(QStringLiteral("powered")).toBool(true);

    const QJsonObject cm = obj.value(QStringLiteral("current_media")).toObject();
    if (!cm.isEmpty()) {
        p.currentMedia.uri = cm.value(QStringLiteral("uri")).toString();
        p.currentMedia.mediaType = cm.value(QStringLiteral("media_type")).toString();
        p.currentMedia.title = cm.value(QStringLiteral("title")).toString();
        p.currentMedia.artist = cm.value(QStringLiteral("artist")).toString();
        p.currentMedia.album = cm.value(QStringLiteral("album")).toString();
        p.currentMedia.imageUrl = extractImageUrl(cm);
        if (p.currentMedia.imageUrl.isEmpty() && cm.value(QStringLiteral("image_url")).isString()) {
            p.currentMedia.imageUrl = cm.value(QStringLiteral("image_url")).toString();
        }
        p.currentMedia.queueId = cm.value(QStringLiteral("queue_id")).toString();
        p.currentMedia.queueItemId = cm.value(QStringLiteral("queue_item_id")).toString();
        p.currentMedia.duration = cm.value(QStringLiteral("duration")).toDouble(0.0);
    }

    return p;
}

QueueItem parseQueueItem(const QJsonObject &obj)
{
    QueueItem qi;
    qi.queueItemId = obj.value(QStringLiteral("queue_item_id")).toString();
    qi.name = obj.value(QStringLiteral("name")).toString();
    qi.sortIndex = obj.value(QStringLiteral("sort_index")).toInt(0);
    qi.duration = obj.value(QStringLiteral("duration")).toDouble(0.0);
    qi.available = obj.value(QStringLiteral("available")).toBool(true);
    qi.imageUrl = extractImageUrl(obj);

    const QJsonObject miObj = obj.value(QStringLiteral("media_item")).toObject();
    if (!miObj.isEmpty()) {
        const MediaItem mi = parseMediaItem(miObj);
        if (qi.name.isEmpty()) {
            qi.name = mi.name;
        }
        qi.uri = mi.uri;
        qi.mediaType = mi.mediaType;
        qi.itemId = mi.itemId;
        qi.provider = mi.provider;
        qi.artist = mi.artistsText;
        qi.album = mi.albumName;
        if (qi.imageUrl.isEmpty()) {
            qi.imageUrl = mi.imageUrl;
        }
        if (qi.duration <= 0.0) {
            qi.duration = mi.duration;
        }
    }

    if (obj.contains(QStringLiteral("streamdetails"))) {
        qi.audioBadge = formatAudioBadge(obj.value(QStringLiteral("streamdetails")).toObject());
    }

    return qi;
}

QueueInfo parseQueueInfo(const QJsonObject &obj)
{
    QueueInfo q;
    q.queueId = obj.value(QStringLiteral("queue_id")).toString();
    q.displayName = obj.value(QStringLiteral("display_name")).toString();
    q.state = obj.value(QStringLiteral("state")).toString(QStringLiteral("idle"));
    q.repeatMode = obj.value(QStringLiteral("repeat_mode")).toString(QStringLiteral("off"));
    q.available = obj.value(QStringLiteral("available")).toBool(false);
    q.active = obj.value(QStringLiteral("active")).toBool(false);
    q.shuffleEnabled = obj.value(QStringLiteral("shuffle_enabled")).toBool(false);
    q.items = obj.value(QStringLiteral("items")).toInt(0);
    q.currentIndex = obj.value(QStringLiteral("current_index")).toInt(-1);
    q.elapsedTime = obj.value(QStringLiteral("elapsed_time")).toDouble(0.0);
    q.elapsedTimeLastUpdated = obj.value(QStringLiteral("elapsed_time_last_updated")).toDouble(0.0);

    const QJsonObject cur = obj.value(QStringLiteral("current_item")).toObject();
    if (!cur.isEmpty()) {
        q.currentItem = parseQueueItem(cur);
    }

    return q;
}

QVariantMap mediaItemToVariantMap(const MediaItem &item)
{
    QVariantMap m;
    m.insert(QStringLiteral("itemId"), item.itemId);
    m.insert(QStringLiteral("provider"), item.provider);
    m.insert(QStringLiteral("mediaType"), item.mediaType);
    m.insert(QStringLiteral("name"), item.name);
    m.insert(QStringLiteral("sortName"), item.sortName);
    m.insert(QStringLiteral("uri"), item.uri);
    m.insert(QStringLiteral("imageUrl"), item.imageUrl);
    m.insert(QStringLiteral("subtitle"), item.subtitle);
    m.insert(QStringLiteral("artistsText"), item.artistsText);
    m.insert(QStringLiteral("albumName"), item.albumName);
    m.insert(QStringLiteral("albumType"), item.albumType);
    m.insert(QStringLiteral("path"), item.path);
    m.insert(QStringLiteral("description"), item.description);
    m.insert(QStringLiteral("libraryItemId"), item.libraryItemId);
    m.insert(QStringLiteral("year"), item.year);
    m.insert(QStringLiteral("duration"), item.duration);
    m.insert(QStringLiteral("durationText"), formatDuration(item.duration));
    m.insert(QStringLiteral("discNumber"), item.discNumber);
    m.insert(QStringLiteral("trackNumber"), item.trackNumber);
    m.insert(QStringLiteral("favorite"), item.favorite);
    m.insert(QStringLiteral("isPlayable"), item.isPlayable);
    m.insert(QStringLiteral("isFolder"), item.isFolder);
    m.insert(QStringLiteral("chapters"), item.chapters);
    return m;
}

QVariantList mediaItemsToVariantList(const QVector<MediaItem> &items)
{
    QVariantList list;
    list.reserve(items.size());
    for (const MediaItem &item : items) {
        list.append(mediaItemToVariantMap(item));
    }
    return list;
}

QString formatDuration(double seconds)
{
    if (seconds <= 0.0) {
        return QString();
    }
    const int total = static_cast<int>(seconds + 0.5);
    const int hrs = total / 3600;
    const int mins = (total % 3600) / 60;
    const int secs = total % 60;
    if (hrs > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(hrs)
            .arg(mins, 2, 10, QLatin1Char('0'))
            .arg(secs, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(mins)
        .arg(secs, 2, 10, QLatin1Char('0'));
}

QString mediaTypeEndpoint(const QString &mediaType)
{
    if (mediaType == QLatin1String("artist")) {
        return QStringLiteral("music/artists/library_items");
    }
    if (mediaType == QLatin1String("album")) {
        return QStringLiteral("music/albums/library_items");
    }
    if (mediaType == QLatin1String("track")) {
        return QStringLiteral("music/tracks/library_items");
    }
    if (mediaType == QLatin1String("playlist")) {
        return QStringLiteral("music/playlists/library_items");
    }
    if (mediaType == QLatin1String("radio")) {
        return QStringLiteral("music/radios/library_items");
    }
    if (mediaType == QLatin1String("audiobook")) {
        return QStringLiteral("music/audiobooks/library_items");
    }
    if (mediaType == QLatin1String("podcast")) {
        return QStringLiteral("music/podcasts/library_items");
    }
    return QString();
}

} // namespace MaJson
} // namespace ma
