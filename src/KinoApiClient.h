#pragma once

#include <QObject>
#include <QNetworkAccessManager>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QUrlQuery>
#include <QString>
#include <functional>

// Тонкий клиент к https://api.service-kp.com/v1
// Токен передаётся снаружи (получен пользователем вручную через device flow).
class KinoApiClient : public QObject
{
    Q_OBJECT
public:
    explicit KinoApiClient(QObject *parent = nullptr);

    void setToken(const QString &token);

    void testConnection();
    void search(const QString &query);
    void itemDetails(int itemId);

    // сохранить позицию просмотра на сервере kino.pub; seasonNumber = -1 для фильмов (не сериал)
    void markTime(int itemId, int videoNumber, double seconds, int seasonNumber = -1);
    // общая история просмотров с сервера (синхронизирована между устройствами)
    void fetchHistory(int page = 1);

signals:
    void connectionOk();
    void searchResults(const QJsonArray &items);
    void itemLoaded(const QJsonObject &item);
    void historyLoaded(const QJsonArray &entries, const QJsonObject &pagination);
    // errorContext помогает MainWindow понять, какой запрос упал (connect/search/item)
    void requestFailed(const QString &errorContext, const QString &error);
    // общий индикатор сетевой активности — не про успех/неудачу, просто "запрос идёт / закончился"
    void requestStarted(const QString &context);
    void requestFinished(const QString &context);

private:
    void get(const QString &path, const QUrlQuery &query, const QString &errorContext,
             std::function<void(const QJsonDocument &)> onSuccess);

    QNetworkAccessManager m_nam;
    QString m_token;
    QString m_baseUrl = "https://api.service-kp.com/v1";
};
