#pragma once

#include "ma/MaModels.h"

#include <QAbstractListModel>
#include <QString>
#include <QTimer>
#include <QVector>

namespace ma {

class MaClient;

/**
 * @brief Hierarchical folder/provider browse model backed by music/browse.
 */
class BrowseModel : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(ma::MaClient* client READ client WRITE setClient NOTIFY clientChanged)
    Q_PROPERTY(QString path READ path WRITE setPath NOTIFY pathChanged)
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
        UriRole,
        PathRole,
        ImageUrlRole,
        FavoriteRole,
        IsPlayableRole,
        IsFolderRole,
        DurationTextRole
    };

    explicit BrowseModel(QObject *parent = nullptr);
    ~BrowseModel() override;

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    MaClient *client() const;
    void setClient(MaClient *client);

    QString path() const;
    void setPath(const QString &path);

    bool loading() const;
    int count() const;
    QString errorText() const;

    /** @brief Fetches directory/provider entries for @p path via music/browse. */
    Q_INVOKABLE void reload();

signals:
    void clientChanged();
    void pathChanged();
    void loadingChanged();
    void countChanged();
    void errorTextChanged();

private:
    void scheduleReload();
    void setLoading(bool loading);
    void setErrorText(const QString &error);

    MaClient *m_client = nullptr;
    QString m_path;
    QVector<MediaItem> m_items;
    bool m_loading = false;
    quint64 m_generation = 0;
    QString m_errorText;
    QTimer m_reloadTimer;
};

} // namespace ma
