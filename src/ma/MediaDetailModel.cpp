#include "ma/MediaDetailModel.h"

#include "ma/MaClient.h"
#include "ma/MaModels.h"

#include <QJsonArray>
#include <QJsonObject>

namespace ma {

MediaDetailModel::MediaDetailModel(QObject *parent)
    : QObject(parent)
{
    m_reloadTimer.setSingleShot(true);
    connect(&m_reloadTimer, &QTimer::timeout, this, &MediaDetailModel::reload);
}

MediaDetailModel::~MediaDetailModel() = default;

MaClient *MediaDetailModel::client() const { return m_client; }

void MediaDetailModel::setClient(MaClient *client)
{
    if (m_client == client) {
        return;
    }
    if (m_client) {
        disconnect(m_client, nullptr, this, nullptr);
    }
    m_client = client;
    if (m_client) {
        connect(m_client, &MaClient::mediaItemUpdated,
                this, &MediaDetailModel::onMediaItemUpdated);
    }
    emit clientChanged();
    scheduleReload();
}

QString MediaDetailModel::itemId() const { return m_itemId; }
void MediaDetailModel::setItemId(const QString &itemId)
{
    if (m_itemId != itemId) {
        m_itemId = itemId;
        emit targetChanged();
        scheduleReload();
    }
}

QString MediaDetailModel::mediaType() const { return m_mediaType; }
void MediaDetailModel::setMediaType(const QString &mediaType)
{
    if (m_mediaType != mediaType) {
        m_mediaType = mediaType;
        emit targetChanged();
        scheduleReload();
    }
}

QString MediaDetailModel::provider() const { return m_provider; }
void MediaDetailModel::setProvider(const QString &provider)
{
    if (m_provider != provider) {
        m_provider = provider;
        emit targetChanged();
        scheduleReload();
    }
}

QString MediaDetailModel::uri() const { return m_uri; }
void MediaDetailModel::setUri(const QString &uri)
{
    if (m_uri != uri) {
        m_uri = uri;
        emit targetChanged();
        scheduleReload();
    }
}

QVariantMap MediaDetailModel::item() const { return m_item; }
QVariantList MediaDetailModel::tracks() const { return m_tracks; }
QVariantList MediaDetailModel::albums() const { return m_albums; }
bool MediaDetailModel::loading() const { return m_pending > 0; }
QString MediaDetailModel::errorText() const { return m_errorText; }

void MediaDetailModel::reload()
{
    m_reloadTimer.stop();
    const quint64 gen = ++m_generation;
    m_errorText.clear();
    emit errorTextChanged();

    if (!m_client || m_client->state() != MaClient::ClientState::Ready
        || ((m_itemId.isEmpty() || m_mediaType.isEmpty() || m_provider.isEmpty()) && m_uri.isEmpty())) {
        m_pending = 0;
        emit loadingChanged();
        return;
    }

    m_pending = 1;
    emit loadingChanged();

    QString cmd = QStringLiteral("music/item");
    QJsonObject args;
    if (!m_itemId.isEmpty() && !m_mediaType.isEmpty() && !m_provider.isEmpty()) {
        args.insert(QStringLiteral("item_id"), m_itemId);
        args.insert(QStringLiteral("media_type"), m_mediaType);
        args.insert(QStringLiteral("provider_instance_id_or_domain"), m_provider);
    } else {
        cmd = QStringLiteral("music/item_by_uri");
        args.insert(QStringLiteral("uri"), m_uri);
    }

    m_client->sendCommand(cmd, args, [this, gen](const QJsonValue &res, const QString &err) {
        if (gen != m_generation) {
            return;
        }
        if (err.isEmpty() && res.isObject()) {
            const MediaItem parsed = MaJson::parseMediaItem(res.toObject());
            m_item = MaJson::mediaItemToVariantMap(parsed);
            if (m_itemId.isEmpty()) {
                m_itemId = parsed.itemId;
            }
            if (m_mediaType.isEmpty()) {
                m_mediaType = parsed.mediaType;
            }
            if (m_provider.isEmpty()) {
                m_provider = parsed.provider;
            }
            if (m_uri.isEmpty()) {
                m_uri = parsed.uri;
            }
            emit itemChanged();
            loadSubItems(gen);
        } else if (!err.isEmpty()) {
            m_errorText = err;
            emit errorTextChanged();
        }
        decrementPending();
    });
}

QStringList MediaDetailModel::allTrackUris() const
{
    QStringList uris;
    uris.reserve(m_tracks.size());
    for (const QVariant &v : m_tracks) {
        const QString u = v.toMap().value(QStringLiteral("uri")).toString();
        if (!u.isEmpty()) {
            uris.append(u);
        }
    }
    return uris;
}

void MediaDetailModel::onMediaItemUpdated(const QJsonValue &itemVal)
{
    if (!itemVal.isObject()) {
        return;
    }
    const MediaItem updated = MaJson::parseMediaItem(itemVal.toObject());
    if ((!m_uri.isEmpty() && updated.uri == m_uri)
        || (updated.itemId == m_itemId && updated.mediaType == m_mediaType)) {
        m_item = MaJson::mediaItemToVariantMap(updated);
        emit itemChanged();
    }
}

void MediaDetailModel::scheduleReload()
{
    m_reloadTimer.start(0);
}

void MediaDetailModel::loadSubItems(quint64 gen)
{
    if (!m_client || m_itemId.isEmpty() || m_provider.isEmpty()) {
        return;
    }
    QJsonObject baseArgs;
    baseArgs.insert(QStringLiteral("item_id"), m_itemId);
    baseArgs.insert(QStringLiteral("provider_instance_id_or_domain"), m_provider);

    if (m_mediaType == QLatin1String("artist")) {
        m_pending += 2;
        emit loadingChanged();

        QJsonObject albumArgs = baseArgs;
        albumArgs.insert(QStringLiteral("in_library_only"), false);
        m_client->sendCommand(QStringLiteral("music/artists/artist_albums"), albumArgs,
                              [this, gen](const QJsonValue &res, const QString &err) {
            if (gen != m_generation) {
                return;
            }
            if (err.isEmpty()) {
                m_albums = MaJson::mediaItemsToVariantList(MaJson::parseMediaItemArray(res.toArray()));
                emit subItemsChanged();
            }
            decrementPending();
        });

        QJsonObject trackArgs = baseArgs;
        trackArgs.insert(QStringLiteral("in_library_only"), false);
        m_client->sendCommand(QStringLiteral("music/artists/artist_tracks"), trackArgs,
                              [this, gen](const QJsonValue &res, const QString &err) {
            if (gen != m_generation) {
                return;
            }
            if (err.isEmpty()) {
                m_tracks = MaJson::mediaItemsToVariantList(MaJson::parseMediaItemArray(res.toArray()));
                emit subItemsChanged();
            }
            decrementPending();
        });
    } else if (m_mediaType == QLatin1String("album")) {
        m_pending += 1;
        emit loadingChanged();

        QJsonObject args = baseArgs;
        args.insert(QStringLiteral("in_library_only"), false);
        m_client->sendCommand(QStringLiteral("music/albums/album_tracks"), args,
                              [this, gen](const QJsonValue &res, const QString &err) {
            if (gen != m_generation) {
                return;
            }
            if (err.isEmpty()) {
                m_tracks = MaJson::mediaItemsToVariantList(MaJson::parseMediaItemArray(res.toArray()));
                emit subItemsChanged();
            }
            decrementPending();
        });
    } else if (m_mediaType == QLatin1String("playlist")) {
        m_pending += 1;
        emit loadingChanged();

        QJsonObject args = baseArgs;
        args.insert(QStringLiteral("page"), 0);
        m_client->sendCommand(QStringLiteral("music/playlists/playlist_tracks"), args,
                              [this, gen](const QJsonValue &res, const QString &err) {
            if (gen != m_generation) {
                return;
            }
            if (err.isEmpty()) {
                const QJsonArray arr = res.isArray()
                                           ? res.toArray()
                                           : res.toObject().value(QStringLiteral("items")).toArray();
                m_tracks = MaJson::mediaItemsToVariantList(MaJson::parseMediaItemArray(arr));
                emit subItemsChanged();
            }
            decrementPending();
        });
    } else if (m_mediaType == QLatin1String("podcast")) {
        m_pending += 1;
        emit loadingChanged();

        m_client->sendCommand(QStringLiteral("music/podcasts/podcast_episodes"), baseArgs,
                              [this, gen](const QJsonValue &res, const QString &err) {
            if (gen != m_generation) {
                return;
            }
            if (err.isEmpty()) {
                const QJsonArray arr = res.isArray()
                                           ? res.toArray()
                                           : res.toObject().value(QStringLiteral("items")).toArray();
                m_tracks = MaJson::mediaItemsToVariantList(MaJson::parseMediaItemArray(arr));
                emit subItemsChanged();
            }
            decrementPending();
        });
    }
}

void MediaDetailModel::decrementPending()
{
    if (m_pending > 0) {
        --m_pending;
    }
    emit loadingChanged();
}

} // namespace ma
