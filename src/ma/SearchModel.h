#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>

namespace ma {

class MaClient;

/**
 * @brief Debounced unified search across all Music Assistant media types.
 */
class SearchModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ma::MaClient* client READ client WRITE setClient NOTIFY clientChanged)
    Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
    Q_PROPERTY(QVariantList artists READ artists NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList albums READ albums NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList tracks READ tracks NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList playlists READ playlists NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList radios READ radios NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList podcasts READ podcasts NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList audiobooks READ audiobooks NOTIFY resultsChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY resultsChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)

public:
    explicit SearchModel(QObject *parent = nullptr);
    ~SearchModel() override;

    MaClient *client() const;
    void setClient(MaClient *client);

    QString query() const;
    void setQuery(const QString &query);

    QVariantList artists() const;
    QVariantList albums() const;
    QVariantList tracks() const;
    QVariantList playlists() const;
    QVariantList radios() const;
    QVariantList podcasts() const;
    QVariantList audiobooks() const;
    int totalCount() const;
    bool loading() const;
    QString errorText() const;

    /** @brief Runs unified music/search immediately across all 7 media types. */
    Q_INVOKABLE void searchNow();

    /** @brief Cancels pending debounced search and clears all result lists. */
    Q_INVOKABLE void clear();

signals:
    void clientChanged();
    void queryChanged();
    void resultsChanged();
    void loadingChanged();
    void errorTextChanged();

private slots:
    void executeSearch();

private:
    void setLoading(bool loading);
    void setErrorText(const QString &error);

    MaClient *m_client = nullptr;
    QString m_query;
    QVariantList m_artists;
    QVariantList m_albums;
    QVariantList m_tracks;
    QVariantList m_playlists;
    QVariantList m_radios;
    QVariantList m_podcasts;
    QVariantList m_audiobooks;
    bool m_loading = false;
    quint64 m_generation = 0;
    QString m_errorText;
    QTimer m_debounceTimer;
};

} // namespace ma
