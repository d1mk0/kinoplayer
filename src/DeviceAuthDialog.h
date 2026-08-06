#pragma once

#include <QDialog>

class QLabel;
class QPushButton;
class AuthManager;

// Модальный диалог device flow: показывает user_code и ссылку на kino.pub/device,
// сам закрывается когда AuthManager подтвердит авторизацию (пока ждём — просто крутимся).
class DeviceAuthDialog : public QDialog
{
    Q_OBJECT
public:
    explicit DeviceAuthDialog(AuthManager *auth, QWidget *parent = nullptr);

private slots:
    void onDeviceCodeReady(const QString &userCode, const QString &verificationUri, int expiresInSec);
    void onAuthorized();
    void onAuthFailed(const QString &error);

private:
    AuthManager *m_auth;
    QLabel *m_codeLabel;
    QLabel *m_statusLabel;
    QPushButton *m_openBrowserBtn;
    QPushButton *m_copyBtn;
    QString m_verificationUri;
    QString m_userCode;
};
