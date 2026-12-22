#include "ma/SearchModel.h"

#include "ma/MaClient.h"
#include "ma/MaModels.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>

namespace ma {

SearchModel::SearchModel(QObject *parent)
    : QObject(parent)
{
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(300);
    connect(&m_debounceTimer, &QTimer::timeout, this, &SearchModel::executeSearch);
}

SearchModel::~SearchModel() = default;

MaClient *SearchModel::client() const
{
    return m_client;
}

void SearchModel::setClient(MaClient *client)
{
    if (m_client == client) {
        return;
    }
    m_client = client;
    emit clientChanged();
    if (!m_query.trimmed().isEmpty()) {
        m_debounceTimer.start(0);
    }
}

QString SearchModel::query() const
{
    return m_query;
}

void SearchModel::setQuery(const QString &query)
{
    if (m_query == query) {
        return;
    }
    m_query = query;
    emit queryChanged();

    if (m_query.trimmed().isEmpty()) {
        clear();
        return;
    }
    m_debounceTimer.start(300);
}

QVariantList SearchModel::artists() const { return m_artists; }
QVariantList SearchModel::albums() const { return m_albums; }
QVariantList SearchModel::tracks() const { return m_tracks; }
QVariantList SearchModel::playlists() const { return m_playlists; }
QVariantList SearchModel::radios() const { return m_radios; }
QVariantList SearchModel::podcasts() const { return m_podcasts; }
QVariantList SearchModel::audiobooks() const { return m_audiobooks; }

int SearchModel::totalCount() const
{
    return m_artists.size() + m_albums.size() + m_tracks.size() + m_playlists.size()
           + m_radios.size() + m_podcasts.size() + m_audiobooks.size();
}

bool SearchModel::loading() const { return m_loading; }
QString SearchModel::errorText() const { return m_errorText; }

void SearchModel::searchNow()
{
    m_debounceTimer.stop();
    executeSearch();
}

void SearchModel::clear()
{
    m_debounceTimer.stop();
    ++m_generation;
    m_artists.clear();
    m_albums.clear();
    m_tracks.clear();
    m_playlists.clear();
    m_radios.clear();
    m_podcasts.clear();
    m_audiobooks.clear();
    setLoading(false);
    setErrorText(QString());
    emit resultsChanged();
}

void SearchModel::executeSearch()
{
    const QString trimmed = m_query.trimmed();
    if (trimmed.isEmpty() || !m_client || m_client->state() != MaClient::ClientState::Ready) {
        setLoading(false);
        return;
    }

    const quint64 gen = ++m_generation;
    setLoading(true);
    setErrorText(QString());

    QJsonObject args;
    args.insert(QStringLiteral("search_query"), trimmed);
    args.insert(QStringLiteral("limit"), 20);

    QPointer<SearchModel> guard(this);
    m_client->sendCommand(QStringLiteral("music/search"), args, this,
                          [guard, gen](const QJsonValue &res, const QString &err) {
        if (!guard || gen != guard->m_generation) {
            return;
        }
        guard->setLoading(false);
        if (!err.isEmpty()) {
            guard->setErrorText(err);
            return;
        }

        const QJsonObject obj = res.toObject();
        guard->m_artists = MaJson::mediaItemsToVariantList(
            MaJson::parseMediaItemArray(obj.value(QStringLiteral("artists")).toArray()));
        guard->m_albums = MaJson::mediaItemsToVariantList(
            MaJson::parseMediaItemArray(obj.value(QStringLiteral("albums")).toArray()));
        guard->m_tracks = MaJson::mediaItemsToVariantList(
            MaJson::parseMediaItemArray(obj.value(QStringLiteral("tracks")).toArray()));
        guard->m_playlists = MaJson::mediaItemsToVariantList(
            MaJson::parseMediaItemArray(obj.value(QStringLiteral("playlists")).toArray()));

        const QJsonArray radioArr = obj.contains(QStringLiteral("radio"))
                                        ? obj.value(QStringLiteral("radio")).toArray()
                                        : obj.value(QStringLiteral("radios")).toArray();
        guard->m_radios = MaJson::mediaItemsToVariantList(MaJson::parseMediaItemArray(radioArr));
        guard->m_podcasts = MaJson::mediaItemsToVariantList(
            MaJson::parseMediaItemArray(obj.value(QStringLiteral("podcasts")).toArray()));
        guard->m_audiobooks = MaJson::mediaItemsToVariantList(
            MaJson::parseMediaItemArray(obj.value(QStringLiteral("audiobooks")).toArray()));

        emit guard->resultsChanged();
    });
}

void SearchModel::setLoading(bool loading)
{
    if (m_loading == loading) {
        return;
    }
    m_loading = loading;
    emit loadingChanged();
}

void SearchModel::setErrorText(const QString &error)
{
    if (m_errorText == error) {
        return;
    }
    m_errorText = error;
    emit errorTextChanged();
}

} // namespace ma
