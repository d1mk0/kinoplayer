#include "AuthManager.h"

#include <QNetworkRequest>
#include <QNetworkReply>
#include <QUrl>
#include <QUrlQuery>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QDateTime>
#include <QFile>
#include <QDebug>

AuthManager::AuthManager(QObject *parent) : QObject(parent)
{
    m_pollTimer.setSingleShot(false);
    connect(&m_pollTimer, &QTimer::timeout, this, &AuthManager::pollDeviceToken);

    m_expiryCheckTimer.setInterval(60 * 1000);
    connect(&m_expiryCheckTimer, &QTimer::timeout, this, &AuthManager::checkExpirySoon);
    m_expiryCheckTimer.start();

    loadFromDisk();
}

QString AuthManager::configPath() const
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(dir);
    return dir + "/auth.json";
}

void AuthManager::loadFromDisk()
{
    QFile f(configPath());
    if (!f.open(QIODevice::ReadOnly)) return;
    QJsonParseError perr{};
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &perr);
    f.close();
    if (perr.error != QJsonParseError::NoError) return;

    QJsonObject obj = doc.object();
    m_clientId = obj.value("client_id").toString();
    m_clientSecret = obj.value("client_secret").toString();
    m_accessToken = obj.value("access_token").toString();
    m_refreshToken = obj.value("refresh_token").toString();
    m_expiresAtEpoch = static_cast<qint64>(obj.value("expires_at").toDouble());
}

void AuthManager::saveToDisk()
{
    QJsonObject obj;
    obj["client_id"] = m_clientId;
    obj["client_secret"] = m_clientSecret;
    obj["access_token"] = m_accessToken;
    obj["refresh_token"] = m_refreshToken;
    obj["expires_at"] = static_cast<double>(m_expiresAtEpoch);

    QFile f(configPath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        f.write(QJsonDocument(obj).toJson(QJsonDocument::Compact));
        f.close();
        // токены — секрет, права только владельцу
        f.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    }
}

void AuthManager::setClientCredentials(const QString &clientId, const QString &clientSecret)
{
    m_clientId = clientId;
    m_clientSecret = clientSecret;
    saveToDisk();
}

bool AuthManager::hasValidToken() const
{
    // запас в 30 секунд на сетевые задержки
    return !m_accessToken.isEmpty() && QDateTime::currentSecsSinceEpoch() < (m_expiresAtEpoch - 30);
}

void AuthManager::tryAutoLogin()
{
    if (hasValidToken()) {
        qDebug().noquote() << "[auth] сессия валидна из кэша";
        emit authorized();
        return;
    }
    if (!m_refreshToken.isEmpty() && hasClientCredentials()) {
        qDebug().noquote() << "[auth] обновляем токен по refresh_token...";
        refreshAccessToken();
        return;
    }
    qDebug().noquote() << "[auth] нет сохранённой сессии";
    emit authFailed("нет сохранённой сессии — нужно войти заново");
}

void AuthManager::checkExpirySoon()
{
    if (m_accessToken.isEmpty() || m_refreshToken.isEmpty()) return;
    // обновляем заранее, за 2 минуты до истечения, чтобы не поймать 401 в середине запроса
    qint64 secsLeft = m_expiresAtEpoch - QDateTime::currentSecsSinceEpoch();
    if (secsLeft < 120) {
        qDebug().noquote() << "[auth] токен скоро истечёт, тихо обновляем";
        refreshAccessToken();
    }
}

void AuthManager::startDeviceFlow()
{
    if (!hasClientCredentials()) {
        emit authFailed("сначала укажи client_id/client_secret");
        return;
    }
    qDebug().noquote() << "[auth] стартуем device flow...";
    requestDeviceCode();
}

void AuthManager::cancelDeviceFlow()
{
    m_pollTimer.stop();
    m_deviceCode.clear();
}

