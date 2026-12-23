#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

namespace ma {

class MaClient;

/**
 * @brief Detail loader for Artist, Album, Playlist, Podcast, or Audiobook pages.
 */
class MediaDetailModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ma::MaClient* client READ client WRITE setClient NOTIFY clientChanged)
    Q_PROPERTY(QString itemId READ itemId WRITE setItemId NOTIFY targetChanged)
    Q_PROPERTY(QString mediaType READ mediaType WRITE setMediaType NOTIFY targetChanged)
    Q_PROPERTY(QString provider READ provider WRITE setProvider NOTIFY targetChanged)
    Q_PROPERTY(QString uri READ uri WRITE setUri NOTIFY targetChanged)
    Q_PROPERTY(QVariantMap item READ item NOTIFY itemChanged)
    Q_PROPERTY(QVariantList tracks READ tracks NOTIFY subItemsChanged)
    Q_PROPERTY(QVariantList albums READ albums NOTIFY subItemsChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)

public:
    explicit MediaDetailModel(QObject *parent = nullptr);
    ~MediaDetailModel() override;

    MaClient *client() const;
    void setClient(MaClient *client);

    QString itemId() const;
    void setItemId(const QString &itemId);

    QString mediaType() const;
    void setMediaType(const QString &mediaType);

    QString provider() const;
    void setProvider(const QString &provider);

    QString uri() const;
    void setUri(const QString &uri);

    QVariantMap item() const;
    QVariantList tracks() const;
    QVariantList albums() const;
    bool loading() const;
    QString errorText() const;

    /** @brief Fetches item metadata plus sub-collections (artist albums/tracks, album/playlist tracks). */
    Q_INVOKABLE void reload();

    /** @brief Collects URIs of all loaded tracks for Play/Enqueue All actions. */
    Q_INVOKABLE QStringList allTrackUris() const;

signals:
    void clientChanged();
    void targetChanged();
    void itemChanged();
    void subItemsChanged();
    void loadingChanged();
    void errorTextChanged();

private slots:
    void onMediaItemUpdated(const QJsonValue &itemVal);

private:
    void scheduleReload();
    void loadSubItems(quint64 gen);
    void decrementPending();

    MaClient *m_client = nullptr;
    QString m_itemId;
    QString m_mediaType;
    QString m_provider;
    QString m_uri;

    QVariantMap m_item;
    QVariantList m_tracks;
    QVariantList m_albums;
    int m_pending = 0;
    quint64 m_generation = 0;
    QString m_errorText;
    QTimer m_reloadTimer;
};

} // namespace ma
