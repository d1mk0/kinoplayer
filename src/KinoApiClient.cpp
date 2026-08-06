#include "KinoApiClient.h"

#include <QNetworkRequest>
#include <QNetworkReply>
#include <QUrl>
#include <QJsonParseError>
#include <QDebug>
#include <QtGlobal>

KinoApiClient::KinoApiClient(QObject *parent) : QObject(parent) {}

void KinoApiClient::setToken(const QString &token)
{
    m_token = token;
}

void KinoApiClient::get(const QString &path, const QUrlQuery &query, const QString &errorContext,
                        std::function<void(const QJsonDocument &)> onSuccess)
{
    QUrl url(m_baseUrl + path);
    url.setQuery(query);

    QNetworkRequest req(url);
    req.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());

    qDebug().noquote() << "[api] ->" << errorContext << url.toString(QUrl::RemoveQuery);
    emit requestStarted(errorContext);

    QNetworkReply *reply = m_nam.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, onSuccess, errorContext]() {
        reply->deleteLater();
        emit requestFinished(errorContext);

        if (reply->error() != QNetworkReply::NoError) {
            qWarning().noquote() << "[api] <-" << errorContext << "ошибка:" << reply->errorString();
            emit requestFailed(errorContext, reply->errorString());
            return;
        }
        QJsonParseError perr{};
        QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &perr);
        if (perr.error != QJsonParseError::NoError) {
            qWarning().noquote() << "[api] <-" << errorContext << "битый json:" << perr.errorString();
            emit requestFailed(errorContext, "bad json: " + perr.errorString());
            return;
        }
        qDebug().noquote() << "[api] <-" << errorContext << "ok";
        onSuccess(doc);
    });
}

void KinoApiClient::testConnection()
{
    get("/types", {}, "connect", [this](const QJsonDocument &) {
        emit connectionOk();
    });
}

void KinoApiClient::search(const QString &query)
{
    QUrlQuery q;
    q.addQueryItem("q", query);
    get("/items/search", q, "search", [this](const QJsonDocument &doc) {
        emit searchResults(doc.object().value("items").toArray());
    });
}

void KinoApiClient::itemDetails(int itemId)
{
    get("/items/" + QString::number(itemId), {}, "item", [this](const QJsonDocument &doc) {
        emit itemLoaded(doc.object().value("item").toObject());
    });
}

void KinoApiClient::markTime(int itemId, int videoNumber, double seconds, int seasonNumber)
{
    QUrlQuery q;
    q.addQueryItem("id", QString::number(itemId));
    q.addQueryItem("video", QString::number(videoNumber));
    q.addQueryItem("time", QString::number(qRound(seconds)));
    if (seasonNumber >= 0)
        q.addQueryItem("season", QString::number(seasonNumber));
    // ответ ("status":200) нам не нужен — просто fire-and-forget, ошибки уйдут в общий requestFailed
    get("/watching/marktime", q, "marktime", [](const QJsonDocument &) {});
}

void KinoApiClient::fetchHistory(int page)
{
    QUrlQuery q;
    if (page > 1) q.addQueryItem("page", QString::number(page));
    get("/history", q, "history", [this](const QJsonDocument &doc) {
        QJsonObject obj = doc.object();
        emit historyLoaded(obj.value("history").toArray(), obj.value("pagination").toObject());
    });
}
