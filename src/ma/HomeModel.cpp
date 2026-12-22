#include "ma/HomeModel.h"

#include "ma/MaClient.h"
#include "ma/MaModels.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QVariantMap>

namespace ma {

HomeModel::HomeModel(QObject *parent)
    : QObject(parent)
{
    m_reloadTimer.setSingleShot(true);
    connect(&m_reloadTimer, &QTimer::timeout, this, &HomeModel::reload);
}

HomeModel::~HomeModel() = default;

MaClient *HomeModel::client() const
{
    return m_client;
}

void HomeModel::setClient(MaClient *client)
{
    if (m_client == client) {
        return;
    }
    if (m_client) {
        disconnect(m_client, nullptr, this, nullptr);
    }
    m_client = client;
    if (m_client) {
        connect(m_client, &MaClient::authenticated, this, &HomeModel::reload);
    }
    emit clientChanged();
    scheduleReload();
}

QVariantList HomeModel::recentlyPlayed() const
{
    return m_recentlyPlayed;
}

QVariantList HomeModel::inProgress() const
{
    return m_inProgress;
}

QVariantList HomeModel::recommendations() const
{
    return m_recommendations;
}

bool HomeModel::loading() const
{
    return m_pendingRequests > 0;
}

QString HomeModel::errorText() const
{
    return m_errorText;
}

void HomeModel::reload()
{
    m_reloadTimer.stop();
    ++m_generation;
    m_errorText.clear();
    emit errorTextChanged();

    if (!m_client || m_client->state() != MaClient::ClientState::Ready) {
        m_pendingRequests = 0;
        emit loadingChanged();
        return;
    }

    const quint64 gen = m_generation;
    m_pendingRequests = 3;
    emit loadingChanged();

    QJsonObject recentArgs;
    recentArgs.insert(QStringLiteral("limit"), 15);
    QPointer<HomeModel> guard(this);
    m_client->sendCommand(QStringLiteral("music/recently_played_items"), recentArgs, this,
                          [guard, gen](const QJsonValue &res, const QString &err) {
        if (!guard || gen != guard->m_generation) {
            return;
        }
        if (err.isEmpty()) {
            const QJsonArray arr = res.isArray()
                                       ? res.toArray()
                                       : res.toObject().value(QStringLiteral("items")).toArray();
            guard->m_recentlyPlayed = MaJson::mediaItemsToVariantList(MaJson::parseMediaItemArray(arr));
            emit guard->dataChanged();
        } else if (guard->m_errorText.isEmpty()) {
            guard->m_errorText = err;
            emit guard->errorTextChanged();
        }
        guard->updateLoadingState();
    });

    QJsonObject progressArgs;
    progressArgs.insert(QStringLiteral("limit"), 15);
    m_client->sendCommand(QStringLiteral("music/in_progress_items"), progressArgs, this,
                          [guard, gen](const QJsonValue &res, const QString &err) {
        if (!guard || gen != guard->m_generation) {
            return;
        }
        if (err.isEmpty()) {
            const QJsonArray arr = res.isArray()
                                       ? res.toArray()
                                       : res.toObject().value(QStringLiteral("items")).toArray();
            guard->m_inProgress = MaJson::mediaItemsToVariantList(MaJson::parseMediaItemArray(arr));
            emit guard->dataChanged();
        } else if (guard->m_errorText.isEmpty()) {
            guard->m_errorText = err;
            emit guard->errorTextChanged();
        }
        guard->updateLoadingState();
    });

    m_client->sendCommand(QStringLiteral("music/recommendations"), QJsonObject(), this,
                          [guard, gen](const QJsonValue &res, const QString &err) {
        if (!guard || gen != guard->m_generation) {
            return;
        }
        if (err.isEmpty()) {
            QVariantList groups;
            const QJsonArray arr = res.toArray();
            for (const QJsonValue &v : arr) {
                if (!v.isObject()) {
                    continue;
                }
                const RecommendationGroup grp = MaJson::parseRecommendationGroup(v.toObject());
                if (grp.items.isEmpty()) {
                    continue;
                }
                QVariantMap gm;
                gm.insert(QStringLiteral("name"), grp.name);
                gm.insert(QStringLiteral("subtitle"), grp.subtitle);
                gm.insert(QStringLiteral("items"), MaJson::mediaItemsToVariantList(grp.items));
                groups.append(gm);
            }
            guard->m_recommendations = groups;
            emit guard->dataChanged();
        } else if (guard->m_errorText.isEmpty()) {
            guard->m_errorText = err;
            emit guard->errorTextChanged();
        }
        guard->updateLoadingState();
    });
}

void HomeModel::scheduleReload()
{
    m_reloadTimer.start(0);
}

void HomeModel::updateLoadingState()
{
    if (m_pendingRequests > 0) {
        --m_pendingRequests;
    }
    emit loadingChanged();
}

} // namespace ma
