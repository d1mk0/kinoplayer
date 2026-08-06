#include "DeviceAuthDialog.h"
#include "AuthManager.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QDesktopServices>
#include <QUrl>
#include <QClipboard>
#include <QGuiApplication>

DeviceAuthDialog::DeviceAuthDialog(AuthManager *auth, QWidget *parent)
    : QDialog(parent), m_auth(auth)
{
    setWindowTitle("Вход в kino.pub");
    setModal(true);
    setMinimumWidth(380);

    auto *layout = new QVBoxLayout(this);

    auto *hint = new QLabel(
        "Открой ссылку, введи код на сайте и войди под своим аккаунтом kino.pub.\n"
        "Окно закроется само, как только подтвердишь.", this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    m_codeLabel = new QLabel("......", this);
    m_codeLabel->setAlignment(Qt::AlignCenter);
    m_codeLabel->setStyleSheet("font-size: 28px; font-weight: 700; letter-spacing: 4px; padding: 12px;");
    layout->addWidget(m_codeLabel);

    auto *btnRow = new QHBoxLayout();
    m_openBrowserBtn = new QPushButton("Открыть в браузере", this);
    m_openBrowserBtn->setEnabled(false);
    connect(m_openBrowserBtn, &QPushButton::clicked, this, [this]() {
        if (!m_verificationUri.isEmpty())
            QDesktopServices::openUrl(QUrl(m_verificationUri));
    });
    btnRow->addWidget(m_openBrowserBtn);

    m_copyBtn = new QPushButton("Скопировать код", this);
    m_copyBtn->setEnabled(false);
    connect(m_copyBtn, &QPushButton::clicked, this, [this]() {
        QGuiApplication::clipboard()->setText(m_userCode);
    });
    btnRow->addWidget(m_copyBtn);
    layout->addLayout(btnRow);

    m_statusLabel = new QLabel("получаем код...", this);
    m_statusLabel->setStyleSheet("color: #888;");
    layout->addWidget(m_statusLabel);

    auto *cancelBtn = new QPushButton("Отмена", this);
    connect(cancelBtn, &QPushButton::clicked, this, [this]() {
        m_auth->cancelDeviceFlow();
        reject();
    });
    layout->addWidget(cancelBtn);

    connect(m_auth, &AuthManager::deviceCodeReady, this, &DeviceAuthDialog::onDeviceCodeReady);
    connect(m_auth, &AuthManager::authorized, this, &DeviceAuthDialog::onAuthorized);
    connect(m_auth, &AuthManager::authFailed, this, &DeviceAuthDialog::onAuthFailed);
}

void DeviceAuthDialog::onDeviceCodeReady(const QString &userCode, const QString &verificationUri, int expiresInSec)
{
    m_userCode = userCode;
    m_verificationUri = verificationUri;
    m_codeLabel->setText(userCode);
    m_openBrowserBtn->setEnabled(true);
    m_copyBtn->setEnabled(true);
    m_statusLabel->setText(QString("ждём подтверждения (код активен %1 мин)...").arg(expiresInSec / 60));
}

void DeviceAuthDialog::onAuthorized()
{
    accept();
}

void DeviceAuthDialog::onAuthFailed(const QString &error)
{
    m_statusLabel->setText("ошибка: " + error);
    m_statusLabel->setStyleSheet("color: #ff6b6b;");
}
