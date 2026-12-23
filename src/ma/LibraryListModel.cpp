#include "ma/LibraryListModel.h"

#include "ma/MaClient.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>

namespace ma {

LibraryListModel::LibraryListModel(QObject *parent)
    : QAbstractListModel(parent)
{
    m_reloadTimer.setSingleShot(true);
    connect(&m_reloadTimer, &QTimer::timeout, this, &LibraryListModel::reload);
}

LibraryListModel::~LibraryListModel() = default;

int LibraryListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return m_items.size();
}

QVariant LibraryListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size()) {
        return QVariant();
    }
    const MediaItem &item = m_items.at(index.row());
    switch (role) {
    case ItemIdRole:
        return item.itemId;
    case ProviderRole:
        return item.provider;
    case MediaTypeRole:
        return item.mediaType;
    case NameRole:
        return item.name;
    case SubtitleRole:
        return item.subtitle;
    case ArtistsTextRole:
        return item.artistsText;
    case AlbumNameRole:
        return item.albumName;
    case UriRole:
        return item.uri;
    case ImageUrlRole:
        return item.imageUrl;
    case FavoriteRole:
        return item.favorite;
    case DurationRole:
        return item.duration;
    case DurationTextRole:
        return MaJson::formatDuration(item.duration);
    case YearRole:
        return item.year;
    case LibraryItemIdRole:
        return item.libraryItemId;
    case IsPlayableRole:
        return item.isPlayable;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> LibraryListModel::roleNames() const
{
    QHash<int, QByteArray> roles;
    roles.insert(ItemIdRole, "itemId");
    roles.insert(ProviderRole, "provider");
    roles.insert(MediaTypeRole, "mediaType");
    roles.insert(NameRole, "name");
    roles.insert(SubtitleRole, "subtitle");
    roles.insert(ArtistsTextRole, "artistsText");
    roles.insert(AlbumNameRole, "albumName");
    roles.insert(UriRole, "uri");
    roles.insert(ImageUrlRole, "imageUrl");
    roles.insert(FavoriteRole, "favorite");
    roles.insert(DurationRole, "duration");
    roles.insert(DurationTextRole, "durationText");
    roles.insert(YearRole, "year");
    roles.insert(LibraryItemIdRole, "libraryItemId");
    roles.insert(IsPlayableRole, "isPlayable");
    return roles;
}

bool LibraryListModel::canFetchMore(const QModelIndex &parent) const
{
    if (parent.isValid() || m_loading || m_mediaType.isEmpty()) {
        return false;
    }
    return m_hasMore;
}

void LibraryListModel::fetchMore(const QModelIndex &parent)
{
    if (parent.isValid() || !canFetchMore(parent)) {
        return;
    }
    fetchPage(m_items.size(), false);
}

MaClient *LibraryListModel::client() const
{
    return m_client;
}

void LibraryListModel::setClient(MaClient *client)
{
    if (m_client == client) {
        return;
    }
    if (m_client) {
        disconnect(m_client, nullptr, this, nullptr);
    }
    m_client = client;
    if (m_client) {
        connect(m_client, &MaClient::authenticated,
                this, &LibraryListModel::onClientAuthenticated);
        connect(m_client, &MaClient::mediaItemUpdated,
                this, &LibraryListModel::onMediaItemUpdated);
        connect(m_client, &MaClient::mediaItemDeleted,
                this, &LibraryListModel::onMediaItemDeleted);
    }
    emit clientChanged();
    scheduleReload(0);
}

QString LibraryListModel::mediaType() const
{
    return m_mediaType;
}

void LibraryListModel::setMediaType(const QString &mediaType)
{
    if (m_mediaType == mediaType) {
        return;
    }
    m_mediaType = mediaType;
    emit mediaTypeChanged();
    scheduleReload(0);
}

QString LibraryListModel::orderBy() const
{
    return m_orderBy;
}

void LibraryListModel::setOrderBy(const QString &orderBy)
{
    if (m_orderBy == orderBy) {
        return;
    }
    m_orderBy = orderBy;
    emit orderByChanged();
    scheduleReload(0);
}

bool LibraryListModel::favoritesOnly() const
{
    return m_favoritesOnly;
}

void LibraryListModel::setFavoritesOnly(bool favoritesOnly)
{
    if (m_favoritesOnly == favoritesOnly) {
        return;
    }
    m_favoritesOnly = favoritesOnly;
    emit favoritesOnlyChanged();
    scheduleReload(0);
}

QString LibraryListModel::albumTypeFilter() const
{
    return m_albumTypeFilter;
}

void LibraryListModel::setAlbumTypeFilter(const QString &filter)
{
    if (m_albumTypeFilter == filter) {
        return;
    }
    m_albumTypeFilter = filter;
    emit albumTypeFilterChanged();
    scheduleReload(0);
}

QString LibraryListModel::searchQuery() const
{
    return m_searchQuery;
}

void LibraryListModel::setSearchQuery(const QString &query)
{
    if (m_searchQuery == query) {
        return;
    }
    // Debounce search text typing (250ms) so QML SearchField keystrokes don't fire
    // an RPC query on every single letter.
    m_searchQuery = query;
    emit searchQueryChanged();
    scheduleReload(250);
}

bool LibraryListModel::loading() const
{
    return m_loading;
}

int LibraryListModel::count() const
{
    return m_items.size();
}

QString LibraryListModel::errorText() const
{
    return m_errorText;
}

void LibraryListModel::reload()
{
    m_reloadTimer.stop();
    // Generation counter invalidates in-flight RPC replies from an earlier filter/sort
    // so slow responses can't stomp newer results.
    ++m_generation;
    m_hasMore = false;
    setErrorText(QString());

    const QString endpoint = MaJson::mediaTypeEndpoint(m_mediaType);
    if (endpoint.isEmpty() || !m_client || m_client->state() != MaClient::ClientState::Ready) {
        if (!m_items.isEmpty()) {
            beginResetModel();
            m_items.clear();
            endResetModel();
            emit countChanged();
        }
        setLoading(false);
        return;
    }

    fetchPage(0, true);
}

QStringList LibraryListModel::allPlayableUris() const
{
    QStringList uris;
    uris.reserve(m_items.size());
    for (const MediaItem &item : m_items) {
        if (item.isPlayable && !item.uri.isEmpty()) {
            uris.append(item.uri);
        }
    }
    return uris;
}

void LibraryListModel::onClientAuthenticated()
{
    scheduleReload(0);
}

void LibraryListModel::onMediaItemUpdated(const QJsonValue &itemVal)
{
    if (!itemVal.isObject()) {
        return;
    }
    const MediaItem updated = MaJson::parseMediaItem(itemVal.toObject());
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).uri == updated.uri
            || (m_items.at(i).itemId == updated.itemId && m_items.at(i).mediaType == updated.mediaType)) {
            if (m_favoritesOnly && !updated.favorite) {
                beginRemoveRows(QModelIndex(), i, i);
                m_items.removeAt(i);
                endRemoveRows();
                emit countChanged();
            } else {
                m_items[i] = updated;
                emit dataChanged(index(i), index(i));
            }
            break;
        }
    }
}

