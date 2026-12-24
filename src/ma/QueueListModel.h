#pragma once

#include "ma/MaModels.h"

#include <QAbstractListModel>
#include <QString>
#include <QVector>

namespace ma {

class MaClient;
class PlayerListModel;

/**
 * @brief List model for the active Music Assistant player queue (player_queues/items).
 */
class QueueListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString queueId READ queueId NOTIFY queueIdChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)

public:
    enum Roles {
        QueueItemIdRole = Qt::UserRole + 1,
        NameRole,
        ArtistRole,
        AlbumRole,
        DurationRole,
        DurationTextRole,
        ImageUrlRole,
        SortIndexRole,
        IsCurrentRole,
        UriRole,
        MediaTypeRole,
        ItemIdRole,
        ProviderRole,
        AudioBadgeRole
    };

    static constexpr int kPageSize = 100;

    explicit QueueListModel(MaClient *client,
                            PlayerListModel *players,
                            QObject *parent = nullptr);
    ~QueueListModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;
    bool canFetchMore(const QModelIndex &parent) const override;
    void fetchMore(const QModelIndex &parent) override;

    QString queueId() const;
    bool loading() const;
    int count() const;
    QString errorText() const;

    /** @brief Reloads page 0 of player_queues/items for the current active queue. */
    Q_INVOKABLE void reload();

    /** @brief Controls whether live queue events auto-fetch over the network (only while QueuePage is open). */
    Q_INVOKABLE void setPageActive(bool active);

signals:
    void queueIdChanged();
    void loadingChanged();
    void countChanged();
    void errorTextChanged();

private slots:
    void onActiveQueueChanged(const QString &queueId);
    void onActiveMediaChanged();
    void onQueueItemsUpdated(const QJsonObject &queueObj);

private:
    void fetchPage(int offset, bool reset);
    void setLoading(bool loading);
    void setErrorText(const QString &error);

    MaClient *m_client = nullptr;
    PlayerListModel *m_players = nullptr;
    QString m_queueId;
    QVector<QueueItem> m_items;
    bool m_loading = false;
    bool m_hasMore = false;
    bool m_pageActive = false;
    bool m_dirty = true;
    int m_lastCurrentIndex = -1;
    quint64 m_generation = 0;
    QString m_errorText;
};

} // namespace ma
