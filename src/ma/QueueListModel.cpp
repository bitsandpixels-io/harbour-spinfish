#include "ma/QueueListModel.h"

#include "ma/MaClient.h"
#include "ma/PlayerListModel.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>

namespace ma {

QueueListModel::QueueListModel(MaClient *client,
                               PlayerListModel *players,
                               QObject *parent)
    : QAbstractListModel(parent)
    , m_client(client)
    , m_players(players)
{
    if (m_players) {
        m_queueId = m_players->activeQueueId();
        connect(m_players, &PlayerListModel::activeQueueIdChanged,
                this, &QueueListModel::onActiveQueueChanged);
        connect(m_players, &PlayerListModel::activeMediaChanged,
                this, &QueueListModel::onActiveMediaChanged);
    }
    if (m_client) {
        connect(m_client, &MaClient::queueItemsUpdated,
                this, &QueueListModel::onQueueItemsUpdated);
    }
}

QueueListModel::~QueueListModel() = default;

int QueueListModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return m_items.size();
}

QVariant QueueListModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size()) {
        return QVariant();
    }
    const QueueItem &item = m_items.at(index.row());
    const int curIdx = m_players ? m_players->activeQueueIndex() : -1;

    switch (role) {
    case QueueItemIdRole:
        return item.queueItemId;
    case NameRole:
        return item.name;
    case ArtistRole:
        return item.artist;
    case AlbumRole:
        return item.album;
    case DurationRole:
        return item.duration;
    case DurationTextRole:
        return MaJson::formatDuration(item.duration);
    case ImageUrlRole:
        return item.imageUrl;
    case SortIndexRole:
        return item.sortIndex;
    case IsCurrentRole:
        return curIdx >= 0 && index.row() == curIdx;
    case UriRole:
        return item.uri;
    case MediaTypeRole:
        return item.mediaType;
    case ItemIdRole:
        return item.itemId;
    case ProviderRole:
        return item.provider;
    case AudioBadgeRole:
        return item.audioBadge;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> QueueListModel::roleNames() const
{
    QHash<int, QByteArray> roles;
    roles.insert(QueueItemIdRole, "queueItemId");
    roles.insert(NameRole, "name");
    roles.insert(ArtistRole, "artist");
    roles.insert(AlbumRole, "album");
    roles.insert(DurationRole, "duration");
    roles.insert(DurationTextRole, "durationText");
    roles.insert(ImageUrlRole, "imageUrl");
    roles.insert(SortIndexRole, "sortIndex");
    roles.insert(IsCurrentRole, "isCurrent");
    roles.insert(UriRole, "uri");
    roles.insert(MediaTypeRole, "mediaType");
    roles.insert(ItemIdRole, "itemId");
    roles.insert(ProviderRole, "provider");
    roles.insert(AudioBadgeRole, "audioBadge");
    return roles;
}

bool QueueListModel::canFetchMore(const QModelIndex &parent) const
{
    if (parent.isValid() || m_loading || m_queueId.isEmpty()) {
        return false;
    }
    return m_hasMore;
}

void QueueListModel::fetchMore(const QModelIndex &parent)
{
    if (parent.isValid() || !canFetchMore(parent)) {
        return;
    }
    fetchPage(m_items.size(), false);
}

QString QueueListModel::queueId() const
{
    return m_queueId;
}

bool QueueListModel::loading() const
{
    return m_loading;
}

int QueueListModel::count() const
{
    return m_items.size();
}

QString QueueListModel::errorText() const
{
    return m_errorText;
}

void QueueListModel::reload()
{
    ++m_generation;
    m_hasMore = false;
    m_dirty = false;
    setErrorText(QString());

    if (m_queueId.isEmpty() || !m_client || m_client->state() != MaClient::ClientState::Ready) {
        if (!m_items.isEmpty()) {
            beginResetModel();
            m_items.clear();
            endResetModel();
            emit countChanged();
        }
        m_lastCurrentIndex = -1;
        setLoading(false);
        return;
    }

    fetchPage(0, true);
}

void QueueListModel::setPageActive(bool active)
{
    if (m_pageActive == active) {
        return;
    }
    m_pageActive = active;
    if (m_pageActive && (m_dirty || (m_items.isEmpty() && !m_queueId.isEmpty()))) {
        reload();
    }
}

void QueueListModel::onActiveQueueChanged(const QString &queueId)
{
    if (m_queueId == queueId) {
        return;
    }
    m_queueId = queueId;
    emit queueIdChanged();
    if (m_pageActive) {
        reload();
        return;
    }
    ++m_generation;
    m_hasMore = false;
    m_dirty = true;
    m_lastCurrentIndex = -1;
    setLoading(false);
    if (!m_items.isEmpty()) {
        beginResetModel();
        m_items.clear();
        endResetModel();
        emit countChanged();
    }
}

void QueueListModel::onActiveMediaChanged()
{
    const int curIdx = m_players ? m_players->activeQueueIndex() : -1;
    if (curIdx == m_lastCurrentIndex) {
        return;
    }
    const int prevIdx = m_lastCurrentIndex;
    m_lastCurrentIndex = curIdx;
    if (m_items.isEmpty()) {
        return;
    }
    if (prevIdx >= 0 && prevIdx < m_items.size()) {
        emit dataChanged(index(prevIdx), index(prevIdx), {IsCurrentRole});
    }
    if (curIdx >= 0 && curIdx < m_items.size() && curIdx != prevIdx) {
        emit dataChanged(index(curIdx), index(curIdx), {IsCurrentRole});
    }
}

void QueueListModel::onQueueItemsUpdated(const QJsonObject &queueObj)
{
    const QString updatedId = queueObj.value(QStringLiteral("queue_id")).toString();
    if (!updatedId.isEmpty() && updatedId == m_queueId) {
        if (m_pageActive) {
            reload();
        } else {
            m_dirty = true;
        }
    }
}

void QueueListModel::fetchPage(int offset, bool reset)
{
    if (!m_client || m_queueId.isEmpty()) {
        return;
    }
    const quint64 gen = m_generation;
    setLoading(true);

    QJsonObject args;
    args.insert(QStringLiteral("queue_id"), m_queueId);
    args.insert(QStringLiteral("limit"), kPageSize);
    args.insert(QStringLiteral("offset"), offset);

    QPointer<QueueListModel> guard(this);
    m_client->sendCommand(QStringLiteral("player_queues/items"), args, this,
                          [guard, gen, reset](const QJsonValue &res, const QString &err) {
        if (!guard || gen != guard->m_generation) {
            return;
        }
        guard->setLoading(false);
        if (!err.isEmpty()) {
            guard->setErrorText(err);
            return;
        }
        const QJsonArray arr = res.toArray();
        QVector<QueueItem> parsed;
        parsed.reserve(arr.size());
        for (const QJsonValue &v : arr) {
            if (v.isObject()) {
                parsed.append(MaJson::parseQueueItem(v.toObject()));
            }
        }
        guard->m_hasMore = parsed.size() >= kPageSize;

        if (reset) {
            guard->m_lastCurrentIndex = guard->m_players ? guard->m_players->activeQueueIndex() : -1;
            guard->beginResetModel();
            guard->m_items = std::move(parsed);
            guard->endResetModel();
        } else if (!parsed.isEmpty()) {
            const int first = guard->m_items.size();
            const int last = first + parsed.size() - 1;
            guard->beginInsertRows(QModelIndex(), first, last);
            for (const QueueItem &qi : parsed) {
                guard->m_items.append(qi);
            }
            guard->endInsertRows();
        }
        emit guard->countChanged();
    });
}

void QueueListModel::setLoading(bool loading)
{
    if (m_loading == loading) {
        return;
    }
    m_loading = loading;
    emit loadingChanged();
}

void QueueListModel::setErrorText(const QString &error)
{
    if (m_errorText == error) {
        return;
    }
    m_errorText = error;
    emit errorTextChanged();
}

} // namespace ma
