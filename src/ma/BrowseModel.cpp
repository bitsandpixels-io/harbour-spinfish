#include "ma/BrowseModel.h"

#include "ma/MaClient.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>

namespace ma {

BrowseModel::BrowseModel(QObject *parent)
    : QAbstractListModel(parent)
{
    m_reloadTimer.setSingleShot(true);
    connect(&m_reloadTimer, &QTimer::timeout, this, &BrowseModel::reload);
}

BrowseModel::~BrowseModel() = default;

int BrowseModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return m_items.size();
}

QVariant BrowseModel::data(const QModelIndex &index, int role) const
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
    case UriRole:
        return item.uri;
    case PathRole:
        return item.path;
    case ImageUrlRole:
        return item.imageUrl;
    case FavoriteRole:
        return item.favorite;
    case IsPlayableRole:
        return item.isPlayable;
    case IsFolderRole:
        return item.isFolder;
    case DurationTextRole:
        return MaJson::formatDuration(item.duration);
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> BrowseModel::roleNames() const
{
    QHash<int, QByteArray> roles;
    roles.insert(ItemIdRole, "itemId");
    roles.insert(ProviderRole, "provider");
    roles.insert(MediaTypeRole, "mediaType");
    roles.insert(NameRole, "name");
    roles.insert(SubtitleRole, "subtitle");
    roles.insert(UriRole, "uri");
    roles.insert(PathRole, "path");
    roles.insert(ImageUrlRole, "imageUrl");
    roles.insert(FavoriteRole, "favorite");
    roles.insert(IsPlayableRole, "isPlayable");
    roles.insert(IsFolderRole, "isFolder");
    roles.insert(DurationTextRole, "durationText");
    return roles;
}

MaClient *BrowseModel::client() const
{
    return m_client;
}

void BrowseModel::setClient(MaClient *client)
{
    if (m_client == client) {
        return;
    }
    if (m_client) {
        disconnect(m_client, nullptr, this, nullptr);
    }
    m_client = client;
    if (m_client) {
        connect(m_client, &MaClient::authenticated, this, &BrowseModel::reload);
    }
    emit clientChanged();
    scheduleReload();
}

QString BrowseModel::path() const
{
    return m_path;
}

void BrowseModel::setPath(const QString &path)
{
    if (m_path == path) {
        return;
    }
    m_path = path;
    emit pathChanged();
    scheduleReload();
}

bool BrowseModel::loading() const
{
    return m_loading;
}

int BrowseModel::count() const
{
    return m_items.size();
}

QString BrowseModel::errorText() const
{
    return m_errorText;
}

void BrowseModel::reload()
{
    m_reloadTimer.stop();
    ++m_generation;
    setErrorText(QString());

    if (!m_client || m_client->state() != MaClient::ClientState::Ready) {
        if (!m_items.isEmpty()) {
            beginResetModel();
            m_items.clear();
            endResetModel();
            emit countChanged();
        }
        setLoading(false);
        return;
    }

    const quint64 gen = m_generation;
    setLoading(true);

    QJsonObject args;
    if (!m_path.isEmpty()) {
        args.insert(QStringLiteral("path"), m_path);
    }

    QPointer<BrowseModel> guard(this);
    m_client->sendCommand(QStringLiteral("music/browse"), args, this,
                          [guard, gen](const QJsonValue &res, const QString &err) {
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
        for (MediaItem &it : parsed) {
            if (!it.path.isEmpty() && (it.mediaType == QLatin1String("folder") || it.mediaType.isEmpty())) {
                it.isFolder = true;
            }
        }
        guard->beginResetModel();
        guard->m_items = std::move(parsed);
        guard->endResetModel();
        emit guard->countChanged();
    });
}

void BrowseModel::scheduleReload()
{
    m_reloadTimer.start(0);
}

void BrowseModel::setLoading(bool loading)
{
    if (m_loading == loading) {
        return;
    }
    m_loading = loading;
    emit loadingChanged();
}

void BrowseModel::setErrorText(const QString &error)
{
    if (m_errorText == error) {
        return;
    }
    m_errorText = error;
    emit errorTextChanged();
}

} // namespace ma
