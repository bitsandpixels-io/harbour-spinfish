#pragma once

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>

namespace ma {

class MaClient;

/**
 * @brief Home/Discover data loader (recently played, in-progress, recommendations).
 */
class HomeModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(ma::MaClient* client READ client WRITE setClient NOTIFY clientChanged)
    Q_PROPERTY(QVariantList recentlyPlayed READ recentlyPlayed NOTIFY dataChanged)
    Q_PROPERTY(QVariantList inProgress READ inProgress NOTIFY dataChanged)
    Q_PROPERTY(QVariantList recommendations READ recommendations NOTIFY dataChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY errorTextChanged)

public:
    explicit HomeModel(QObject *parent = nullptr);
    ~HomeModel() override;

    MaClient *client() const;
    void setClient(MaClient *client);

    QVariantList recentlyPlayed() const;
    QVariantList inProgress() const;
    QVariantList recommendations() const;
    bool loading() const;
    QString errorText() const;

    /** @brief Concurrently loads recently_played_items, in_progress_items, and recommendations. */
    Q_INVOKABLE void reload();

signals:
    void clientChanged();
    void dataChanged();
    void loadingChanged();
    void errorTextChanged();

private:
    void scheduleReload();
    void updateLoadingState();

    MaClient *m_client = nullptr;
    QVariantList m_recentlyPlayed;
    QVariantList m_inProgress;
    QVariantList m_recommendations;
    int m_pendingRequests = 0;
    quint64 m_generation = 0;
    QString m_errorText;
    QTimer m_reloadTimer;
};

} // namespace ma
