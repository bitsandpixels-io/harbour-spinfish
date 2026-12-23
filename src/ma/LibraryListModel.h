#pragma once

#include "ma/MaModels.h"

#include <QAbstractListModel>
#include <QString>
#include <QTimer>
#include <QVector>

namespace ma {

class MaClient;

/**
 * @brief Paginated Music Assistant library list model (limit=50, fetchMore).
 */
class LibraryListModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(ma::MaClient* client READ client WRITE setClient NOTIFY clientChanged)
    Q_PROPERTY(QString mediaType READ mediaType WRITE setMediaType NOTIFY mediaTypeChanged)
    Q_PROPERTY(QString orderBy READ orderBy WRITE setOrderBy NOTIFY orderByChanged)
    Q_PROPERTY(bool favoritesOnly READ favoritesOnly WRITE setFavoritesOnly NOTIFY favoritesOnlyChanged)
    Q_PROPERTY(QString albumTypeFilter READ albumTypeFilter WRITE setAlbumTypeFilter NOTIFY albumTypeFilterChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY searchQueryChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)

public:
    enum Roles {
        ItemIdRole = Qt::UserRole + 1,
        ProviderRole,
        MediaTypeRole,
        NameRole,
        SubtitleRole,
        ArtistsTextRole,
        AlbumNameRole,
        UriRole,
        ImageUrlRole,
        FavoriteRole,
        DurationRole,
        DurationTextRole,
        YearRole,
        LibraryItemIdRole,
        IsPlayableRole
    };

    static constexpr int kPageSize = 50;

    explicit LibraryListModel(QObject *parent = nullptr);
    ~LibraryListModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;
    bool canFetchMore(const QModelIndex &parent) const override;
    void fetchMore(const QModelIndex &parent) override;

    MaClient *client() const;
    void setClient(MaClient *client);

    QString mediaType() const;
    void setMediaType(const QString &mediaType);

    QString orderBy() const;
    void setOrderBy(const QString &orderBy);

    bool favoritesOnly() const;
    void setFavoritesOnly(bool favoritesOnly);

    QString albumTypeFilter() const;
    void setAlbumTypeFilter(const QString &filter);

    QString searchQuery() const;
    void setSearchQuery(const QString &query);

    bool loading() const;
    int count() const;
    QString errorText() const;

    /** @brief Resets pagination and fetches page 0 using current sort/filter/search properties. */
    Q_INVOKABLE void reload();

    /** @brief Returns URIs of all currently loaded playable items for "Play/Shuffle All". */
    Q_INVOKABLE QStringList allPlayableUris() const;

signals:
    void clientChanged();
    void mediaTypeChanged();
    void orderByChanged();
    void favoritesOnlyChanged();
    void albumTypeFilterChanged();
    void searchQueryChanged();
    void loadingChanged();
    void countChanged();
    void errorTextChanged();

private slots:
    void onMediaItemUpdated(const QJsonValue &itemVal);
    void onMediaItemDeleted(const QJsonValue &itemVal);
    void onClientAuthenticated();

private:
    void scheduleReload(int delayMs = 0);
    void fetchPage(int offset, bool reset);
    void setLoading(bool loading);
    void setErrorText(const QString &error);

    MaClient *m_client = nullptr;
    QString m_mediaType;
    QString m_orderBy = QStringLiteral("sort_name");
    bool m_favoritesOnly = false;
    QString m_albumTypeFilter;
    QString m_searchQuery;

    QVector<MediaItem> m_items;
    bool m_loading = false;
    bool m_hasMore = false;
    quint64 m_generation = 0;
    QString m_errorText;
    QTimer m_reloadTimer;
};

} // namespace ma