void AuthManager::requestDeviceCode()
{
    QUrl url(m_oauthBase + "/device");
    QUrlQuery q;
    q.addQueryItem("grant_type", "device_code");
    q.addQueryItem("client_id", m_clientId);
    q.addQueryItem("client_secret", m_clientSecret);
    url.setQuery(q);

    QNetworkRequest req(url);
    QNetworkReply *reply = m_nam.post(req, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        QJsonParseError perr{};
        QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &perr);
        if (reply->error() != QNetworkReply::NoError || perr.error != QJsonParseError::NoError) {
            qWarning().noquote() << "[auth] device_code запрос упал:" << reply->errorString();
            emit authFailed("не удалось получить device_code: " + reply->errorString());
            return;
        }
        QJsonObject obj = doc.object();
        m_deviceCode = obj.value("code").toString();
        m_pollIntervalSec = obj.value("interval").toInt(5);
        int expiresIn = obj.value("expires_in").toInt(600);
        m_deviceCodeExpiresAtEpoch = QDateTime::currentSecsSinceEpoch() + expiresIn;

        qDebug().noquote() << "[auth] device_code получен, ждём подтверждения в браузере";
        emit deviceCodeReady(obj.value("user_code").toString(),
                              obj.value("verification_uri").toString(),
                              expiresIn);

        m_pollTimer.start(m_pollIntervalSec * 1000);
    });
}

void AuthManager::pollDeviceToken()
{
    if (QDateTime::currentSecsSinceEpoch() > m_deviceCodeExpiresAtEpoch) {
        m_pollTimer.stop();
        emit authFailed("время на подтверждение кода истекло, попробуй снова");
        return;
    }

    QUrl url(m_oauthBase + "/device");
    QUrlQuery q;
    q.addQueryItem("grant_type", "device_token");
    q.addQueryItem("client_id", m_clientId);
    q.addQueryItem("client_secret", m_clientSecret);
    q.addQueryItem("code", m_deviceCode);
    url.setQuery(q);

    QNetworkRequest req(url);
    QNetworkReply *reply = m_nam.post(req, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        QJsonParseError perr{};
        QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &perr);
        QJsonObject obj = doc.object();

        if (reply->error() == QNetworkReply::NoError && perr.error == QJsonParseError::NoError
            && obj.contains("access_token")) {
            m_pollTimer.stop();
            applyTokenResponse(obj);
            qDebug().noquote() << "[auth] авторизация подтверждена";
            emit authorized();
            return;
        }

        QString err = obj.value("error").toString();
        if (err == "authorization_pending") {
            return; // просто ждём следующего тика таймера
        }

        // любая другая ошибка — критична, прекращаем поллинг
        m_pollTimer.stop();
        QString desc = obj.value("error_description").toString();
        QString finalMsg = desc.isEmpty() ? (err.isEmpty() ? reply->errorString() : err) : desc;
        qWarning().noquote() << "[auth] device flow упал:" << finalMsg;
        emit authFailed(finalMsg);
    });
}

void AuthManager::refreshAccessToken()
{
    QUrl url(m_oauthBase + "/token");
    QUrlQuery q;
    q.addQueryItem("grant_type", "refresh_token");
    q.addQueryItem("client_id", m_clientId);
    q.addQueryItem("client_secret", m_clientSecret);
    q.addQueryItem("refresh_token", m_refreshToken);
    url.setQuery(q);

    QNetworkRequest req(url);
    QNetworkReply *reply = m_nam.post(req, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        QJsonParseError perr{};
        QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &perr);
        QJsonObject obj = doc.object();

        if (reply->error() != QNetworkReply::NoError || perr.error != QJsonParseError::NoError
            || !obj.contains("access_token")) {
            // refresh_token протух или невалиден — сбрасываем, придётся войти заново через device flow
            m_accessToken.clear();
            m_refreshToken.clear();
            m_expiresAtEpoch = 0;
            saveToDisk();
            qWarning().noquote() << "[auth] refresh не удался, сессия сброшена";
            emit authFailed("сессия истекла, нужно войти заново");
            return;
        }

        applyTokenResponse(obj);
        qDebug().noquote() << "[auth] токен обновлён по refresh_token";
        emit authorized();
    });
}

void AuthManager::applyTokenResponse(const QJsonObject &obj)
{
    m_accessToken = obj.value("access_token").toString();
    m_refreshToken = obj.value("refresh_token").toString();
    int expiresIn = obj.value("expires_in").toInt(3600);
    m_expiresAtEpoch = QDateTime::currentSecsSinceEpoch() + expiresIn;
    saveToDisk();
}