void LibraryListModel::onMediaItemDeleted(const QJsonValue &itemVal)
{
    const QString targetUri = itemVal.isObject()
                                  ? itemVal.toObject().value(QStringLiteral("uri")).toString()
                                  : itemVal.toString();
    if (targetUri.isEmpty()) {
        return;
    }
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).uri == targetUri) {
            beginRemoveRows(QModelIndex(), i, i);
            m_items.removeAt(i);
            endRemoveRows();
            emit countChanged();
            break;
        }
    }
}

void LibraryListModel::scheduleReload(int delayMs)
{
    m_reloadTimer.start(delayMs);
}

void LibraryListModel::fetchPage(int offset, bool reset)
{
    const QString endpoint = MaJson::mediaTypeEndpoint(m_mediaType);
    if (endpoint.isEmpty() || !m_client) {
        return;
    }
    const quint64 gen = m_generation;
    setLoading(true);

    QJsonObject args;
    args.insert(QStringLiteral("limit"), kPageSize);
    args.insert(QStringLiteral("offset"), offset);
    if (!m_orderBy.isEmpty()) {
        args.insert(QStringLiteral("order_by"), m_orderBy);
    }
    if (m_favoritesOnly) {
        args.insert(QStringLiteral("favorite"), true);
    }
    if (!m_searchQuery.trimmed().isEmpty()) {
        args.insert(QStringLiteral("search"), m_searchQuery.trimmed());
    }
    if (m_mediaType == QLatin1String("album") && !m_albumTypeFilter.isEmpty()) {
        args.insert(QStringLiteral("album_types"), QJsonArray{m_albumTypeFilter});
    }

    QPointer<LibraryListModel> guard(this);
    m_client->sendCommand(endpoint, args, this, [guard, gen, reset](const QJsonValue &res, const QString &err) {
        if (!guard || gen != guard->m_generation) {
            return;
        }
        guard->setLoading(false);
        if (!err.isEmpty()) {
            guard->setErrorText(err);
            return;
        }

        const QJsonArray arr = res.isArray()
                                   ? res.toArray()
                                   : res.toObject().value(QStringLiteral("items")).toArray();
        QVector<MediaItem> parsed = MaJson::parseMediaItemArray(arr);
        guard->m_hasMore = parsed.size() >= kPageSize;

        if (reset) {
            guard->beginResetModel();
            guard->m_items = std::move(parsed);
            guard->endResetModel();
        } else if (!parsed.isEmpty()) {
            const int first = guard->m_items.size();
            const int last = first + parsed.size() - 1;
            guard->beginInsertRows(QModelIndex(), first, last);
            for (const MediaItem &item : parsed) {
                guard->m_items.append(item);
            }
            guard->endInsertRows();
        }
        emit guard->countChanged();
    });
}

void LibraryListModel::setLoading(bool loading)
{
    if (m_loading == loading) {
        return;
    }
    m_loading = loading;
    emit loadingChanged();
}

void LibraryListModel::setErrorText(const QString &error)
{
    if (m_errorText == error) {
        return;
    }
    m_errorText = error;
    emit errorTextChanged();
}

} // namespace ma
