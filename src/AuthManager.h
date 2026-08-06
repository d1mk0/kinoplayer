#pragma once

#include <QObject>
#include <QNetworkAccessManager>
#include <QTimer>
#include <QString>
#include <QJsonObject>

// Управляет OAuth Device Flow к https://api.service-kp.com/oauth2 и кэширует токены на диск.
// Логина/пароля тут нет — пользователь подтверждает user_code в браузере на kino.pub/device,
// мы только поллим API и храним итоговые access/refresh токены.
class AuthManager : public QObject
{
    Q_OBJECT
public:
    explicit AuthManager(QObject *parent = nullptr);

    void setClientCredentials(const QString &clientId, const QString &clientSecret);
    QString clientId() const { return m_clientId; }
    QString clientSecret() const { return m_clientSecret; }
    bool hasClientCredentials() const { return !m_clientId.isEmpty() && !m_clientSecret.isEmpty(); }

    QString accessToken() const { return m_accessToken; }
    bool hasValidToken() const;

    // Пытается тихо восстановить сессию из кэша на диске (refresh, если нужно).
    // Не запускает device flow сам — если кэша нет, эмиттит authFailed.
    void tryAutoLogin();

    // Запускает полный device flow: device_code -> ожидание -> access_token.
    void startDeviceFlow();
    void cancelDeviceFlow();

signals:
    void deviceCodeReady(const QString &userCode, const QString &verificationUri, int expiresInSec);
    void authorized();
    void authFailed(const QString &error);

private slots:
    void pollDeviceToken();
    void checkExpirySoon();

private:
    QString configPath() const;
    void loadFromDisk();
    void saveToDisk();

    void requestDeviceCode();
    void refreshAccessToken();
    void applyTokenResponse(const QJsonObject &obj);

    QNetworkAccessManager m_nam;
    const QString m_oauthBase = "https://api.service-kp.com/oauth2";

    QString m_clientId;
    QString m_clientSecret;

    QString m_accessToken;
    QString m_refreshToken;
    qint64 m_expiresAtEpoch = 0;

    QString m_deviceCode;
    qint64 m_deviceCodeExpiresAtEpoch = 0;
    int m_pollIntervalSec = 5;
    QTimer m_pollTimer;

    QTimer m_expiryCheckTimer; // раз в минуту проверяет не пора ли тихо обновить токен
};
